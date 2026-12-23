# Framedash UE5 SDK

Unreal Engine 5 plugin for collecting game telemetry and sending it to the Framedash platform.

## Use cases

- **Game telemetry:** capture custom gameplay events, world positions, automatic performance metrics, and build/session metadata.
- **Heatmap analytics:** explore cloud-aggregated player and performance hotspots in the Framedash dashboard or directly in the Unreal Editor level viewport. UE5 maps are Z-up (the default) and the UE5 editor does not draw Y-up maps (the heatmap API answers 409 there).
- **Performance regression CI:** label automated runs by build, compare candidates with `framedash perf-diff`, and fail CI when a configured regression threshold is exceeded.

## Requirements

- Unreal Engine 5.3 through 5.9. Install the release zip matching your engine version. Each zip pins `EngineVersion` and includes prebuilt Win64 editor binaries. If a release has no zip for your version, build from source with your project's engine. The source descriptor leaves `EngineVersion` unpinned.
- Release builds cover Win64 and Android on all seven versions. Pull requests sample 5.3 on Win64 and 5.6, 5.8 and 5.9 on Win64 and Android.
- The credential-leaking cross-origin redirect detection in the transport requires `IHttpBase::GetEffectiveURL` (UE 5.4+); on UE 5.3 that one defense is compiled out, and the rest of the SDK is unaffected.

## Win64 frame comparison on installed Unreal Engine

Choose a packaged **Development** game for an installed engine. Test remains supported for engines that can build that configuration. Use the GitHub ZIP for your UE minor version. Extract it to `Plugins/Framedash/Framedash.uplugin`, enable the plugin, restart the editor and package a Windows game. C++ modules using the API depend on `Framedash`. No engine source build is required for Development.

1. Initialize the Game Instance subsystem once with a project write key, endpoint and real build ID. Confirm the project permits this telemetry. Exclude COPPA-enabled organizations. Keep the analytics read key off the game PC.
2. In PowerShell 7 run the sample from the extracted plugin directory. Use the actual game build IDs and revisions. Replace the example labels with non-sensitive identifiers and fix power, graphics, input and camera settings.

```powershell
./Samples/PerformanceRuns/New-FramedashRunPlan.ps1 -Output ./trial.json -Baseline build-a -BaselineCommit abc123 -Candidate build-b -CandidateCommit def456 -Branch main -Scenario town -Hardware pc01 -Graphics dx12-high-60
```

3. At the start of the repeatable route on the game thread, after the viewport is ready, use **Begin Performance Run From Environment**. Save its output UUID on success. This node reads the plan variables once and checks the effective build ID. For a Blueprint project that sets the build ID from CI, use **Begin Automated Session From Environment** after initialization and before capture. Verify the actual executable matches the selected build. For manual control, **Begin Performance Run** still accepts an options struct and a fresh lowercase UUID v4. In `BeginPlay`, the viewport can exist with size `0x0`, and a capture begun then does not start. Begin from `Tick` once its size is above zero.
4. Poll **Is Performance Run Window Ended** while active. Close once with **End Performance Run**. For failure, cancellation or timeout use false. After measurement call **Flush Blocking** with 10000 ms at a safe pause point. Record both return values. A successful flush alone cannot confirm a complete run. The default window is 120 warm-up intervals and 3600 measured intervals. No capture starts automatically.
5. To launch all three games, add `-BaselineExe 'D:/A/Game.exe' -CandidateExe 'D:/B/Game.exe'` (the `<Project>.exe` at the top of each packaged Windows folder) to the plan command in step 2. Use a new output path for every attempt. To pass game switches, add e.g. `-GameArgsJson '["-windowed","-ResX=1920","-ResY=1080"]'`. Use only trusted local game executables and a dedicated session without analytics credentials. Keep keys out of arguments, labels and plans. The launcher supplies the seven metadata variables to each child in turn and removes `FRAMEDASH_API_KEY`. Other variables pass through, so set the `events:write` key in a variable of your own in the shell that starts the launcher. Set `bAutoInitialize=False` and pass the value to `InitializeTelemetry`. If you omit both paths, the script only writes the three environments and prints the comparison command for your own runner.

Exit the game after each route or let the test driver exit after flushing. Do not reuse a plan for another set. On the analysis machine run the printed `framedash run-diff` command with a matching CLI and server, project ID and `analytics:read` access within seven days. Check all three IDs and the configuration. Exit 0 indicates comparable evidence, 2 indicates inconclusive evidence and 1 indicates a command or API error.

On Windows a normal exit always gives `0`, so the launcher goes on after a failed capture unless the game sets the code; this helper sets it after the normal shutdown, and unsent events are still saved for the next launch. It needs `"HAL/PlatformMisc.h"` and `"Misc/CoreDelegates.h"` (see the [complete sample](https://docs.framedash.dev/en/guides/ue5-performance-runs/)):

```cpp
void AMyGameMode::ExitAfterCapture(bool bSucceeded)
{
    if (!bSucceeded)
    {
        // Windows ignores the code of a normal exit, so set it once the normal shutdown has run.
        FCoreDelegates::OnExit.AddLambda([] { FPlatformMisc::RequestExitWithStatus(true, 1); });
    }
    FPlatformMisc::RequestExit(false);
}
```

The method is `ue5-subsystem-tick-v1`. Keep Development and Test, different RHIs, different UE or SDK versions, and Unity runs separate. The SDK labels `Development/D3D12` and `Test/D3D12` independently. Editor/PIE, Shipping, Debug, DebugGame, dedicated servers, NullRHI and non-Windows targets cannot start these captures. Keep focus, world, time dilation, viewport size and identity stable. Development timings include its own engine instrumentation. Validate shipping performance separately.

## Structure

```
sdks/ue5/                     # Standalone redistributable plugin (drop into Plugins/Framedash/)
  Framedash.uplugin
  Source/Framedash/
    Public/                   # Public headers
    Private/                  # Implementation (including generated Proto/)
  Source/ThirdParty/nanopb/   # Vendored nanopb runtime and zlib license
  Resources/
  Tests/                      # Engine-independent unit tests (GoogleTest)
```

## Plugin Modules

| File | Description |
|------|-------------|
| `FramedashSubsystem.h/cpp` | Game Instance Subsystem — main entry point, lifecycle management |
| `FramedashSettings.h/cpp` | Project settings (API key, endpoint, sampling config) |
| `FramedashTypes.h` | Shared type definitions |
| `FramedashPerformanceCollector` | Automatic frame time, GPU time, memory collection via `stat unit` globals |
| `FramedashEventBuffer` | Batched event buffering |
| `FramedashPersistenceProvider` | Offline queue persistence for unsent events |
| `FramedashSessionManager` | Session ID and device metadata |
| `FramedashSamplingPolicy` | Configurable event sampling |
| `FramedashTransport` | HTTPS transport with Protobuf serialization |

## Proto Generation

The UE5 SDK uses [nanopb](https://github.com/nanopb/nanopb) to serialize Protobuf payloads. The generated C code (`telemetry.pb.h`, `telemetry.pb.c`) is committed to the repo — you only need to regenerate after changing the canonical proto schema.

**Single source of truth**: `packages/proto/framedash/v1/telemetry.proto`. The SDK does **not** have its own `.proto` copy.

### Regenerating nanopb Code

```bash
# Prerequisites (one-time): hash-pinned nanopb + protobuf in a fresh virtualenv
python -m venv ~/.venvs/nanopb && . ~/.venvs/nanopb/bin/activate  # Windows: ~/.venvs/nanopb/Scripts/Activate.ps1
pip install --require-hashes --only-binary=:all: -r packages/proto/scripts/requirements-nanopb.txt

# Generate
pnpm --filter @framedash/proto generate:nanopb

# Verify generation matches committed files
pnpm --filter @framedash/proto check-freshness:nanopb
```

The `.options` file (`Private/Proto/telemetry.options`) controls nanopb field types (FT_CALLBACK for strings/maps, FT_STATIC for scalars). Edit this file if new dynamic-length fields are added to the proto.

## Automatic Events

The SDK automatically sends the following events with `Source=Automated`. These bypass sampling policy and always fire regardless of the configured sampling rate.

| Event | Trigger | Description |
|-------|---------|-------------|
| `session_start` | Once, on initialization | Guarantees the backend sees at least one event per session |
| `perf_heartbeat` | Every 10 seconds (via `Tick()`) | Continuous performance baseline (FPS, frame time, game thread, render thread, GPU time, memory) |

Both events include full performance metrics from `FramedashPerformanceCollector`.

## Automatic Flush

The SDK requests a flush at 100 buffered events, after 30 seconds, or when its
payload estimate reaches 102,400 bytes. The estimate is a fixed 500 bytes per
event; it does not measure attribute text, encoded Protobuf, or gzip bytes.
With the defaults, the 100-event trigger fires before the size estimate reaches
its limit. For example, 80 attribute-heavy events still count as 40,000 estimated
bytes even when their encoded payload is larger than 100 KiB. Transport separately
splits oversized serialized requests to respect its payload limit.

## Offline Queue

The SDK persists unsent events to
`Project/Saved/Framedash/offline-queue-<hash>.json` when the game shuts down
with buffered telemetry, when the app moves to the background on mobile, or
when a transient send failure exhausts retries. On iOS, background persistence
triggers on will-deactivate rather than will-enter-background. The queue is
restored on the next SDK initialization and replayed through the normal batch
path. When backgrounding persists events while the queue file holds only the
in-memory persisted prefix, those events remain in the buffer and are delivered
on resume in the same process; if the file also holds events not in memory, they
are delivered on the next launch. Nothing is reloaded from disk on resume.

Queue writes run in order on a background worker; shutdown and backgrounding
wait for them on the game thread. A rewrite interrupted by a crash leaves its
temporary file behind; if the queue file is missing at startup, the newest
temporary file that parses is adopted. The queue is capped at 1,000 events; the cap
never trims the head, and refused events stay in the event buffer, where later
flushes try to send them again; they can be lost if the process terminates
before they are sent or saved. Within one
process only one instance writes a given queue file; a second GameInstance
with the same endpoint and API key (for example a PIE client) runs without
offline persistence.

`<hash>` is an FNV-1a hash of the endpoint URL and API key (the same scheme as
the Unity SDK), so events queued against one project or environment are never
sent to another after a configuration change or key rotation. A queue file
written by an earlier SDK version (`offline-queue.json`) is renamed to the
queue file of the first configuration that initializes after the upgrade,
unless that configuration already has a queue file; then the legacy file is
left untouched and not merged.

Offline queueing is enabled by default. To disable disk persistence, set:

```ini
[/Script/Framedash.FramedashSettings]
bEnableOfflineQueue=False
```

The persisted queue is capped at 1,000 events; when it is full, events already
in the queue keep their place and incoming events it cannot take are not
written; they stay in the in-memory event buffer, where later flushes try to
send them again, and can be lost if the process ends before they are sent or
saved. During play, queue writes run on a background worker and do not block
gameplay; only shutdown and backgrounding wait for them.

## Performance Collection

Uses `FApp::GetDeltaTime()` for wall-clock frame time. GPU time is collected via `RHIGetGPUFrameCycles()` and converted to milliseconds. Game thread and render thread timing use `GGameThreadTime` / `GRenderThreadTime` globals from the RenderCore module. See the [Automatically Collected Data](https://docs.framedash.dev/en/sdk/unreal/#automatically-collected-data) section of the UE5 SDK guide for details on the collected frame-timing metrics.

## Field Limits

Every event field is clamped client-side to the Framedash ingest limits before
it is buffered. The ingest validator rejects an entire batch if any single field
is out of range (a 202 is returned first, then the batch is dropped during
processing), so the SDK normalizes each field so one bad value cannot lose
unrelated events in the same flush.

| Field | Limit | Over-limit handling |
|-------|-------|---------------------|
| `event_name` | 1–128 chars | Empty/whitespace-only dropped; longer truncated to 128 |
| `map_id` | ≤ 128 chars | Truncated to 128 |
| `build_id` | ≤ 128 chars | Truncated to 128 (once, at initialization) |
| `player_id` | ≤ 128 chars | Trimmed, then truncated to 128 |
| Position `x`/`y`/`z` | finite, \|v\| ≤ 1e9 | NaN/Inf → 0; magnitude clamped to ±1e9 |
| Attributes | ≤ 50 entries | Extra entries and empty keys dropped |
| Attribute key / value | ≤ 64 / ≤ 512 chars | Truncated |
| Metrics | ≤ 50 entries | Extra entries, empty keys, and NaN/Inf values dropped |
| Metric key | ≤ 64 chars | Truncated |
| `fps` | 0–1000 | Clamped (NaN/negative → 0) |
| `frame_time_ms` / `gpu_time_ms` / `game_thread_ms` / `render_thread_ms` | 0–10000 | Clamped (NaN/negative → 0) |
| `memory_used_bytes` | 0–64 GiB | Negative → 0; above 64 GiB capped |
| `platform` / `engine_version` | ≤ 64 chars | Auto-collected; truncated (a custom engine branch name can exceed the cap) |

Truncation counts UTF-16 code units (via `TruncateToUtf16Units`), matching the
server's string-length semantics on every platform (UE's `TCHAR` is 2 bytes on
Windows but 4 bytes on Linux/macOS, so a raw `FString::Len()`/`Left()` would
under-count non-BMP characters). These caps mirror the Godot and Unity SDKs and
stay in sync with `packages/ingest-core/src/config.ts`.

## Camera Direction

When **Capture Camera Rotation** is enabled (the default), every event records the local player's camera yaw and pitch, which powers the direction breakdown on the heatmap cell-detail view. The SDK samples the active `PlayerCameraManager` rotation each tick on the game thread and stamps events from that cached snapshot; like all SDK methods, `Track()` is intended to be called on the game thread. Capture is skipped on dedicated servers and before a local `PlayerController` exists, so it never affects headless builds. Yaw is normalized to `[0, 360)` and increases clockwise; the direction chart labels yaw 0 as North, with the engine's forward axis as that reference (a game world has no geographic North, so the compass labels are relative). Pitch is `[-90, 90]` (+90 = looking up).

Disable it under **Project Settings > Plugins > Framedash > Capture Camera Rotation**, or set `bCaptureCameraRotation=False` in `Config/DefaultGame.ini`.

## Disk I/O Metrics

When **Track Disk IO** is enabled (`bTrackDiskIo`, **off by default**), the SDK chains a lightweight `IPlatformFile` wrapper at initialization that counts synchronous disk reads, and attaches the window totals since the previous heartbeat as metrics on each `perf_heartbeat` event:

| Metric key | Meaning |
|------------|---------|
| `io.read_bytes` | Bytes read since the last heartbeat |
| `io.read_time_ms` | Wall time spent in reads, in milliseconds |
| `io.read_ops` | Number of read operations |

These ride in the generic metrics map (no proto/schema change), so query them via the data-export / query REST API (e.g. `metrics['io.read_bytes']`). First-class `perf-diff` build-over-build comparison of `io.*` is Phase 2; the `framedash perf-diff` / builds-compare API currently compares only `frame_time`, `memory`, and `gpu_time`. The keys are attached **only** when the session enabled a collection source -- `bTrackDiskIo` was on, or `ReportIoSample` was accepted this session -- and **only** on `perf_heartbeat` events; an absent key means "not collected" (distinct from a collected `0`).

The counters are process-wide and cumulative: each heartbeat reports the read volume in that window (cumulative minus the previous heartbeat's baseline). With multiple simultaneous `GameInstance`s (e.g. multi-client PIE) each instance keeps its own baseline, so every instance reports the same process-wide I/O for its own interval rather than one instance draining the window from the others.

The attach decision is **session-scoped**, not process-lifetime: in a single process that runs several telemetry sessions (typical of the UE Editor / PIE), a later session with disk-IO tracking off and no manual feed emits **no** `io.*` keys even if an earlier session in the same process collected I/O.

Enable it under **Project Settings > Plugins > Framedash > Track Disk IO**, or set `bTrackDiskIo=True` in `Config/DefaultGame.ini`. It is opt-in because wrapping the platform file layer is invasive; a failed install is swallowed and never disrupts the game. The wrapper is installed once and is never unchained -- shutting a subsystem down only stops counting once the last instance that enabled it shuts down (enablement is reference-counted).

**IoDispatcher / Nanite bypass caveat:** the IoDispatcher/IoStore path (zen loader, Nanite streaming, bulk data) and async reads bypass `IPlatformFile` on some platforms, so the automatic counters **undercount** Nanite-heavy or async-streamed I/O. Nanite-specific streaming metrics are deferred to a later phase.

**Self-exclusion caveat:** the SDK's own offline-queue file (`Project/Saved/Framedash/offline-queue-<hash>.json`) is read through the same wrapper, so the SDK excludes its own persistence reads from the counters (via a thread-local suppression scope around the read). This prevents a false `io.read_*` spike in sessions that recover persisted telemetry; those reads are therefore not reflected in `io.*`.

### Manual feed (`ReportIoSample`)

For Shipping builds, custom loaders, or a virtual file system the wrapper cannot see, report reads yourself. This accumulates into the same heartbeat window and works **regardless** of the `bTrackDiskIo` setting:

```cpp
if (UFramedashSubsystem* Framedash = GetGameInstance()->GetSubsystem<UFramedashSubsystem>())
{
    // Bytes read, wall time in ms, and number of read operations for a load.
    Framedash->ReportIoSample(/*Bytes=*/1048576, /*ReadTimeMs=*/12.5f, /*Ops=*/8);
}
```

A sample with any negative or non-finite component is dropped in full (no accumulation, no io.* activation) -- same contract as the Unity and Godot SDKs -- so a bad sample can neither poison the window nor activate misleading zero windows.

## Memory Detail Metrics

When **Track Memory Detail** is enabled (`bTrackMemoryDetail`, **off by default**), the SDK samples memory-category usage at the heartbeat cadence and attaches it as `mem.*` metrics on each `perf_heartbeat` event:

| Metric key | Meaning | Source |
|------------|---------|--------|
| `mem.vram` | Video memory in use, in bytes (streaming + non-streaming texture allocations) | RHI texture memory stats -- always available |
| `mem.textures` | LLM `Textures` tag bytes | Low-Level Memory tracker -- only with `-llm` |
| `mem.meshes` | LLM `Meshes` tag bytes | Low-Level Memory tracker -- only with `-llm` |
| `mem.audio` | LLM `Audio` tag bytes | Low-Level Memory tracker -- only with `-llm` |

`mem.vram` is read from the RHI (`RHIGetTextureMemoryStats`) and works on every RHI without any special launch flag; it reports the sum of streaming and non-streaming **texture** allocations (the closest RHI proxy for live VRAM footprint -- not the hardware capacity or the streaming-pool budget). It is omitted on headless / `-nullrhi` builds where no RHI is present.

The `mem.textures` / `mem.meshes` / `mem.audio` breakdown requires the **Low-Level Memory tracker** to be both compiled into the build **and** enabled at runtime (launch the engine with `-llm`). When LLM is unavailable or disabled, only `mem.vram` is emitted. A category whose tag reports no tracked bytes stays **absent** (an absent key means "not collected", distinct from a collected `0`).

These ride in the generic metrics map (no proto/schema change), so query them via the data-export / query REST API (e.g. `metrics['mem.vram']`). They are attached when the session enabled the setting; the attach decision is **session-scoped** (a later session in the same process with the setting off emits no `mem.*`). Sampling reads cached RHI/LLM counters at the 10s heartbeat cadence, so it adds no per-frame work.

**Where the keys attach (spatial heatmap).** `perf_heartbeat` has no world position (empty `map_id`), so the spatial heatmap grid -- which buckets by `map_id` and cell bounds -- never sees the heartbeat's metrics. To make per-cell memory heatmaps work, the SDK attaches the same `mem.*` sample to two places:

- every `perf_heartbeat` (as with `io.*`), for time-series / `metrics[...]` queries; and
- every **position-qualified** tracked event (any event you send with a non-empty `map_id`), so the grid can aggregate memory per cell.

Position-qualified events carry a **cached** sample (refreshed at the 10s heartbeat cadence, plus one lazy sample taken on the first qualifying event so the initial window is not blind) -- no engine sampling or string building happens per event. Events with an empty `map_id` (other than `perf_heartbeat`) get nothing. If you pass your own `mem.*` key in a `TrackWithData` metrics map, **your value wins** (the SDK-injected key is overridden). Absent categories stay absent on events exactly as on the heartbeat.

Enable it under **Project Settings > Plugins > Framedash > Track Memory Detail**, or set `bTrackMemoryDetail=True` in `Config/DefaultGame.ini`. It is opt-in (default OFF), so default sessions keep the zero-allocation event path untouched. A sampler failure degrades to an absent key and never disrupts the game (fail-safe).

## Map/Level Load-Time

Measure how long a level takes to load and emit it as a `map_load` event. The load time rides the generic metrics map (`load_time_ms`) and the loaded map name rides the attributes map as `attributes["map_name"]`. `map_id` is left **empty** on purpose (like `perf_heartbeat`): a `map_load` has no world position, so an empty `map_id` keeps it out of the spatial heatmap and the activation gate, which key on a non-empty `map_id`. There is no dedicated proto or ClickHouse column yet (web/CLI charts, grouped by `attributes['map_name']`, and `perf-diff` gating land in a follow-up PR). Query it today via the data-export / query REST API (e.g. `metrics['load_time_ms']`). The event flows through the normal `Track` path, so it is sampled and buffered like any other event. All three methods are Blueprint-callable, fail-safe (never disrupt the game), no-ops before initialization, and **game-thread only** (the Track path reads game-thread-only perf state -- dispatch back to the game thread if a custom loader completes on a worker thread).

```cpp
if (UFramedashSubsystem* Framedash = GetGameInstance()->GetSubsystem<UFramedashSubsystem>())
{
    // Time a load with the built-in timer:
    Framedash->BeginMapLoad(TEXT("world_1"));
    // ... load the level ...
    Framedash->EndMapLoad();   // emits map_load (map_name="world_1", load_time_ms=elapsed)

    // Or report a time you measured yourself (custom/streaming loaders):
    Framedash->ReportMapLoad(TEXT("world_1"), /*LoadTimeMs=*/842.0);
}
```

The timer uses a monotonic wall clock (`FPlatformTime::Seconds`), so a paused game or time dilation does not distort the measurement. Calling `BeginMapLoad` again before `EndMapLoad` replaces the pending measurement; `EndMapLoad` with no pending `BeginMapLoad` is a no-op. A NaN/Infinity/negative `ReportMapLoad` time is dropped (not clamped).

## Quick Start

### 1. Add Plugin to Your Project

Copy the plugin (the `sdks/ue5/` folder) into your project as `Plugins/Framedash/`, then add to your `.uproject`:

```json
{
  "Plugins": [{ "Name": "Framedash", "Enabled": true }]
}
```

### 2. Add Module Dependency

In your module's `Build.cs`:

```csharp
PrivateDependencyModuleNames.Add("Framedash");
```

> **Note:** Without this step, `#include "FramedashSubsystem.h"` will fail to compile. Enabling the plugin in `.uproject` alone is not enough.

### 3. Initialize

**Option A — Auto Initialize (recommended):** Add to `Config/DefaultGame.ini`:

```ini
[/Script/Framedash.FramedashSettings]
ApiKey=your-api-key
bAutoInitialize=True
```

No C++ code required. The subsystem reads these settings on startup.

These settings are also editable in **Project Settings > Plugins > Framedash**.

The editor heatmap uses separate settings under **Editor Preferences > Plugins > Framedash Heatmap** for its API URL, project ID, read key, and display options.
A read key from `FRAMEDASH_ANALYTICS_API_KEY` is available to the default origin or
to the base URL in `FRAMEDASH_API_BASE_URL`, which overrides the preference.
For a self-hosted API, set the base URL in the environment before launching the editor or enter the read key in Editor Preferences.

**Option B — Manual Initialize from C++ or Blueprint:**

`InitializeTelemetry` is Blueprint-callable: get the Framedash Game Instance
Subsystem and call **Initialize Telemetry** with the key supplied by your host.
Disable `bAutoInitialize` when using manual initialization. The plugin does not
provide a Blueprint node that reads an API key from the process environment.
For a local Blueprint-only test, put the same settings from Option A in the
project's untracked `Saved/Config/WindowsEditor/Game.ini`; keep that private file
out of source control and remove the test key after use. This requires no change
to the packaged `Config/DefaultGame.ini` or the plugin's defaults.
If overriding the endpoint in an `.ini` file, quote the URL, for example
`EndpointUrl="http://127.0.0.1:3001"`; UE otherwise truncates it at `//`.

```cpp
#include "FramedashSubsystem.h"

if (auto* Subsystem = GetGameInstance()->GetSubsystem<UFramedashSubsystem>())
{
    Subsystem->InitializeTelemetry(TEXT("your-api-key"));
}
```

### 4. Track Events

```cpp
if (auto* Framedash = GetGameInstance()->GetSubsystem<UFramedashSubsystem>())
{
    Framedash->Track(TEXT("player_death"), TEXT("Map01"), PlayerLocation);
}
```

### 5. Sampling

The global `SamplingRate` (project settings) applies to all `Player`-source
events; automatic events bypass sampling. High-frequency events can opt into
a lower per-event-name rate that overrides the global rate:

```cpp
if (auto* Framedash = GetGameInstance()->GetSubsystem<UFramedashSubsystem>())
{
    Framedash->SetEventSamplingRate(TEXT("ai_pathfind_step"), 0.05f); // ~5%
    Framedash->RemoveEventSamplingRate(TEXT("ai_pathfind_step"));      // back to global
}
```

`SetEventSamplingRate` and `RemoveEventSamplingRate` are also Blueprint-callable.

### 6. Automated profiling sessions (CI)

For build-over-build performance gating, tag a run's events with build metadata
so the dashboard and `framedash perf-diff` can compare one build against another.
Call this once after `InitializeTelemetry()` in your automated-test / profiling
entry point:

```cpp
if (auto* Framedash = GetGameInstance()->GetSubsystem<UFramedashSubsystem>())
{
    Framedash->BeginAutomatedSession(
        CommitSha,             // -> stamped as the first-class build_id field
        TEXT("main"),          // -> ci.branch attribute
        CommitSha,             // -> ci.commit attribute
        TEXT("boot_to_menu")); // -> ci.scenario attribute

    // ... run the scenario; gameplay + perf_heartbeat events are now tagged ...

    Framedash->Flush();
    Framedash->EndAutomatedSession();
}
```

`Branch`, `Commit`, and `Scenario` ride in the existing event `attributes` map
(`ci.*`), so nanopb is not regenerated; the tags apply to every event, including
the automatic `perf_heartbeat` that carries the frame-time / memory / GPU metrics.
A per-event attribute with the same key overrides the session value.

If your CI harness exports the standard Framedash variables (`FRAMEDASH_BUILD_ID`,
`FRAMEDASH_GIT_BRANCH`, `FRAMEDASH_GIT_COMMIT`, `FRAMEDASH_TEST_SCENARIO`) -- the
`framedash run-profile-test` runner exports these for you -- call the
no-argument `BeginAutomatedSessionFromEnvironment()` instead. All three functions
are Blueprint-callable. Then gate the build in CI with
`framedash perf-diff --baseline <old_build_id> --candidate <new_build_id> --fail-on-regression`.

Two things to know when wiring this into a real pipeline:

- `build_id` is the dimension `perf-diff` compares. It groups and compares by
  `build_id` (optionally narrowed by map/platform), not by `ci.scenario`, so two
  scenarios under one `build_id` fold into a single aggregate. To compare
  scenarios independently, give each its own `build_id` (for example
  `<commit>-<scenario>`) and treat `ci.scenario` as a queryable label rather than
  a `perf-diff` split key.
- The `ci.*` tags live in the event `attributes` map, which COPPA-redacted
  projects strip on ingest -- under COPPA only `build_id` survives. If you run
  automated profiling on a COPPA project, make `build_id` carry everything the
  comparison must distinguish.

### 7. Guaranteed delivery (`FlushBlocking`)

`Flush()` is fire-and-forget: it starts a send and returns immediately, and the
periodic 30s cadence keeps the queue moving. At moments where you can afford a
short block and want to *confirm* delivery -- level end, a checkpoint, or just
before quit -- call `FlushBlocking(TimeoutMs)` instead:

```cpp
if (auto* Framedash = GetGameInstance()->GetSubsystem<UFramedashSubsystem>())
{
    // Blocks the game thread up to 3s until everything buffered (including
    // offline-queue and in-flight batches) is confirmed delivered.
    const bool bDelivered = Framedash->FlushBlocking(3000);
}
```

It returns `true` only when every event buffered at call time was delivered
within the budget (or there was nothing to send), and `false` on timeout, a send
failure that left events queued for retry, a non-positive `TimeoutMs`, when the
SDK is not initialized or sending is disabled (endpoint-security fail-closed), or
when called off the game thread. A batch whose delivery is confirmed only after
the budget elapsed is still acknowledged (never resent); the `false` return then
reports only the budget overrun. Guarantees:

- **Blocks the game thread** for up to `TimeoutMs` while it drains only
  transport-owned Framedash dispatch and completion queues -- call it only at safe
  pause points, never every frame or from a gameplay hot path (use `Flush()` there).
  It does not tick UE's process-global HTTP manager or drain the shared game-thread
  task graph. Async-cadence serialization already in progress, primary HTTP results,
  and direct-socket fallback results all cross these isolated queues. Blocking
  serialize/gzip work is split to a conservatively estimated 1 MiB of UTF-8 data per
  chunk and re-checks the deadline between CPU units; a single event is the
  unavoidable residual unit. If one wave fails, later waves remain buffered so the
  offline queue's durable prefix can never be acknowledged out of order.
  Ticker-scheduled retries and reactive 413 redispatch remain asynchronous.
  `TimeoutMs` is clamped to at most 30000 ms.
- **No event loss** on `false` for timeouts and transient failures: undelivered
  events stay buffered, persisted, or tracked in flight; the offline-queue durability
  is unchanged. With the offline queue **disabled**, a batch still in flight at the
  deadline is not copied preemptively: eventual success settles it without a duplicate,
  while retry exhaustion re-enqueues it once in memory. As with any queue-off telemetry,
  an unresolved batch does not survive immediate process exit. A permanent server
  rejection (e.g. an invalid API key 401 or an unsplittable oversized batch) removes the
  tracked batch without retry -- identical to the async `Flush()` poison-drop policy.
  `FlushBlocking` surfaces that drop as `false` instead of silent success.
- **Fail-safe**: never throws or crashes, and the SDK keeps operating normally
  after the call returns either way.

`FlushBlocking` is Blueprint-callable.

## Collecting Only After Consent

The SDK collects nothing until it is initialized, so a game that needs the
player's consent first initializes it after the player has agreed:

- Turn **Auto Initialize** off in **Project Settings > Plugins > Framedash**
  (`bAutoInitialize=False`). With it on and an API key set, the subsystem
  initializes itself when the game instance starts.
- Call `InitializeTelemetry()` once the player has consented.

Until then the subsystem does nothing: there is no session, the offline queue
file is not read, and no request is made. Calls made before that drop their
input (`Track()` logs a warning).

To stop collection, discard buffered data, or delete the offline queue file,
see [Handling Consent Withdrawal](#handling-consent-withdrawal).

## Handling Consent Withdrawal

If a player withdraws consent while the game is running, call
`ShutdownAndDiscardTelemetry()` on the Framedash subsystem:

```cpp
// Store the player's consent choice in game settings:
SavePlayerConsent(false);

if (UFramedashSubsystem* Framedash = GetGameInstance()->GetSubsystem<UFramedashSubsystem>())
{
    const bool bQueueDeleted = Framedash->ShutdownAndDiscardTelemetry();
    if (Framedash->IsInitialized())
    {
        // Call was refused (for example called off the game thread, or a discard
        // is already running). The session keeps running; call from the game thread.
    }
    else if (!bQueueDeleted)
    {
        // The SDK is not running and the stored queue file may remain, so retry
        // DeleteOfflineQueue:
        const bool bDeleted = Framedash->DeleteOfflineQueue(ApiKey, EndpointUrl);
        if (!bDeleted)
        {
            // While deletion returns false, keep the consent-withdrawn state
            // and retry later or at next startup.
        }
    }
}
```

Both `ShutdownAndDiscardTelemetry()` and `DeleteOfflineQueue()` are
**Blueprint-callable**.

### What It Does

- Ends the active telemetry session.
- Discards buffered events and batches still owned by the SDK without sending or
  saving them; requests already handed to the network may still complete.
- Deletes the offline queue file for the active endpoint and API key, as well as
  any legacy unpartitioned queue file written by older SDK versions (which may
  also contain events from other keys or endpoints).
- Must be called on the game thread; calls from other threads return `false`
  and do nothing.

The shutdown at `Deinitialize` is unchanged.

### Return Value and DeleteOfflineQueue

`ShutdownAndDiscardTelemetry()` returns `true` only when the on-disk offline
queue file is confirmed deleted. It returns `false` if the call is refused (called
off the game thread, SDK not initialized, or a discard is already running) or if
queue file deletion could not be confirmed. When refused, an initialized session
keeps running.

To tell the cases apart, check `IsInitialized()` on the subsystem
(`BlueprintPure`) after the call: if the subsystem is still initialized, the
call was refused; otherwise the SDK is not running and the stored queue may
remain. In that case, call `DeleteOfflineQueue(ApiKey, EndpointUrl)`: while it
returns `false`, keep the consent-withdrawn state and retry later or at next
startup.

```cpp
const bool bDeleted = Framedash->DeleteOfflineQueue(ApiKey, EndpointUrl);
```

- Game thread only, callable only while the SDK is not initialized (returns
  `false` if initialized or if a discard is in progress).
- Both arguments are required. Passing an empty `EndpointUrl` uses the built-in
  default endpoint (`https://ingest.framedash.dev/v1/events`). This is not
  necessarily what `InitializeTelemetry` used, as an empty parameter uses
  project settings. If custom or project-settings values were used, passing an
  empty `EndpointUrl` targets the default endpoint's file and can return true
  while the real queue remains. Pass the resolved endpoint URL and API key that
  the session actually used. Passing an empty `ApiKey` returns `false`.

### Startup While Consent Is Withdrawn

The SDK does not persist consent state across game restarts; your game must store
the player's consent choice. While consent is withdrawn:

- Keep **Auto Initialize** disabled in **Project Settings > Plugins > Framedash**
  (`bAutoInitialize=False`).
- Do not call `InitializeTelemetry()`, as initialization reads and replays the
  stored offline queue.
- Call `DeleteOfflineQueue(ApiKey, EndpointUrl)` at startup if an offline queue
  from an earlier consented session may remain on disk.
- When the player grants consent again later, calling `InitializeTelemetry()`
  starts a new session. If consent is granted again before deletion is confirmed,
  the game must resolve the remaining queue (`DeleteOfflineQueue` returns `true`)
  before initializing; otherwise initialization may replay events collected
  before the withdrawal.

### Boundaries and Limitations

- **HTTP queue handoff:** Requests already passed to the engine HTTP module
  (`ProcessRequest`) may still complete transmission; the SDK attempts to cancel
  them on a best-effort basis. Requests or fallback tasks left by an earlier
  session that ended with the normal shutdown (the shutdown at `Deinitialize`)
  are not cancelled by this call.
- **Concurrent threads:** Discard does not stop concurrent tracking calls from
  other threads. Stop your game's worker-thread calls before calling
  `ShutdownAndDiscardTelemetry()`. Calls made after discard returns record nothing.
- **Shared queue files:** The offline queue is partitioned per endpoint and API
  key, not per player. Deleting the queue removes all unsent events for all
  players recorded in that file.
- **Empty endpoint partition:** If the session's resolved endpoint URL was empty
  (empty project setting and no URL passed to `InitializeTelemetry`), its
  offline queue is stored under the empty-URL partition. Because
  `DeleteOfflineQueue(Key, "")` checks the built-in default URL instead, such a
  queue cannot be targeted by `DeleteOfflineQueue`. Calling
  `ShutdownAndDiscardTelemetry()` on that live session still deletes it.
- **Cross-process locking:** Cross-process exclusion is supported on Windows only;
  another running game instance writing to the same file is not stopped. An empty
  `<queue>.lock` claim file remains on disk after deletion.
- **Directory enumeration:** Verification relies on the engine's directory
  listing, which cannot detect an enumeration that stops part-way.
- **Log handlers and re-entrancy:** Never call `ShutdownAndDiscardTelemetry()`
  or `DeleteOfflineQueue()` from an engine output device (`FOutputDevice`) or log
  handler that receives SDK logs. Do not end the game instance or call
  `Deinitialize` from a log callback during discard.

## In-Editor Quickstart

Want to see a point on a real heatmap before wiring telemetry into your game?
**Activate your project from a Play-in-Editor (PIE) session** -- no packaged build
and no real players. Your project activates on its first real, map-qualified
spatial event; the automatic perf heartbeat sends an empty `map_id` and does
**not** count, so the quickstart sends one explicit `Track(EventName, MapId)` with
a non-empty, registered `map_id`.

1. **Register a map** in the dashboard (**Maps > Generate demo** or upload one) and
   copy a `map_id` -- the heatmap 404s on an unknown map.
2. **Get an Ingest key** (`events:write` scope; API keys > new key, **Ingest**
   preset).
3. From any actor's (or the Level Blueprint's) **Event BeginPlay**: **Get Framedash
   Subsystem** -> if **not** **Is Initialized**, **Initialize Telemetry** (`Api Key`)
   -> **Set Event Sampling Rate** (`quickstart_ping`, `1.0`) so a lowered global
   `SamplingRate` cannot drop the ping -> **Track** (`Event Name` = `quickstart_ping`,
   `Map Id` = your map, `Position` = a vector inside the map; the demo maps contain
   the origin) -> **Flush**.
4. Press **Play** (PIE). Open that map's heatmap -- your point appears in seconds.

> Blueprint logic is **not** stripped from packaged builds, so keep this in a
> throwaway test level (or remove it after activating) -- otherwise a forgotten
> `BeginPlay` graph would send `quickstart_ping` from real players in a shipped
> build.

The same flow as a copyable C++ actor (with **editor-only gating** -- guaranteed
inert in packaged builds -- plus field validation and the sampling override) ships
under [`Samples/InEditorQuickstart/`](Samples/InEditorQuickstart/README.md). These
are **real** events (not the dashboard "Generate demo" synthetic data), so they
count toward activation.

## Local Development

Step-by-step guide for testing the UE5 SDK against a local Framedash backend.

### Prerequisites

- Framedash monorepo cloned (e.g. `/path/to/framedash`)
- Docker Compose services running (`docker compose -f infra/docker-compose.yml up -d`)
  - PostgreSQL on `localhost:5432`, ClickHouse on `localhost:8123`
  - redis-http on `localhost:8079` (Upstash-compatible REST proxy)
- Node.js, pnpm installed

### 1. Create `.dev.vars` for Workers

The ingest and consumer Workers need secrets to access the database, ClickHouse, and Redis.

Start from the checked-in example files:

```bash
cp apps/ingest/.dev.vars.example apps/ingest/.dev.vars
cp apps/consumer/.dev.vars.example apps/consumer/.dev.vars
```

**`apps/ingest/.dev.vars`:**

```ini
DATABASE_URL=postgresql://framedash:framedash_dev@localhost:5432/framedash
CLICKHOUSE_URL=http://localhost:8123?user=default&password=framedash_dev
NEON_PROXY_PORT=4444
UPSTASH_REDIS_REST_URL=http://localhost:8079
UPSTASH_REDIS_REST_TOKEN=local_dev_token
```

**`apps/consumer/.dev.vars`:**

```ini
CLICKHOUSE_URL=http://localhost:8123?user=default&password=framedash_dev
UPSTASH_REDIS_REST_URL=http://localhost:8079
UPSTASH_REDIS_REST_TOKEN=local_dev_token
```

> `NEON_PROXY_PORT=4444` is required so the local ingest Worker can reach PostgreSQL through `infra/neon-proxy`. The Upstash Redis values point to the local `redis-http` Docker Compose service (Upstash-compatible REST proxy).

### 2. Start the Backend

```bash
# For SDK → ingest testing, run ingest standalone (avoids stale workerd issues with Turbo):
cd /path/to/framedash/apps/ingest
pnpm dev

# Or start all services via Turbo (web + ingest + consumer):
cd /path/to/framedash
pnpm dev
```

> **Warning**: `turbo dev` spawns wrangler/workerd processes that can linger after termination. For SDK testing, prefer running `apps/ingest` directly. If you used `turbo dev`, kill stale processes first: `taskkill /IM workerd.exe /F` (Windows) or `pkill workerd` (Unix). See `CLAUDE.md` for details.

When using `turbo dev`, all services start:

| Service | Port | Description |
|---------|------|-------------|
| Web dashboard | 3000 | `next dev` |
| Ingest Worker | 8787 | `wrangler dev` — receives SDK events |
| Consumer Worker | 8788 | `wrangler dev` — processes queue, writes to ClickHouse (production/queue path only; not required for local SDK testing with `wrangler.dev.toml`) |

### 3. Configure the UE5 Project

In your project's `Config/DefaultGame.ini`:

```ini
[/Script/Framedash.FramedashSettings]
ApiKey=your-api-key
bAutoInitialize=True
EndpointUrl="http://localhost:8787/v1/events"
```

> Quote the `EndpointUrl` value. An unquoted URL is truncated at `//` when UE reads the `.ini` (the value collapses to a bare `http:` / `https:`), which fails the endpoint check and silently drops every batch. UE strips the surrounding quotes on read, so the SDK sees the full URL.

> The API key must exist in your local PostgreSQL `api_keys` table. Create one via the web dashboard at `http://localhost:3000`.

### 4. Play in Editor

Hit **Play** (PIE) in the Unreal Editor. The SDK will:

1. Auto-initialize on `GameInstance` startup
2. Collect FPS, frame time, and memory metrics every tick
3. Buffer events and request a flush at 30 seconds, 100 events, or 102,400 estimated bytes (500 bytes/event), whichever comes first
4. POST compressed Protobuf payloads to `http://localhost:8787/v1/events`

### 5. Verify Data

Check the wrangler dev terminal for request logs. Query ClickHouse to confirm events were written:

```bash
curl "http://localhost:8123/?database=framedash&query=SELECT+count()+FROM+events+FORMAT+Pretty"
```

Or with specific filters:

```bash
curl "http://localhost:8123/?database=framedash&query=SELECT+event_name,session_id,fps,frame_time_ms+FROM+events+ORDER+BY+timestamp+DESC+LIMIT+10+FORMAT+Pretty"
```

### Troubleshooting

| Symptom | Cause | Fix |
|---------|-------|-----|
| `#include` compile error | Missing `Build.cs` dependency | Add `PrivateDependencyModuleNames.Add("Framedash")` |
| `SDK not initialized` log | Missing `bAutoInitialize=True` or empty `ApiKey` | Check `DefaultGame.ini` settings |
| 500 from ingest | Missing `.dev.vars` or services not running | Ensure PostgreSQL, ClickHouse, Redis are reachable |
| No data in ClickHouse | ClickHouse credentials wrong, or stale workerd hitting old code | Verify `CLICKHOUSE_URL` in `.dev.vars`; kill stale workerd processes (see Warning above) |
| Wrong port | Turbo started workers in different order | Ports are fixed: ingest=8787, consumer=8788 |

### Switching Back to Production

Delete the `EndpointUrl` line from `DefaultGame.ini` entirely. The SDK's compiled default is already `https://ingest.framedash.dev/v1/events`, so omitting the line is the cleanest way to point at production. Do not leave an empty `EndpointUrl=` (or blank the field in Project Settings): auto-init passes the configured value through as-is, so an empty value overrides the default with an empty endpoint that fails the check and drops every batch.

To override the endpoint (for example a self-hosted ingest), keep the value quoted so UE does not truncate it at `//`:

```ini
EndpointUrl="https://ingest.example.com/v1/events"
```
