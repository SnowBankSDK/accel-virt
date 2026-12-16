#!/usr/bin/env python3
"""Why a presenting process showed frames late, from one capture, for any API.

Reads the JSON timeline tools/perfetto_trace.py wrote (with --guest or --guest-shell, so the guest's scopes and the
host's are on one clock). For every guest process it finds the thread that shows frames - the one running the most of
a marker scope - and takes each marker as a frame shown. An interval between two frames longer than --late periods is
a late frame. For the time before each frame it adds up, per thread of that process and per host thread, the time
each scope spent in its own code (not in the scopes it called), and prints the scopes that cost most more before a
late frame than before one on time, each under the scope that called it. The top lines are what the late frames
waited for: a lock, a host call, the application's own work, the host running a batch. A host thread's scope that
fills most of an on-time frame is that thread idling and is left out; the process's own waits are kept, since the
caller shows what they waited for.

    tools/late_frames.py trace.json
    tools/late_frames.py trace.json --marker Swapchain::present --period 6.06 --top 12

Markers tried in order when none is given: WindowPresentQueue::show (Vulkan and OpenGL), D3d12Device::show,
D3d11Device::present_to_kernel, D3d9Device::present. The guest records two scopes deep unless it was armed with
--depth 0, so arm it that way (or name the scopes with --only) for a marker that sits deeper.
"""
import argparse
import bisect
import collections
import json
import pathlib
import statistics
import sys

IDLE_SHARE = 0.6
MARKERS = ("WindowPresentQueue::show", "D3d12Device::show", "D3d11Device::present_to_kernel", "D3d9Device::present")


class Thread:
    """One thread's scopes as intervals of own time: (start, end, name), in microseconds, in time order."""

    def __init__(self, process, name, wanted):
        self.process = process
        self.wanted = wanted
        self.name = name
        self.own = []
        self.begins = collections.defaultdict(list)
        self.stack = []

    def begin(self, at, name):
        if self.stack:
            self.close_own(at)
        self.stack.append([name, at])
        if name in self.wanted:
            self.begins[name].append(at)

    def end(self, at):
        if not self.stack:
            return
        self.close_own(at)
        self.stack.pop()
        if self.stack:
            self.stack[-1][1] = at

    def close_own(self, at):
        name, since = self.stack[-1]
        if at > since:
            caller = self.stack[-2][0] if len(self.stack) > 1 else ""
            self.own.append((since, at, f"{caller} > {name}" if caller else name))

    def finish(self):
        self.starts = [piece[0] for piece in self.own]

    def spent(self, since, until, into):
        """Adds each scope's own time inside [since, until) to into."""
        at = max(bisect.bisect_left(self.starts, since) - 1, 0)
        while at < len(self.own) and self.own[at][0] < until:
            start, end, name = self.own[at]
            inside = min(end, until) - max(start, since)
            if inside > 0:
                into[name] += inside
            at += 1


CHUNK = 1 << 22


def events_of(path):
    """The capture's events one at a time: a capture of a few seconds holds millions, more than fit as one parse."""
    decoder = json.JSONDecoder()
    with open(path) as handle:
        text = handle.read(CHUNK)
        at = text.index("[") + 1
        while True:
            while at < len(text) and text[at] in ", \n":
                at += 1
            if at < len(text) and text[at] == "]":
                return
            try:
                event, at = decoder.raw_decode(text, at)
            except json.JSONDecodeError:
                more = handle.read(CHUNK)
                if not more:
                    return
                text = text[at:] + more
                at = 0
                continue
            yield event


def load(path, markers=MARKERS):
    """Every thread of the capture. A thread's events are in time order in the capture, as its ring held them."""
    processes = {}
    names = {}
    threads = {}
    for event in events_of(path):
        kind = event.get("ph")
        if kind == "M" and event.get("name") == "process_name":
            processes[event["pid"]] = event["args"]["name"]
        elif kind == "M" and event.get("name") == "thread_name":
            names[(event["pid"], event["tid"])] = event["args"]["name"]
        elif kind in ("B", "E"):
            key = (event["pid"], event["tid"])
            thread = threads.get(key)
            if thread is None:
                thread = threads[key] = Thread(str(event["pid"]), f"{event['pid']} {event['tid']}", markers)
            if kind == "B":
                thread.begin(event["ts"], event["name"])
            else:
                thread.end(event["ts"])
    for (pid, tid), thread in threads.items():
        thread.process = processes.get(pid, thread.process)
        thread.name = names.get((pid, tid), thread.name)
        thread.finish()
    return list(threads.values())


def presenter(threads, markers):
    """The thread of one process that runs the most of the first marker any of its threads runs."""
    for marker in markers:
        best = max(threads, key=lambda thread: len(thread.begins.get(marker, ())))
        if best.begins.get(marker):
            return best, marker
    return None, None


class Verdict:
    def __init__(self, process, marker, shows, period, late_factor):
        self.process = process
        self.marker = marker
        self.shows = shows
        self.period = period
        self.intervals = [after - before for before, after in zip(shows, shows[1:])]
        self.late = [index for index, interval in enumerate(self.intervals) if interval > period * late_factor]
        self.on_time = [index for index, interval in enumerate(self.intervals) if interval <= period * late_factor]
        self.own = set()

    def costs(self, threads, indexes):
        """Average own time per frame, by (thread, scope), over the frames named."""
        total = collections.Counter()
        for index in indexes:
            for thread in threads:
                into = collections.Counter()
                thread.spent(self.shows[index], self.shows[index + 1], into)
                for name, spent in into.items():
                    total[(thread.name, name)] += spent
        return {key: spent / len(indexes) for key, spent in total.items()} if indexes else {}


def judge(threads, markers, period, late_factor):
    by_process = collections.defaultdict(list)
    for thread in threads:
        by_process[thread.process].append(thread)
    host = [thread for thread in threads if not thread.process.startswith("guest")]
    verdicts = []
    for process, members in sorted(by_process.items()):
        if not process.startswith("guest"):
            continue
        shower, marker = presenter(members, markers)
        if shower is None or len(shower.begins[marker]) < 3:
            continue
        shows = shower.begins[marker]
        intervals = [after - before for before, after in zip(shows, shows[1:])]
        verdict = Verdict(process, marker, shows, period * 1000.0 if period else statistics.median(intervals),
                          late_factor)
        verdict.own = {thread.name for thread in members}
        verdicts.append((verdict, members + host))
    return verdicts


def report(verdict, threads, top, out):
    out.write(f"{verdict.process}: {len(verdict.intervals)} frames at {verdict.marker}, period "
              f"{verdict.period / 1000.0:.2f} ms, {len(verdict.late)} late\n")
    if not verdict.late or not verdict.on_time:
        return
    late = verdict.costs(threads, verdict.late)
    usual = verdict.costs(threads, verdict.on_time)
    idle = IDLE_SHARE * statistics.mean(verdict.intervals[index] for index in verdict.on_time)
    rows = sorted(((late.get(key, 0.0) - usual.get(key, 0.0), key) for key in set(late) | set(usual)
                   if usual.get(key, 0.0) < idle or key[0] in verdict.own), reverse=True)
    out.write(f"  {'more ms':>8} {'late ms':>8} {'usual ms':>8}  thread: scope\n")
    for more, key in rows[:top]:
        if more <= 0:
            break
        out.write(f"  {more / 1000.0:8.2f} {late.get(key, 0.0) / 1000.0:8.2f} {usual.get(key, 0.0) / 1000.0:8.2f}  "
                  f"{key[0]}: {key[1]}\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("trace", type=pathlib.Path, help="a .json timeline of tools/perfetto_trace.py")
    parser.add_argument("--marker", action="append", help="the scope that shows a frame; may be given more than once")
    parser.add_argument("--period", type=float, default=0.0,
                        help="the refresh period in milliseconds (default: each process's median interval)")
    parser.add_argument("--late", type=float, default=1.5, help="an interval over this many periods is late")
    parser.add_argument("--top", type=int, default=10, help="scopes printed per process")
    args = parser.parse_args()
    markers = tuple(args.marker) if args.marker else MARKERS
    verdicts = judge(load(args.trace, markers), markers, args.period, args.late)
    if not verdicts:
        raise SystemExit("no guest process ran a marker scope three times: was the guest armed deep enough?")
    for verdict, members in verdicts:
        report(verdict, members, args.top, sys.stdout)


if __name__ == "__main__":
    main()
