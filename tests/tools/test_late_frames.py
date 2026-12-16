import io
import json
import pathlib
import sys
import tempfile
import unittest

from tool_run import ROOT  # noqa: F401

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "tools"))

import late_frames  # noqa: E402

GUEST = 0x40000001
HOST = 7
PERIOD = 6000


def scope(pid, tid, name, start, length, inner=()):
    events = [{"ph": "B", "pid": pid, "tid": tid, "ts": start, "name": name}]
    for child, offset, child_length in inner:
        events += scope(pid, tid, child, start + offset, child_length)
    events.append({"ph": "E", "pid": pid, "tid": tid, "ts": start + length})
    return events


def capture(shows, extra):
    events = [{"ph": "M", "name": "process_name", "pid": GUEST, "args": {"name": "guest avvk 1"}},
              {"ph": "M", "name": "process_name", "pid": HOST, "args": {"name": "executor"}},
              {"ph": "M", "name": "thread_name", "pid": GUEST, "tid": 1, "args": {"name": "avvk present"}},
              {"ph": "M", "name": "thread_name", "pid": GUEST, "tid": 2, "args": {"name": "avvk app"}},
              {"ph": "M", "name": "thread_name", "pid": HOST, "tid": 3, "args": {"name": "worker"}}]
    for at in shows:
        events += scope(GUEST, 1, "WindowPresentQueue::show", at, 100)
    return events + extra


def judged(events, **options):
    with tempfile.TemporaryDirectory() as directory:
        path = pathlib.Path(directory) / "trace.json"
        path.write_text(json.dumps({"traceEvents": events}))
        threads = late_frames.load(path, options.get("markers", late_frames.MARKERS))
    return late_frames.judge(threads, options.get("markers", late_frames.MARKERS), options.get("period", 0.0),
                             options.get("late", 1.5))


class LateFrames(unittest.TestCase):
    def test_an_interval_over_one_and_a_half_periods_is_late_and_the_period_is_the_median(self):
        shows = [0, PERIOD, 2 * PERIOD, 4 * PERIOD, 5 * PERIOD]
        ((verdict, _),) = judged(capture(shows, []))
        self.assertEqual(verdict.period, PERIOD)
        self.assertEqual(verdict.late, [2])
        self.assertEqual(verdict.on_time, [0, 1, 3])

    def test_a_scope_s_own_time_leaves_out_the_scopes_it_called_and_is_cut_at_the_frame(self):
        shows = [0, PERIOD, 2 * PERIOD, 4 * PERIOD, 5 * PERIOD]
        waited = scope(GUEST, 2, "IcdRoot::wait_for_fences", 2 * PERIOD + 500, 9000,
                       inner=(("SrwLock::acquire", 1000, 7000),))
        ((verdict, threads),) = judged(capture(shows, waited))
        late = verdict.costs(threads, verdict.late)
        self.assertEqual(late[("avvk app", "IcdRoot::wait_for_fences > SrwLock::acquire")], 7000)
        self.assertEqual(late[("avvk app", "IcdRoot::wait_for_fences")], 2000)
        self.assertNotIn(("avvk app", "IcdRoot::wait_for_fences > SrwLock::acquire"), verdict.costs(threads, verdict.on_time))

    def test_the_host_s_threads_are_counted_beside_the_process_and_the_report_puts_the_late_cost_first(self):
        shows = [0, PERIOD, 2 * PERIOD, 4 * PERIOD, 5 * PERIOD]
        extra = scope(HOST, 3, "RingConsumer::service", 2 * PERIOD + 100, 8000)
        extra += scope(GUEST, 2, "Swapchain::acquire", 100, 300)
        ((verdict, threads),) = judged(capture(shows, extra))
        text = io.StringIO()
        late_frames.report(verdict, threads, 5, text)
        lines = text.getvalue().splitlines()
        self.assertIn("4 frames", lines[0])
        self.assertIn("1 late", lines[0])
        self.assertIn("worker: RingConsumer::service", lines[2])
        self.assertNotIn("Swapchain::acquire", text.getvalue())

    def test_a_host_thread_idling_through_the_frame_is_left_out_and_the_process_s_own_wait_is_kept(self):
        shows = [0, PERIOD, 2 * PERIOD, 4 * PERIOD, 5 * PERIOD]
        extra = scope(HOST, 3, "EventfdWake::run", 0, 5 * PERIOD)
        extra += scope(GUEST, 2, "Swapchain::acquire", 0, 5 * PERIOD, inner=(("ThreadWake::wait", 10, 5 * PERIOD - 20),))
        ((verdict, threads),) = judged(capture(shows, extra))
        text = io.StringIO()
        late_frames.report(verdict, threads, 5, text)
        self.assertNotIn("EventfdWake::run", text.getvalue())
        self.assertIn("avvk app: Swapchain::acquire > ThreadWake::wait", text.getvalue())

    def test_a_given_period_and_marker_replace_the_defaults_and_a_process_without_frames_is_left_out(self):
        shows = [0, 3000, 6000, 9000]
        events = capture(shows, scope(GUEST, 2, "D3d12Device::show", 0, 10))
        ((verdict, _),) = judged(events, period=1.0)
        self.assertEqual(verdict.late, [0, 1, 2])
        self.assertEqual(judged(events, markers=("Nothing::here",)), [])

    def test_a_capture_larger_than_one_read_and_names_that_come_after_the_scopes_load_whole(self):
        shows = [index * PERIOD for index in range(40)]
        events = capture(shows, [])
        events = [event for event in events if event["ph"] != "M"] + [event for event in events if event["ph"] == "M"]
        whole = late_frames.CHUNK
        late_frames.CHUNK = 64
        try:
            ((verdict, threads),) = judged(events)
        finally:
            late_frames.CHUNK = whole
        self.assertEqual(len(verdict.intervals), 39)
        self.assertEqual(verdict.process, "guest avvk 1")
        self.assertIn("avvk present", [thread.name for thread in threads])

    def test_ends_without_a_begin_are_ignored(self):
        events = capture([0, PERIOD, 2 * PERIOD], [{"ph": "E", "pid": GUEST, "tid": 2, "ts": 50}])
        ((verdict, threads),) = judged(events)
        self.assertEqual(verdict.late, [])
        self.assertEqual(verdict.costs(threads, verdict.late), {})


if __name__ == "__main__":
    unittest.main()
