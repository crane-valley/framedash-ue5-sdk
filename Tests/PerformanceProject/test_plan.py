import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest
import uuid

SCRIPT = Path(__file__).resolve().parents[2] / "Samples/PerformanceRuns/New-FramedashRunPlan.ps1"


@unittest.skipUnless(shutil.which("pwsh"), "Requires PowerShell 7")
class RunPlanTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "plan.json"

    def make(self, *args):
        return subprocess.run(["pwsh", "-NoProfile", "-File", str(SCRIPT),
                               "-Output", str(self.path), "-Baseline", "1.0.0",
                               "-Candidate", "1.0.1", "-BaselineCommit", "a123",
                               "-CandidateCommit", "b456", "-Branch", "main",
                               "-Hardware", "pc01", "-Graphics", "high", *args],
                              env={**os.environ, "FRAMEDASH_API_KEY": "must-not-be-exported"},
                              text=True, capture_output=True, timeout=30)

    def test_ids_conditions_and_no_overwrite(self):
        result = self.make("-Scenario", "village")
        self.assertEqual(result.returncode, 0, result.stderr)
        content = self.path.read_text(encoding="utf-8-sig")
        plan = json.loads(content)
        self.assertNotIn("must-not-be-exported", content + result.stdout)
        a, repeat, b = plan["runs"]
        ids = [r["FRAMEDASH_PERFORMANCE_RUN_ID"] for r in (a, repeat, b)]
        self.assertEqual(len(set(ids)), 3)
        for run_id in ids:
            parsed = uuid.UUID(run_id)
            self.assertEqual((parsed.version, str(parsed)), (4, run_id))
        self.assertEqual(plan["compare"],
                         f"framedash run-diff --baseline {ids[0]} --repeat {ids[1]} --candidate {ids[2]} --format json")
        for key in a:
            if key != "FRAMEDASH_PERFORMANCE_RUN_ID":
                self.assertEqual(a[key], repeat[key])
            if key not in ("FRAMEDASH_PERFORMANCE_RUN_ID","FRAMEDASH_BUILD_ID","FRAMEDASH_GIT_COMMIT"):
                self.assertEqual(a[key], b[key])
        self.assertEqual(b["FRAMEDASH_TEST_SCENARIO"], "village")
        self.assertEqual(b["FRAMEDASH_BUILD_ID"], "1.0.1")
        self.assertEqual(b["FRAMEDASH_GIT_COMMIT"], "b456")
        self.assertNotEqual(self.make("-Scenario", "village").returncode, 0)
        self.assertEqual(content, self.path.read_text(encoding="utf-8-sig"))

    def test_invalid_labels(self):
        for value in ["   ", "x"*129, "a\nb"]:
            self.assertNotEqual(self.make("-Scenario", value).returncode, 0)
            self.assertFalse(self.path.exists())

    def test_partial_launch_inputs_do_not_create_plan(self):
        result = self.make("-Scenario", "village", "-BaselineExe", "missing.exe")
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(self.path.exists())

    @unittest.skipUnless(os.name == "nt", "Uses Windows executable paths")
    def test_launch_uses_only_selected_labels_and_correct_order(self):
        import sys
        folder = self.path.parent
        output = folder / "results.txt"
        worker = folder / "check.py"
        worker.write_text(
            'import os, sys\n'
            'assert "FRAMEDASH_API_KEY" not in os.environ\n'
            'with open(sys.argv[1],"a") as f:\n'
            '    f.write(os.environ["FRAMEDASH_BUILD_ID"]+" "+os.environ["FRAMEDASH_PERFORMANCE_RUN_ID"]+"\\n")\n',
            encoding="utf-8")
        result = self.make("-Scenario", "village", "-BaselineExe", sys.executable,
                           "-CandidateExe", sys.executable, "-GameArgsJson", json.dumps([str(worker), str(output)]))
        self.assertEqual(result.returncode, 0, result.stderr)
        plan = json.loads(self.path.read_text(encoding="utf-8-sig"))
        self.assertEqual(output.read_text().splitlines(), [
            r["FRAMEDASH_BUILD_ID"] + " " + r["FRAMEDASH_PERFORMANCE_RUN_ID"] for r in plan["runs"]])
