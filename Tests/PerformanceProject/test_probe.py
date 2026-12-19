import unittest

from run_probe import validate


class EvidenceTest(unittest.TestCase):
    def setUp(self):
        self.info = dict(test=True, editor=False, platform="Win64", rhi="D3D12",
                         initialized=True, flushed=True, extraWorld=False, traveled=False,
                         renderFrames=999, width=1280, height=720,
                         run=1, intervals=1000, fpsLimit=60, map="Template_Default")
        self.rows = [dict(frame=100 + i, begin_s=1 + i / 64, tick_s=1.001 + i / 64,
                          calls=1, paused=0, dilation=1.0) for i in range(1001)]

    def check(self, off=False, controls=False):
        return validate(self.info, self.rows, 1, 1000, off, controls, 60)

    def test_stable(self):
        result = self.check()
        self.assertEqual(result["tickMs"]["p99"], 15.625)
        self.assertEqual(result["beginMs"], result["tickMs"])

    def test_disabled(self):
        self.info.update(initialized=False, flushed=False)
        for row in self.rows:
            row.update(calls=0, tick_s=0)
        self.assertNotIn("tickMs", self.check(off=True))

    def test_reject_mislabeled_build(self):
        for key, value in (("renderFrames", 0), ("rhi", "Null"), ("test", False),
                           ("flushed", False), ("initialized", False), ("editor", True), ("run", 2)):
            with self.subTest(key=key):
                previous = self.info[key]
                self.info[key] = value
                with self.assertRaises(ValueError):
                    self.check()
                self.info[key] = previous

    def test_detect_bad_frame(self):
        for key, value in (("frame", 104), ("calls", 2), ("calls", 0), ("tick_s", "nan"),
                           ("tick_s", 0), ("begin_s", 1), ("paused", 1), ("dilation", 0.25)):
            with self.subTest(key=key):
                previous = self.rows[350][key]
                self.rows[350][key] = value
                with self.assertRaises(ValueError):
                    self.check()
                self.rows[350][key] = previous

    def test_controls(self):
        with self.assertRaises(ValueError):
            self.check(controls=True)
        for row in self.rows[200:300]:
            row["paused"] = 1
        for row in self.rows[500:600]:
            row["dilation"] = 0.25
        self.check(controls=True)

    def test_world_checks(self):
        with self.assertRaises(ValueError):
            validate(self.info, self.rows, 1, 1000, False, False, 60, True)
        self.info.update(extraWorld=True, traveled=True)
        validate(self.info, self.rows, 1, 1000, False, False, 60, True)

    def test_incomplete(self):
        self.rows.pop()
        with self.assertRaises(ValueError):
            self.check()


class MarkerTest(unittest.TestCase):
    def test_strict_thresholds_and_bins(self):
        from probe_wire import aggregate
        metrics, bins = aggregate([16, 1000 / 60, 1000 / 30, 50, 100, 32767.875])
        self.assertEqual([metrics["pr.hitch_" + n] for n in ("16", "33", "50", "100")], [4, 3, 2, 1])
        self.assertEqual([bins[i] for i in (80, 121, 255)], [2, 1, 1])
        self.assertEqual(sum(bins), 6)

    def test_reject_corrupt_payload(self):
        from probe_wire import decode
        with self.assertRaises(ValueError):
            decode([("gzip", b"fake")])


    def test_reject_unexpected_markers_and_false_completion(self):
        from probe_wire import batch_type, verify
        batch = batch_type()()
        batch.events.add(event_name="perf_run_end")
        with self.assertRaisesRegex(ValueError, "Unrequested"):
            verify([("", batch.SerializeToString())], {"complete": False}, [], "", "idle")
        with self.assertRaisesRegex(ValueError, "completion"):
            verify([], {"complete": True}, [], "run", "abort")

    def test_timing_only_in_isolated_test_copy(self):
        from tempfile import TemporaryDirectory
        from pathlib import Path
        from prepare import instrument
        for timing in (False, True):
            with TemporaryDirectory() as tmp:
                path = Path(tmp) / "Source/Framedash/Private/FramedashSubsystem.cpp"
                path.parent.mkdir(parents=True)
                path.write_text("\tconst double NowSeconds = FPlatformTime::Seconds();\n"
                                "\tif (PerformanceRun.IsValid()) TickPerformanceRun(NowSeconds);\n")
                instrument(Path(tmp), timing)
                text = path.read_text()
                self.assertEqual(text.count("TickPerformanceRun(NowSeconds)"), 1)
                self.assertEqual(text.count("FPlatformTime::Cycles64()"), 2 if timing else 0)
                with self.assertRaises(ValueError):
                    instrument(Path(tmp), timing)


class ComparisonTest(unittest.TestCase):
    def test_balanced_order_and_paired_differences(self):
        from measure import KEYS, schedule, summarize
        rows = []
        for n, mode, count, fps in schedule(10):
            row = dict(run=n, mode=mode, fps=fps, intervals=count, exe="x", engine="ue", rhi="dx",
                       width=1, height=1, map="same", focused=True)
            row.update({key: {"A": 0, "B": 3, "C": 4}[mode] + (n - 14) // 3 for key in KEYS})
            rows.append(row)
        self.assertEqual(len(rows), 37)
        self.assertEqual(sum(row["mode"] == "C" for row in rows[4:34]), 10)
        result = summarize(rows)
        self.assertEqual(result["C-B"]["p99"]["median"], 1)
        self.assertEqual(result["B-A"]["p50"]["upper95"], 3)
        self.assertEqual(result["C-A"]["p95"]["pairs"], [4] * 10)
        extra = list(schedule(10, True))[37:]
        self.assertEqual(len(extra), 40)
        extended = rows + [dict(rows[0], mode=m, run=n, p50=(1 if m == "C" else 0)) for n, m, _, _ in extra]
        self.assertEqual(len(summarize(extended)["C-B"]["p50"]["pairs"]), 30)
        rows[4]["exe"] = "different"
        with self.assertRaises(ValueError):
            summarize(rows)


if __name__ == "__main__":
    unittest.main()
