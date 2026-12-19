"""Run a staged Win64 Test executable and validate independent frame evidence."""
import argparse
import csv
import hashlib
import json
import math
import subprocess
import threading
import uuid

from probe_wire import verify
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path


class Sink(BaseHTTPRequestHandler):
    def do_POST(self):
        size = int(self.headers.get("Content-Length", "0"))
        if self.path != "/v1/events" or not 0 < size <= 131072:
            self.send_error(400)
            return
        data = self.rfile.read(size)
        if len(data) != size or len(self.server.batches) >= 64:
            self.send_error(400)
            return
        self.server.batches.append((self.headers.get("Content-Encoding", ""), data))
        self.send_response(202)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def log_message(self, *args):
        pass


def summary(values):
    ordered = sorted(values)
    return {f"p{q}": round(ordered[math.ceil(q * len(ordered) / 100) - 1], 5)
            for q in (50, 95, 99)} | {"max": round(ordered[-1], 5)}


def validate(info, rows, run, count, off, controls, fps, edges=False):
    if not (info["test"] is True and info["editor"] is False and info["platform"] == "Win64"
            and info["rhi"] in ("D3D11", "D3D12") and info["initialized"] is (not off)
            and info["flushed"] is (not off)
            and info["extraWorld"] is edges and info["traveled"] is edges
            and info["renderFrames"] > 0 and info["width"] > 0 and info["height"] > 0 and info["run"] == run
            and info["intervals"] == count and info["fpsLimit"] == fps
            and info["map"] == "Template_Default" and len(rows) == count + 1):
        raise ValueError(f"Unexpected runtime metadata or row count: {info}, {len(rows)}")
    first = int(rows[0]["frame"])
    for i, row in enumerate(rows):
        if int(row["frame"]) != first + i or int(row["calls"]) != int(not off):
            raise ValueError(f"Frame or callback mismatch at {i}: {row}")
        if int(row["paused"]) != int(controls and 200 <= i < 300):
            raise ValueError(f"Unexpected pause state at {i}")
        if float(row["dilation"]) != (0.25 if controls and 500 <= i < 600 else 1.0):
            raise ValueError(f"Unexpected dilation at {i}")
    result = {"firstFrame": first, "lastFrame": first + count}
    for key in ("begin_s",) if off else ("begin_s", "tick_s"):
        times = [float(row[key]) for row in rows]
        if not all(math.isfinite(t) and t > 0 for t in times):
            raise ValueError(f"Missing timestamp in {key}")
        intervals = [(b - a) * 1000 for a, b in zip(times, times[1:])]
        if min(intervals) <= 0:
            raise ValueError(f"Non-monotonic clock in {key}")
        result[key.removesuffix("_s") + "Ms"] = summary(intervals)
    return result


def execute(args):
    exe = args.exe.resolve(strict=True)
    if exe.name != "FdProbe-Win64-Test.exe":
        raise ValueError("Specify the staged inner Test executable")
    saved = exe.parents[2] / "Saved"
    base = saved / f"FdProbe-{args.run}"
    for suffix in (".json", ".csv", ".verified.json"):
        if base.with_suffix(suffix).exists():
            raise FileExistsError(f"Use an unused run number: {base}")
    with ThreadingHTTPServer(("127.0.0.1", 0), Sink) as server:
        server.batches = []
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        command = [str(exe), "-unattended", "-nosplash", "-nosound", "-windowed",
                   "-ResX=1280", "-ResY=720", "-d3d12", "-NoVSync", "-NoScreenMessages",
                   f"-FdPort={server.server_port}", f"-FdFrames={args.frames}",
                   f"-FdRun={args.run}", f"-FdFps={args.fps}"]
        run_id = str(uuid.uuid4()) if args.capture else ""
        case = args.capture or "idle"
        if run_id:
            command.extend(["-FdId=" + run_id, "-FdCase=" + case])
            args.controls = case == "controls"
            args.edges = case == "edges"
        if args.controls:
            command.append("-FdControls")
        if args.edges:
            command.append("-FdEdges")
        if args.off:
            command.append("-FdOff")
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        try:
            subprocess.run(command, cwd=exe.parent, check=True, timeout=args.timeout,
                           startupinfo=startup)
        finally:
            server.shutdown()
            thread.join()
    info = json.loads(base.with_suffix(".json").read_text(encoding="utf-8-sig"))
    with base.with_suffix(".csv").open(encoding="utf-8-sig", newline="") as stream:
        rows = list(csv.DictReader(stream))
    result = validate(info, rows, args.run, args.frames, args.off, args.controls, args.fps, args.edges)
    if args.off != (len(server.batches) == 0):
        raise ValueError(f"Unexpected loopback batch count: {len(server.batches)}")
    for i, (encoding, body) in enumerate(server.batches):
        base.with_suffix(f".{i}.pb" + (".gz" if encoding == "gzip" else "")).write_bytes(body)
    wire = verify(server.batches, info, rows, run_id, case)
    with exe.open("rb") as stream:
        digest = hashlib.file_digest(stream, "sha256").hexdigest()
    report = info | result | {"exeSha256": digest, "controls": args.controls, "loopbackBatches": len(server.batches),
                              "case": case, "wire": wire}
    text = json.dumps(report, indent=2, allow_nan=False)
    base.with_suffix(".verified.json").write_text(text + "\n", encoding="utf-8")
    print(text)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("exe", type=Path)
    parser.add_argument("--run", type=int, required=True)
    parser.add_argument("--frames", type=int, default=3600)
    parser.add_argument("--fps", type=int, default=60)
    parser.add_argument("--timeout", type=int, default=300)
    parser.add_argument("--controls", action="store_true")
    parser.add_argument("--edges", action="store_true")
    parser.add_argument("--off", action="store_true")
    parser.add_argument("--capture", choices=["normal", "abort", "identity", "early", "controls",
                                              "edges", "labels", "hitch", "overflow", "recovered"])
    options = parser.parse_args()
    if options.capture and (options.off or options.edges or options.controls):
        parser.error("Choose one capture or control mode")
    if not (1 <= options.run <= 2147483647 and 1000 <= options.frames <= 20000
            and 0 <= options.fps <= 1000 and options.timeout > 0):
        parser.error("Invalid run number, frame count, frame rate limit or timeout")
    execute(options)
