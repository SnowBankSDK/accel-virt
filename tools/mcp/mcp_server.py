import collections
import datetime
import json
import os
import pathlib
import re
import signal
import subprocess
import sys
import threading
import time

PROTOCOL = "2025-06-18"
LOG_LINES = 80
MAX_LOG_LINES = 2000
MAX_WAIT_SECONDS = 55
# NVIDIA reports a failed allocation or invariant inside its resource manager as an NVRM assertion or check, with
# no Xid, and a run that exhausts the host's memory ends in an OOM kill: both stop a run like a GPU fault. A DRM
# driver logs what it failed to do as *ERROR* (i915's GuC answering a request it had given up on, a ring timeout, a
# failed reset), which on the desktop's GPU is the first sign a run disturbed it.
GPU_EVENTS = re.compile(
    r"amdgpu.*(fault|timeout|reset|hang)|i915.*(hang|reset|fault|fence)|xe .*(hang|reset|timedout)"
    r"|\[drm[\]:].*\*ERROR\*|ring .* timeout"
    r"|NVRM: Xid|\bxid\b|gpu hang|fence expiration|GPU reset"
    r"|NVRM:.*(Assertion failed|Check failed)|fallen off the bus|GPU has fallen|RmInitAdapter failed"
    r"|Out of memory: Killed process|invoked oom-killer", re.I)


class ToolError(Exception):
    pass


def tool(name, description, properties=None, required=()):
    return {"name": name, "description": description,
            "inputSchema": {"type": "object", "properties": properties or {}, "required": list(required),
                            "additionalProperties": False}}


def runtime_directory():
    return pathlib.Path(os.environ.get("XDG_RUNTIME_DIR") or f"/run/user/{os.getuid()}")


def state_directory(server):
    base = os.environ.get("XDG_STATE_HOME") or str(pathlib.Path.home() / ".local" / "state")
    return pathlib.Path(base) / server


class BuildLimits:
    def __init__(self, lock=None, environment=None):
        settings = os.environ if environment is None else environment
        self.lock = pathlib.Path(lock) if lock else runtime_directory() / "lsw-build.lock"
        self.jobs = settings.get("LSW_BUILD_JOBS") or str(os.cpu_count() or 1)
        self.cpu_quota = settings.get("LSW_BUILD_CPU_QUOTA")
        self.memory_high = settings.get("LSW_BUILD_MEMORY_HIGH")

    def wrap(self, argv):
        properties = []
        if self.cpu_quota:
            properties += ["-p", f"CPUQuota={self.cpu_quota}"]
        if self.memory_high:
            properties += ["-p", f"MemoryHigh={self.memory_high}"]
        return ["flock", str(self.lock), "systemd-run", "--user", "--scope", "-q", *properties,
                "nice", "-n", "19", "ionice", "-c3", *argv]

    def environment(self):
        return {"JOBS": self.jobs, "CMAKE_BUILD_PARALLEL_LEVEL": self.jobs, "AV_GATE_JOBS": self.jobs, "LSW_BUILD_JOBS": self.jobs}


class Jobs:
    def __init__(self, directory):
        self.directory = pathlib.Path(directory)

    def start(self, name, argv, cwd, env=None, exclusive=None):
        if exclusive:
            for job in self.list():
                if job["state"] == "running" and job.get("exclusive") == exclusive:
                    raise ToolError(f"job {job['id']} is already running {exclusive}; wait for it or cancel it")
        identity = time.strftime("%m%d-%H%M%S") + "-" + re.sub(r"[^A-Za-z0-9_.-]", "-", name)
        folder = self.directory / identity
        suffix = 1
        while folder.exists():
            suffix += 1
            folder = self.directory / f"{identity}-{suffix}"
        folder.mkdir(parents=True)
        environment = dict(os.environ)
        environment.update(env or {})
        runner = ['bash', '-c', '"${@:2}"; echo $? > "$1"', "job", str(folder / "exit"), *argv]
        with open(folder / "log", "wb") as log:
            process = subprocess.Popen(runner, cwd=str(cwd), env=environment, stdin=subprocess.DEVNULL,
                                       stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
        meta = {"id": folder.name, "name": name, "argv": [str(part) for part in argv], "cwd": str(cwd),
                "pid": process.pid, "started": time.time(), "exclusive": exclusive}
        (folder / "meta.json").write_text(json.dumps(meta))
        return self.status(folder.name)

    def folder(self, identity):
        folder = self.directory / identity
        if not (folder / "meta.json").is_file():
            raise ToolError(f"no job {identity}; list_jobs shows the known ones")
        return folder

    def status(self, identity, lines=0):
        folder = self.folder(identity)
        meta = json.loads((folder / "meta.json").read_text())
        exit_file = folder / "exit"
        if exit_file.is_file() and exit_file.read_text().strip():
            code = int(exit_file.read_text().strip())
            state = "succeeded" if code == 0 else "failed"
            ended = exit_file.stat().st_mtime
        elif self.alive(meta["pid"]):
            code, state, ended = None, "running", time.time()
        elif (folder / "cancelled").is_file():
            code, state, ended = None, "cancelled", (folder / "cancelled").stat().st_mtime
        else:
            code, state, ended = None, "lost", (folder / "log").stat().st_mtime
        status = {"id": meta["id"], "name": meta["name"], "state": state, "exit_code": code,
                  "seconds": round(ended - meta["started"]), "command": " ".join(meta["argv"]),
                  "log": str(folder / "log"), "exclusive": meta.get("exclusive")}
        if lines:
            status["tail"] = self.tail(folder, lines)
        return status

    def alive(self, pid):
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        except PermissionError:
            return True
        stat = pathlib.Path(f"/proc/{pid}/stat")
        return stat.exists() and stat.read_text().split(") ", 1)[-1][:1] != "Z"

    def tail(self, folder, lines, grep=None):
        text = (folder / "log").read_text(errors="replace").splitlines()
        if grep:
            pattern = re.compile(grep, re.I)
            text = [line for line in text if pattern.search(line)]
        return "\n".join(text[-min(lines, MAX_LOG_LINES):])

    def log(self, identity, lines=LOG_LINES, grep=None):
        return self.tail(self.folder(identity), lines, grep)

    def wait(self, identity, seconds=MAX_WAIT_SECONDS, lines=20):
        deadline = time.time() + min(seconds, MAX_WAIT_SECONDS)
        status = self.status(identity)
        while status["state"] == "running" and time.time() < deadline:
            time.sleep(1)
            status = self.status(identity)
        return self.status(identity, lines)

    def cancel(self, identity):
        folder = self.folder(identity)
        meta = json.loads((folder / "meta.json").read_text())
        if self.status(identity)["state"] == "running":
            (folder / "cancelled").touch()
            try:
                os.killpg(meta["pid"], signal.SIGTERM)
            except ProcessLookupError:
                pass
        return self.wait(identity, 10)

    def list(self, limit=20):
        if not self.directory.is_dir():
            return []
        folders = sorted((entry for entry in self.directory.iterdir() if (entry / "meta.json").is_file()),
                         key=lambda entry: entry.stat().st_mtime, reverse=True)
        return [self.status(entry.name) for entry in folders[:limit]]


def kernel_entry(text):
    try:
        record = json.loads(text)
    except ValueError:
        return None
    message = record.get("MESSAGE", "")
    if isinstance(message, list):
        message = bytes(message).decode("utf-8", "replace")
    microseconds = int(record.get("__REALTIME_TIMESTAMP", 0))
    return microseconds, f"{local_stamp(microseconds)} {record.get('_HOSTNAME', '')} kernel: {message}"


def local_stamp(microseconds):
    return datetime.datetime.fromtimestamp(microseconds / 1_000_000).astimezone().isoformat(timespec="seconds")


class JournalTime:
    """The epoch second a journalctl --since expression names, so the events the server kept itself are judged
    against the window the journal is asked for."""

    UNITS = {"us": 1e-6, "usec": 1e-6, "ms": 1e-3, "msec": 1e-3, "s": 1, "sec": 1, "second": 1, "seconds": 1,
             "m": 60, "min": 60, "minute": 60, "minutes": 60, "h": 3600, "hr": 3600, "hour": 3600, "hours": 3600,
             "d": 86400, "day": 86400, "days": 86400, "w": 604800, "week": 604800, "weeks": 604800,
             "M": 2629800, "month": 2629800, "months": 2629800, "y": 31557600, "year": 31557600, "years": 31557600}
    SPAN = re.compile(r"\s*(\d+(?:\.\d+)?)\s*([A-Za-z]+)")
    CLOCK = re.compile(r"\d{1,2}:\d{2}(:\d{2})?")

    def __init__(self, clock=time.time):
        self.clock = clock

    def seconds(self, since):
        text = since.strip()
        now = self.clock()
        if text.lower() == "now":
            return now
        if text.lower() in ("today", "yesterday"):
            return self.midnight(now, 1 if text.lower() == "yesterday" else 0)
        if text.startswith("@"):
            return self.number(text[1:], since)
        if text.startswith("-") or text.endswith(" ago"):
            return now - self.span(text.lstrip("-").removesuffix(" ago"), since)
        if self.CLOCK.fullmatch(text):
            hour, minute, *second = (int(part) for part in text.split(":"))
            return self.midnight(now, 0) + hour * 3600 + minute * 60 + sum(second)
        try:
            return datetime.datetime.fromisoformat(text).timestamp()
        except ValueError:
            raise self.unread(since) from None

    def midnight(self, now, days_back):
        day = time.localtime(now)
        return time.mktime((day.tm_year, day.tm_mon, day.tm_mday - days_back, 0, 0, 0, 0, 0, -1))

    def span(self, text, since):
        parts = self.SPAN.findall(text)
        if not parts or "".join(f"{count}{unit}" for count, unit in parts) != re.sub(r"\s+", "", text):
            raise self.unread(since)
        units = [self.UNITS.get(unit, self.UNITS.get(unit.lower())) for _, unit in parts]
        if None in units:
            raise self.unread(since)
        return sum(float(count) * unit for (count, _), unit in zip(parts, units))

    def number(self, text, since):
        try:
            return float(text)
        except ValueError:
            raise self.unread(since) from None

    def unread(self, since):
        return ToolError(f"since {since!r}: give 'N unit ago', '-N unit', 'today', 'yesterday', 'now', 'HH:MM', "
                         "'@epoch' or an ISO date and time")


class KernelWatch:
    """Follows this host's kernel log for the server's lifetime and keeps the GPU events it reads, so an event stays
    reported after journald drops its file: journald vacuums whole files to keep 15% of the disk free, which on a
    nearly full disk leaves about an hour of kernel log, less than a run."""

    KEPT = 2000

    def __init__(self, spawn=subprocess.Popen, clock=time.time):
        self.events = collections.deque(maxlen=self.KEPT)
        self.lock = threading.Lock()
        self.started = None
        self.thread = None
        try:
            self.process = spawn(["journalctl", "-k", "-f", "-n", "0", "-o", "json", "--no-pager"],
                                 stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
        except OSError:
            return
        self.started = int(clock() * 1_000_000)
        self.thread = threading.Thread(target=self.follow, daemon=True)
        self.thread.start()

    def follow(self):
        for text in self.process.stdout:
            entry = kernel_entry(text)
            if entry and GPU_EVENTS.search(entry[1]):
                with self.lock:
                    self.events.append(entry)
        with self.lock:
            self.started = None

    def covering_since(self):
        with self.lock:
            return self.started

    def seen_since(self, microseconds):
        with self.lock:
            return [entry for entry in self.events if entry[0] >= microseconds]


class KernelLog:
    def __init__(self, run=subprocess.run, watch=None, clock=time.time):
        self.run = run
        self.watch = watch
        self.time = JournalTime(clock)

    def gpu_events(self, since="1 hour ago", host=None):
        start = int(self.time.seconds(since) * 1_000_000)
        found = dict.fromkeys(entry for entry in self.journal(["--since", since], host) if GPU_EVENTS.search(entry[1]))
        covered = [entry[0] for entry in self.journal(["--lines=+1"], host)]
        if self.watch and not host:
            found.update(dict.fromkeys(self.watch.seen_since(start)))
            if self.watch.covering_since() is not None:
                covered.append(self.watch.covering_since())
        events = [line for _, line in sorted(found, key=lambda entry: entry[0])]
        report = {"since": since, "host": host or "local", "events": events[-200:], "count": len(events)}
        if not covered or min(covered) > start:
            report["uncovered_before"] = local_stamp(min(covered)) if covered else "now"
            report["note"] = ("the kernel log this host still holds starts at uncovered_before (this boot, or "
                              "journald dropped older files to keep 15% of the disk free): events before it "
                              "cannot be judged")
        return report

    def journal(self, arguments, host):
        command = ["journalctl", "-k", "--no-pager", "-o", "json", *arguments]
        if host:
            command = ["ssh", "-o", "BatchMode=yes", host, " ".join(f"'{part}'" for part in command)]
        result = self.run(command, capture_output=True, text=True, timeout=60)
        if result.returncode != 0 and not result.stdout:
            raise ToolError(f"journalctl failed: {result.stderr.strip()}")
        return [entry for entry in map(kernel_entry, result.stdout.splitlines()) if entry]


class JobTools:
    def __init__(self, jobs, kernel=None):
        self.jobs = jobs
        self.kernel = kernel or KernelLog(watch=KernelWatch())

    def job_tools(self):
        identity = {"job": {"type": "string", "description": "the job id a start call returned"}}
        return [
            tool("list_jobs", "Background jobs this server started, newest first, with their state.",
                 {"limit": {"type": "integer"}}),
            tool("job_status", "State, exit code, duration and the last lines of a job's log.",
                 {**identity, "lines": {"type": "integer"}}, ["job"]),
            tool("job_log", "The last lines of a job's log, optionally only lines matching a regular expression.",
                 {**identity, "lines": {"type": "integer"}, "grep": {"type": "string"}}, ["job"]),
            tool("wait_job", "Waits up to 55 seconds for a job to end and returns its status and log tail. Call it "
                 "again while the job is still running.", {**identity, "seconds": {"type": "integer"}}, ["job"]),
            tool("cancel_job", "Stops a running job and everything it started.", identity, ["job"]),
            tool("gpu_kernel_events", "Host GPU faults, ring resets, hangs, Xid errors, DRM driver errors (*ERROR*), "
                 "NVIDIA resource manager assertion and check failures, a GPU lost from the bus and host OOM kills, "
                 "from the kernel log and from what this server has read of it since it started. Run it after any GPU "
                 "work: one event means stop and treat it as a driver bug. uncovered_before means the log no longer "
                 "reaches back to since: the window before it cannot be judged.",
                 {"since": {"type": "string", "description": "journalctl --since, default '1 hour ago'"},
                  "host": {"type": "string", "description": "ssh target of a remote test host"}}),
        ]

    def list_jobs(self, limit=20):
        return self.jobs.list(limit)

    def job_status(self, job, lines=20):
        return self.jobs.status(job, lines)

    def job_log(self, job, lines=LOG_LINES, grep=None):
        return self.jobs.log(job, lines, grep)

    def wait_job(self, job, seconds=MAX_WAIT_SECONDS):
        return self.jobs.wait(job, seconds)

    def cancel_job(self, job):
        return self.jobs.cancel(job)

    def gpu_kernel_events(self, since="1 hour ago", host=None):
        return self.kernel.gpu_events(since, host)


class Server:
    def __init__(self, toolset, identity, reader=None, writer=None):
        self.toolset = toolset
        self.identity = identity
        self.reader = reader or sys.stdin
        self.writer = writer or sys.stdout

    def serve(self):
        for line in self.reader:
            line = line.strip()
            if not line:
                continue
            answer = self.handle(line)
            if answer is not None:
                self.writer.write(json.dumps(answer) + "\n")
                self.writer.flush()

    def handle(self, line):
        try:
            message = json.loads(line)
        except ValueError:
            return error_reply(None, -32700, "parse error")
        if not isinstance(message, dict) or message.get("jsonrpc") != "2.0" or "method" not in message:
            return error_reply(message.get("id") if isinstance(message, dict) else None, -32600,
                               "invalid request")
        method = message["method"]
        params = message.get("params") or {}
        if "id" not in message:
            return None
        identity = message["id"]
        if method == "initialize":
            requested = params.get("protocolVersion") if isinstance(params, dict) else None
            return reply(identity, {"protocolVersion": requested or PROTOCOL, "capabilities": {"tools": {}},
                                    "serverInfo": self.identity})
        if method == "ping":
            return reply(identity, {})
        if method == "tools/list":
            return reply(identity, {"tools": self.toolset.tools()})
        if method == "tools/call":
            return self.call(identity, params)
        return error_reply(identity, -32601, f"method not found: {method}")

    def call(self, identity, params):
        name = params.get("name") if isinstance(params, dict) else None
        arguments = (params.get("arguments") or {}) if isinstance(params, dict) else {}
        known = {entry["name"]: entry for entry in self.toolset.tools()}
        if name not in known:
            return error_reply(identity, -32602, f"unknown tool: {name}")
        if not isinstance(arguments, dict):
            return error_reply(identity, -32602, f"{name}: arguments are an object")
        schema = known[name]["inputSchema"]
        missing = [field for field in schema["required"] if field not in arguments]
        unexpected = [field for field in arguments if field not in schema["properties"]]
        if missing or unexpected:
            return error_reply(identity, -32602, f"{name}: missing {missing}, unexpected {unexpected}")
        try:
            value = getattr(self.toolset, name)(**arguments)
        except ToolError as error:
            return reply(identity, content(str(error), True))
        except Exception as error:
            return reply(identity, content(f"{name} failed: {type(error).__name__}: {error}", True))
        text = value if isinstance(value, str) else json.dumps(value, indent=1)
        return reply(identity, content(text, False))


def content(text, failed):
    return {"content": [{"type": "text", "text": text}], "isError": failed}


def reply(identity, result):
    return {"jsonrpc": "2.0", "id": identity, "result": result}


def error_reply(identity, code, text):
    return {"jsonrpc": "2.0", "id": identity, "error": {"code": code, "message": text}}
