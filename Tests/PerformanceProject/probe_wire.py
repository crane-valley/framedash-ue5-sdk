"""Check the actual HTTP bodies against the repository schema and raw Tick observations."""
import bisect
import gzip
import io
import struct
import tempfile
from pathlib import Path

from google.protobuf import descriptor_pb2, descriptor_pool, message_factory
from google.protobuf.json_format import MessageToDict
from google.protobuf.message import DecodeError
from grpc_tools import protoc


def batch_type():
    proto = Path(__file__).resolve().parents[4] / "packages/proto/framedash/v1/telemetry.proto"
    with tempfile.TemporaryDirectory() as tmp:
        output = Path(tmp) / "schema.pb"
        if protoc.main(["protoc", "-I" + str(proto.parent), "--descriptor_set_out=" + str(output), str(proto)]):
            raise ValueError("Could not compile telemetry.proto")
        files = descriptor_pb2.FileDescriptorSet.FromString(output.read_bytes())
    pool = descriptor_pool.DescriptorPool()
    pool.Add(files.file[0])
    return message_factory.GetMessageClass(pool.FindMessageTypeByName("framedash.v1.TelemetryBatch"))


def decode(batches):
    batch = batch_type()
    events = []
    for encoding, body in batches:
        try:
            if encoding == "gzip":
                with gzip.GzipFile(fileobj=io.BytesIO(body)) as stream:
                    body = stream.read(1024 * 1024 + 1)
            elif encoding:
                raise ValueError("Unknown encoding")
            if len(body) > 1024 * 1024:
                raise ValueError("Oversized batch")
            messages = batch.FromString(body).events
            if not 1 <= len(messages) <= 100:
                raise ValueError("Invalid event count")
            events.extend(messages)
        except (OSError, EOFError, DecodeError) as error:
            raise ValueError("Invalid batch") from error
    return events


def aggregate(intervals):
    edges = [i / 16 for i in range(1, 17)]
    edges.extend((2 ** group) * (1 + i / 16) for group in range(15) for i in range(1, 17))
    bins = [0] * 256
    for value in intervals:
        if not 0 < value < 32768:
            raise ValueError("Bad reference interval")
        bins[bisect.bisect_right(edges, value)] += 1
    metrics = {"pr.samples": len(intervals), "pr.dropped": 0, "pr.warmup_seen": 120,
               "pr.duration_ms": struct.unpack("<f", struct.pack("<f", sum(intervals)))[0]}
    for suffix, limit in zip(("16", "33", "50", "100"), (1000 / 60, 1000 / 30, 50, 100)):
        metrics["pr.hitch_" + suffix] = sum(v > limit for v in intervals)
    return metrics, bins


def verify(batches, info, rows, run_id, case):
    events = decode(batches) if batches else []
    markers = [e for e in events if e.event_name in ("perf_run_start", "perf_run_end")]
    result = {"bytes": [len(b) for _, b in batches], "gzip": sum(k == "gzip" for k, _ in batches),
              "heartbeats": sum(e.event_name == "perf_heartbeat" for e in events),
              "events": len(events), "markers": [MessageToDict(e, preserving_proto_field_name=True) for e in markers]}
    success = case in ("normal", "hitch", "labels")
    if info.get("complete", False) != success:
        raise ValueError("Wrong local completion result")
    if not run_id:
        if markers:
            raise ValueError("Unrequested capture")
        return result
    if case == "overflow":
        if any(e.event_name == "perf_run_end" for e in markers) or len(events) < 1100:
            raise ValueError("Buffer was not saturated or end was accepted")
        return result
    if case == "recovered" and len(events) < 1100:
        raise ValueError("Expected buffer saturation followed by a flush")
    if [e.event_name for e in markers] != ["perf_run_start", "perf_run_end"]:
        raise ValueError("Missing, duplicate or unordered markers")
    start, end = markers
    if start.timestamp_us >= end.timestamp_us or not start.session_id or start.session_id != end.session_id:
        raise ValueError("Invalid marker identity or timing")
    attrs = {"pr.v": "1", "pr.id": run_id, "pr.sdk": info["sdk"], "pr.method": "ue5-subsystem-tick-v1",
             "pr.scenario": "template-default", "pr.hardware": "probe-pc", "pr.graphics": f"vsync-off-limit-{info['fpsLimit']}",
             "pr.configuration": "Test/" + info["rhi"], "pr.resolution": f"{info['width']}x{info['height']}",
             "pr.commit": "181ef082-local", "pr.branch": "feature/ue5-test-environment",
             "pr.warmup": "120", "pr.target": str(info["intervals"])}
    if case == "labels":
        for label in ("scenario", "hardware", "graphics", "commit", "branch"):
            attrs["pr." + label] = "\u8a08" * 128
    for e in markers:
        if (e.source != 2 or e.build_id != "fd-probe-test" or e.platform != "Windows"
                or e.engine_version != info["engine"] or e.HasField("position") or e.map_id
                or e.HasField("camera_yaw") or e.HasField("camera_pitch") or e.fps or e.frame_time_ms
                or e.game_thread_ms or e.render_thread_ms or e.gpu_time_ms or e.memory_used_bytes):
            raise ValueError("Unexpected marker envelope")
    if dict(start.attributes) != attrs or start.metrics:
        raise ValueError("Invalid start")
    times = [float(r["tick_s"]) for r in rows]
    n = int(end.metrics.get("pr.samples", -1))
    if not 0 <= n <= info["intervals"] or ((success or case in ("abort", "recovered")) and n != info["intervals"]):
        raise ValueError("Unexpected sample count")
    if case in ("controls", "edges", "early", "identity") and n >= info["intervals"]:
        raise ValueError("Interrupted window kept running")
    metrics, bins = aggregate([(b - a) * 1000 for a, b in zip(times[:n], times[1:])])
    attrs["pr.state"] = "complete" if success else "incomplete"
    for i in range(8):
        attrs[f"pr.hist.{i}"] = ",".join(map(str, bins[32*i:32*i+32]))
    if dict(end.attributes) != attrs or dict(end.metrics) != metrics:
        raise ValueError(f"End differs from raw Tick data at {n} intervals: {dict(end.metrics)} vs {metrics}")
    if case == "hitch" and not metrics["pr.hitch_100"]:
        raise ValueError("Injected pause not observed")
    return result
