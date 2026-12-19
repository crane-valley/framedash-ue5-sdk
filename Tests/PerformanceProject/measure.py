"""Repeat the preliminary Win64 Test comparison with the same binary in a fixed order."""
import argparse
import csv
import json
import math
import random
import statistics
import subprocess
import sys
from pathlib import Path

ORDERS = ("ABC", "CBA", "BCA", "ACB", "CAB", "BAC", "ABC", "CBA", "BCA", "ACB")
MODES = {"A": ["--off"], "B": [], "C": ["--capture", "normal"]}
KEYS = ("p50", "p95", "p99", "h16", "h33", "h50", "h100")


def schedule(first, extend=False):
    for index, mode in enumerate("BBBB" + "".join(ORDERS) + "BCA"):
        capped = index >= 34
        yield first + index, mode, 3900 if capped else 3600, 60 if capped else 0
    if extend:
        for index, mode in enumerate("BCCB" * 10):
            yield first + 37 + index, mode, 3600, 0


def load(saved, number, mode, count, fps):
    prefix = saved / f"FdProbe-{number}"
    report = json.loads(prefix.with_suffix(".verified.json").read_text(encoding="utf8"))
    if (report["run"] != number or report["intervals"] != count or report["fpsLimit"] != fps
            or report["initialized"] != (mode != "A") or report["complete"] != (mode == "C")
            or report["case"] != ("normal" if mode == "C" else "idle") or report["controls"]
            or report["traveled"] or report["unfocused"] not in (0, count + 1)):
        raise ValueError(f"Invalid condition for run {number}")
    with prefix.with_suffix(".csv").open(encoding="utf-8-sig", newline="") as stream:
        t = [float(r["begin_s"]) for r in csv.DictReader(stream)]
    intervals = sorted((b-a) * 1000 for a, b in zip(t, t[1:]))
    if len(intervals) != count or not all(math.isfinite(v) and v > 0 for v in intervals):
        raise ValueError(f"Invalid clock for run {number}")
    stats = {f"p{q}": intervals[math.ceil(q * count / 100)-1] for q in (50, 95, 99)}
    if any(round(v, 5) != report["beginMs"][k] for k, v in stats.items()):
        raise ValueError(f"Reference timestamps differ for run {number}")
    stats.update({f"h{key}": 1000 * sum(v > limit for v in intervals) / count
                  for key, limit in zip((16, 33, 50, 100), (1000 / 60, 1000 / 30, 50, 100))})
    wire = report["wire"]
    return dict(run=number, mode=mode, fps=fps, intervals=count, seconds=t[-1]-t[0], **stats,
                peak=max(intervals), startUs=report["startUs"], endUs=report["endUs"],
                heartbeats=wire["heartbeats"], batches=len(wire["bytes"]), bytes=sum(wire["bytes"]),
                focused=report["unfocused"] == 0, exe=report["exeSha256"], engine=report["engine"],
                rhi=report["rhi"], width=report["width"], height=report["height"], map=report["map"])


def summarize(rows):
    if len(rows) not in (37, 77):
        raise ValueError("Expected all runs")
    if len({tuple(row[k] for k in ("exe", "engine", "rhi", "width", "height", "map", "focused"))
            for row in rows}) != 1:
        raise ValueError("Environment change")
    groups = [{r["mode"]: r for r in rows[i:i+3]} for i in range(4, 34, 3)]
    extra = [{r["mode"]: r for r in rows[i:i+2]} for i in range(37, len(rows), 2)]
    result = {}
    for a, b in ("BA", "CB", "CA"):
        pairs = groups + extra if a + b == "CB" else groups
        rng = random.Random(20261219)
        indices = [rng.choices(range(len(pairs)), k=len(pairs)) for _ in range(10000)]
        delta = {}
        for key in KEYS:
            values = [g[a][key] - g[b][key] for g in pairs]
            bootstrap = sorted(statistics.median(values[i] for i in trial) for trial in indices)
            delta[key] = dict(median=statistics.median(values), upper95=bootstrap[9499], pairs=values)
        result[a + "-" + b] = delta
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("saved", type=Path)
    parser.add_argument("--first", type=int, default=10)
    parser.add_argument("--execute", type=Path, help="Launch all 37 runs with this staged Test executable")
    parser.add_argument("--extend", action="store_true", help="Include 20 more B/C pairs. With --execute only launch these extra pairs.")
    args = parser.parse_args()
    cases = list(schedule(args.first, args.extend))
    if args.execute:
        if args.execute.resolve().parents[2] / "Saved" != args.saved.resolve():
            parser.error("Saved directory must belong to the staged game")
        for number, mode, count, fps in cases[37 if args.extend else 0:]:
            subprocess.run([sys.executable, "-B", str(Path(__file__).with_name("run_probe.py")),
                            str(args.execute), "--run", str(number), "--frames", str(count), "--fps", str(fps),
                            *MODES[mode]], check=True)
    rows = [load(args.saved, *item) for item in cases]
    comparison = summarize(rows)
    output = args.saved / (f"comparison-{args.first}" + ("-extended" if args.extend else ""))
    with output.with_suffix(".csv").open("w", newline="", encoding="utf8") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)
    output.with_suffix(".json").write_text(json.dumps(comparison, indent=2, allow_nan=False) + "\n", encoding="utf8")


if __name__ == "__main__":
    main()
