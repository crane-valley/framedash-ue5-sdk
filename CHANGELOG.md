# Changelog

All notable changes to the Framedash UE5 SDK are documented here. This project
follows [Keep a Changelog](https://keepachangelog.com/) and
[Semantic Versioning](https://semver.org/).

## [Unreleased]

## [0.1.19] - 2026-12-23

### Fixed

- Packaging a C++ project that has the SDK source in its `Plugins` folder no longer fails with `Project contains multiple Game targets`. The engine's build tools found the `.Target.cs` files of the SDK's own test projects under `Tests/`. That folder now has a `.ubtignore` file, so the build tools skip it. The release zips do not contain `Tests/` and were not affected.

## [0.1.18] - 2026-12-19

### Added

- Measure frame intervals in packaged Win64 Development and Test games from Blueprint or C++. The SDK aggregates subsystem tick intervals into a histogram and counts hitches after a configurable warmup.
- Prepare baseline, repeat and candidate runs with the included PowerShell 7 launcher. Compare runs using a compatible Framedash server and CLI. Use the same build configuration and rendering interface for all three runs.

## [0.1.17] - 2026-12-13

### Added

- UE 5.9 support for the Win64 editor and the Win64 and Android release builds.

## [0.1.16] - 2026-12-07

### Added

- `UFramedashSubsystem::ShutdownAndDiscardTelemetry()` (BlueprintCallable) to
  shut down telemetry, discard buffered events and batches still owned by the
  SDK without sending or saving them (requests already handed to the network may
  still complete), and delete the offline queue file for the active endpoint
  and API key.
- `UFramedashSubsystem::DeleteOfflineQueue(const FString& ApiKey, const FString& EndpointUrl)`
  (BlueprintCallable) to delete the stored offline queue file while the SDK is
  uninitialized.
- See [Handling Consent Withdrawal](README.md#handling-consent-withdrawal) in
  the README for details. The plain shutdown during `Deinitialize` is unchanged.

### Fixed

- With `bTrackDiskIo` enabled, the platform file below the disk-IO wrapper no
  longer ticks twice per frame (in packaged builds the engine's
  `PakPrecacherPerFrameKB` CSV stat read 0), and installing the wrapper no
  longer runs that platform file's set-active initialization a second time
  (with `-FileHostIP`, a second file-server sync).
- The editor heatmap overlay is no longer cleared by Build Geometry or BSP
  edits, which rebuild the current level; it is still cleared when a new map is
  opened.
- Reopening the Framedash Heatmap panel now selects the map whose heatmap is
  still shown in the viewport instead of the first map in the list, and clears
  the overlay if that map is no longer returned for the project.
- Buffered telemetry is no longer lost when iOS or Android suspends or kills a
  backgrounded app. With the offline queue enabled, entering the background
  now writes buffered events not yet in the offline queue, plus any batch still
  in flight, to the queue and waits for the write before returning. On iOS only
  will-deactivate is used because will-enter-background can be broadcast only
  after resume when `bSupportsBackgroundAudio` is enabled; on Android both
  will-deactivate and will-enter-background stay bound. When the queue file held
  only the in-memory persisted prefix, newly written events stay in the event
  buffer as an extension of that prefix so the first flush after resume
  delivers them and removes them from the file in-process, without reloading
  from disk; if the file also holds events not in memory (such as a failed-send
  tail or an in-flight batch), persisted events leave memory and are delivered
  on the next launch. Once a batch that was in flight is written to the queue,
  its send stops: a retry waiting to run, the rest of a split batch and the
  direct-socket fallback no longer post it after the app resumes, and a request
  still under way is cancelled, so the batch is delivered on the next launch
  only. It arrives twice only if the server had already accepted the request
  before the app went to the background. If the write fails, the events stay in
  memory and an in-flight batch keeps sending. With the offline queue disabled
  the SDK starts a best-effort flush instead.
- Shutting down while a batch was being sent no longer lets the request, or a
  direct-socket fallback that has not yet written its request, deliver a batch
  that shutdown has just written to the offline queue and that the next launch
  then sends again. A batch in flight at shutdown is now written to the queue
  whole or not at all, as on entering the background; when the queue accepted
  it, its send is cancelled, and when the queue refused it, the request is left
  to finish.
- A send that had failed and was waiting for its retry timer no longer runs
  after `ShutdownTelemetry`. Previously, `ShutdownTelemetry` wrote every batch
  still in flight to the offline queue, but a waiting retry stayed scheduled,
  posted the batch when its timer fired, and caused the next launch to send the
  same batch again from the offline queue as a duplicate. Initializing the SDK
  again after shutdown sends normally.
- An asynchronous `Flush()` (including the automatic periodic flush) now sends
  at most 1,000 events at a time; the remaining events stay in the buffer for
  the next flush. Previously, an asynchronous flush could send the entire event
  buffer (up to 1,100 events) as one batch. An in-flight batch is written to
  the offline queue whole or not at all when the app enters the background or
  shuts down, and the offline queue holds at most 1,000 events, so a larger
  batch could not be saved.
- Acknowledging delivered offline-queue events could delete events that had
  never been sent, because acknowledgements remove the oldest events from the
  file. The queue file's head now changes only through acknowledgements: the cap
  never trims the head, and when an append would exceed the 1,000-event cap,
  events the full queue refuses return to the event buffer and are sent by later
  flushes, lost only if the process ends before delivery. A batch that was
  already sent is written whole or not at all. After any condition
  that could misalign an acknowledgement (a failed queue write, a queue file
  that could not be read, or a batch of restored events that was not fully
  delivered), acknowledgements stop for the rest of the session; the affected
  events stay in the file and may be delivered again on the next launch. A
  queue file that cannot be read at startup is kept untouched for the next
  launch and not written during that session.
- When writing events to the offline queue fails after a send exhausts its
  retries, the events now return to the in-memory buffer instead of only being
  logged, and `FlushBlocking` reports `false` while such events, or an append
  still being written, are outstanding.
- Acknowledging delivered offline-queue events no longer reads and rewrites the
  queue file on the game thread. All queue-file writes (acknowledgements,
  failed-send appends, background and shutdown persistence) now run one at a
  time, in the order they were issued, on a background worker; shutdown and
  backgrounding wait for them to finish.
- When one half of a split batch exhausted its retries and the app shut down
  while the other half was still retrying, the failed half was written to the
  offline queue twice and delivered twice on the next run. Each event is now
  persisted at most once.
- A crash while the offline queue file was being rewritten could lose the whole
  queue: the rewrite deletes the existing file before renaming the new one into
  place, and the new temporary file was never picked up. The rewrite is now
  crash-safe through recovery. A temporary file is kept when its rename fails
  after the delete, and the rewrite no longer waits on the engine's retry
  sleeps. If the queue file is missing at startup but temporary files
  from an interrupted write (`offline-queue-<hash>.json.<pid>-<n>.tmp`) are
  present, the newest one that parses is adopted as the queue and the other
  temporary files are deleted; leftover temporary files beside an existing
  queue file are deleted. A temporary file that cannot be read is kept and the
  session stops writing the queue, as with an unreadable queue file. Emptying
  the queue also deletes leftover temporary files, so an old one is not adopted
  later to resend acknowledged events.
- After a non-empty restore from the offline queue at initialization, the SDK
  now flushes. Previously, restored events waited for the 30-second interval
  flush when fewer than the count trigger were restored.
- On Android and iOS, events kept in memory when the app enters the background
  are now sent as soon as the app returns to the foreground. Previously, they
  waited for the next interval flush (up to 30 s after resume).
- On Android, the warning "Could not persist N event(s) on entering background;
  they stay in memory." is now logged once per backgrounding (logged again only
  if the count changes). Previously it was logged twice per backgrounding
  because Android runs the background handler for both will-deactivate and
  will-enter-background.

### Changed

- `perf_heartbeat` no longer measures the frame that crosses the 10-second
  heartbeat boundary. That frame now only arms the sample, and the next frame
  that does not itself cross the boundary is measured. Previously a frame's
  chance of being sampled grew with its duration, which skewed heartbeat
  `frame_time_ms` percentiles toward long frames, and any gap of 10 seconds or
  more (resume from background, a debugger break, a long load) was reported as a
  10000 ms frame. Heartbeats still fire about every 10 seconds; the wire format
  is unchanged.
- The offline queue file is now partitioned by endpoint URL and API key:
  `Saved/Framedash/offline-queue-<hash>.json`, where `<hash>` is the same FNV-1a
  hash the Unity SDK uses. Events queued against a staging endpoint or before a
  key rotation are no longer sent to the newly configured project, and
  GameInstances configured for different projects no longer share one file.
  Within one process only one instance writes a given queue file: a second
  GameInstance with the same endpoint and key (for example a PIE client) runs
  without offline persistence and logs a warning. Separate processes are kept
  apart only on Windows; two processes of the same game running at the same
  time and sharing one Saved directory (for example packaged Mac or Linux
  builds) are not protected.
  Migration: an existing `offline-queue.json` from an earlier version cannot be
  attributed to a configuration. If the first endpoint and key initialized
  after the upgrade has no queue file yet, the legacy file is renamed to that
  configuration's queue file. If that configuration already has a queue file,
  the legacy file is not merged: it is left in place untouched and a warning is
  logged.

### Security

- The editor heatmap no longer sends an `analytics:read` key taken from the
  `FRAMEDASH_ANALYTICS_API_KEY` environment variable to whatever API base URL
  the project settings name. Those settings live in a per-project file that
  anyone who can change the project can change, and the heatmap restores its
  data without a click, so opening a project could send the environment key to
  a host named by that file. The environment key is now sent only to the
  default origin (`https://app.framedash.dev`) or to a base URL that itself
  comes from the new `FRAMEDASH_API_BASE_URL` environment variable, which
  overrides the API base URL setting when set. A key typed into the heatmap
  settings is sent to the configured base URL as before. Origins are compared
  on scheme, host and port.
- The editor sends the environment key only in requests addressed to the
  default origin or to the `FRAMEDASH_API_BASE_URL` origin. The Unity and Godot
  editors refuse redirects. On Unreal the engine HTTP stack follows redirects
  and cannot be told not to, so a redirect issued by that origin can send the
  key to another origin before the editor can react. The editor detects this
  after the request completes (on UE 5.4 and later, where the engine reports
  the final URL), discards the response without parsing or showing it, shows a
  status message and logs an error naming the origin the key may have reached,
  so it can be rotated. This is the same behaviour as event delivery. A
  redirect within the same origin is followed as before. On UE 5.3 the engine
  does not report the final URL, so the check is not available there, as for
  event delivery.
- The Read API Key field in Editor Preferences is now masked.
- The editor heatmap draws at most 10,000 cells, the same cap as the Unity and
  Godot editors. It drops a cell whose coordinates or weight are not finite,
  whose coordinates lie outside +/-1e9 world units, or whose box is pushed
  outside that range by the map bounds. Previously a response with huge
  coordinates produced non-finite vertices and viewport framing bounds. The
  status line says how many cells were dropped.
- The offline queue file is checked before it is restored. A file larger than
  the largest queue the SDK can write (1,000 events at the per-field caps) is
  discarded like a corrupt file instead of being read into memory at startup,
  at most 1,000 events are restored, and restored events get the same field
  clamps as newly tracked events (string lengths, attribute and metric counts,
  position, timings, memory). Queue files written by earlier versions are still
  read.
- The direct-socket fallback no longer uses the SSL module's certificate
  manager from a background task. The trust roots are copied into a TLS context
  on the game thread the first time the fallback is needed, so a fallback task
  that is still waiting on DNS or a connect while the engine exits cannot touch
  the certificate manager after the SSL module has shut down.
- Release packaging rejects untracked build inputs, strips unlisted files and debug symbols,
  and checks the final ZIP. Fab handoff verifies that artifacts came from the UE5 release
  workflow at the tagged commit.

## [0.1.15] - 2026-11-14

Stable maintenance release based on the exact monorepo source tag
`sdk-ue5-v0.1.15`, backported from `sdk-ue5-v0.1.14`. The runtime changes
released in 0.1.16 are excluded and retain their separate device-validation gate.

### Fixed

- Public subsystem headers compile in strict consumer modules without defining
  the plugin's private automation-test macro.
- Editor heatmap guidance points to Editor Preferences, where its settings live.

## [0.1.14] - 2026-11-05

### Added

- `FlushBlocking(TimeoutMs)`: a Blueprint-callable synchronous flush that blocks
  the game thread, up to `TimeoutMs` (clamped to 30000 ms), until every event
  buffered at call time -- including offline-queue-restored events and any batch
  already in flight -- is confirmed delivered. Intended for safe pause points
  (level end, checkpoint, pre-quit) where a short block is acceptable to guarantee
  delivery instead of relying on the periodic 30s flush. The blocking wait is
  transport-isolated: background serialization dispatches, primary HTTP results,
  and direct-socket fallback results enter thread-safe transport queues drained on
  the game thread. This includes async-cadence work still serializing when the wait
  begins, without ticking UE's process-global HTTP manager or draining the shared
  game-thread task graph. Blocking serialize/gzip work is pre-split to an estimated
  1 MiB per chunk and checks the shared deadline between CPU units. Returns `true` only when
  everything was delivered (or there was nothing to send); returns `false` on
  timeout, a send failure that left events queued for retry, a non-positive
  `TimeoutMs`, when the SDK is uninitialized or sending is disabled
  (endpoint-security fail-closed), or when called off the game thread. On any
  `false` outcome the undelivered events remain buffered, persisted, or tracked in
  flight. Queue-off timeouts do not create a speculative retry copy: the eventual
  success, transient failure, or permanent rejection remains authoritative. The SDK
  keeps operating normally and stays fail-safe (never throws or crashes).

### Fixed

- `FlushBlocking` now stops dispatching later waves after an earlier wave fails,
  preserving the offline queue's positional acknowledgement invariant, and uses a
  conservative UTF-8 byte estimate -- covering per-event string fields as well as
  attribute/metric entries -- when bounding non-ASCII serialize/gzip chunks.
  Exact nanopb sizing now also accommodates legal attribute-heavy UTF-8 split children
  instead of treating them as permanent serialization drops. A delivery confirmed
  only after the budget elapsed is still acknowledged (never resent) but now
  reports `false`, so `true` strictly means confirmed within the budget.

## [0.1.13] - 2026-07-24

### Added

- The cloud heatmap is now a per-level-viewport **Show > Framedash Heatmap**
  flag that starts disabled and remains independent across viewport layouts.
- Standard F9 and high-resolution viewport screenshots now include the heatmap
  through the editor scene's main render pass.

### Changed

- The Window entry is now a single **Window > Framedash > Framedash Heatmap**
  command.
- Cloud fetch controls remain in the data panel while the editor module owns
  the visualization, so closing the panel no longer removes an active heatmap.
- Play In Editor suspends the visualization and restores the prior viewport
  choices when play ends.
- The map selector and refresh action now remain usable in narrow docks.
- Cloud voxels are batched by color and drawn cool-to-hot so high-load cells
  stay visually prominent without per-cell collision traces.

## [0.1.12] - 2026-07-24

### Changed

- The plugin descriptor now links directly to the public Framedash Fab listing.

## [0.1.11] - 2026-07-22

### Added

- The editor heatmap can read its `analytics:read` key from
  `FRAMEDASH_ANALYTICS_API_KEY` when the Project Settings key is empty. The
  environment value is used only by the current Unreal Editor process and is
  never persisted; an explicitly configured key still wins.

## [0.1.10] - 2026-07-20

### Fixed

- Repeated offline restarts no longer duplicate restored queue events. Shutdown
  now appends only events created during the current run while restored events
  remain durable until the server acknowledges them.
- A full in-memory buffer now preserves the restored durable prefix instead of
  overwriting its oldest entry. This keeps positional disk acknowledgements and
  shutdown persistence aligned under a pre-flush event burst.

## [0.1.9] - 2026-07-17

### Fixed

- UE 5.8 Android clang range-loop-construct errors in the offline-queue
  persistence JSON load path. UE 5.8 changed `FJsonObject::Values` keys to
  `UE::TSharedString`, so a const-ref `TPair<FString, ...>` range variable bound
  to a temporary; clang `-Werror` on Android rejected it (and a by-value `TPair`
  trips the opposite needless-copy diagnostic on UE 5.7 and older). The loops
  now use `const auto&` with an explicit `FString(Pair.Key)` conversion, the
  engine's own idiom, which compiles cleanly on UE 5.3-5.8. Reported by Epic
  Fab technical review against Engine 5.8.0.

## [0.1.8] - 2026-07-15

### Fixed

- Fab technical-review resubmission after the 0.1.7 package was rejected:
  - Every shipped C, C++, header, and Build.cs file now starts with the publisher
    name and 2026 publication year.
  - Vendored nanopb moved from the runtime module's private directory to the
    required plugin-level `Source/ThirdParty/nanopb/` directory; build and test
    include paths follow the new location.
  - `Config/FilterPlugin.ini` now includes itself, and the packaging script
    requires it in BuildPlugin output so a submission cannot silently omit the
    manifest.
  - Fab-flavor zips omit Framedash's first-party MIT `LICENSE` while retaining
    nanopb's zlib license and third-party notice. GitHub/source distribution
    remains MIT-licensed.
- The final Fab zip now passes `scripts/test-ue5-fab-package.ps1` before the
  release script accepts it. The gate checks licensing, copyright headers,
  third-party placement, filter coverage, descriptor metadata, forbidden build
  folders, and Fab's 170-character path limit against the actual archive.

## [0.1.7] - 2026-07-15

### Changed

- Fab technical-review resubmission. Epic Fab rejected the 0.1.6 package for
  three descriptor/licensing issues, now fixed. The release format is now one
  zip per engine version (5.3-5.8), built by `scripts/package-ue5-plugin.ps1`
  and, on a `sdk-ue5-v*` tag, by the new `ue5-release.yml` CI workflow:
  - Per-package descriptor pinning. `-TargetEngineVersion` (5.3-5.8) stamps
    `"EngineVersion": "<ver>.0"` and each module's `PlatformAllowList` (Framedash
    runtime: Win64 + Android; FramedashEditor: Win64) into the PACKAGED
    descriptor only -- the tracked source `Framedash.uplugin` stays unpinned and
    unrestricted so the public source mirror still builds on every platform
    `Framedash.Build.cs` supports (Win64/Mac/iOS/Android/Unix).
  - Two distribution flavors via `-Channel`: `github` ships compiled Win64
    Binaries (no rebuild prompt for Launcher users); `fab` is source-only
    (Binaries stripped, per Epic's Fab upload checklist).
  - Copyright headers added to every shipped code file: a Crane Valley banner on
    the generated nanopb `telemetry.pb.c/.h` (emitted by the generator so
    regenerated output stays byte-fresh), and a Crane Valley + upstream nanopb
    (Petteri Aimonen, zlib) attribution block on the vendored nanopb runtime
    (`pb*.c/.h`). Replaced a stray Epic Games template header in `Framedash.h`.

## [0.1.6] - 2026-07-12

### Added

- Map/level load-time capture: `BeginMapLoad(MapName)` / `EndMapLoad()`
  Blueprint-callable functions time a load on `FPlatformTime::Seconds`
  (monotonic real wall time, unaffected by pause / time dilation), and
  `ReportMapLoad(MapName, LoadTimeMs)` lets a custom loader report a load time
  directly. Both paths emit a `map_load` auto event carrying
  `metrics["load_time_ms"]` and `attributes["map_name"]`; `map_id` is
  deliberately left empty so the event stays out of the spatial heatmap grid
  and the activation gate. `ReportMapLoad` drops (does not clamp) a NaN,
  Infinity, or negative `LoadTimeMs`. Calling `BeginMapLoad` again before
  `EndMapLoad` replaces the pending measurement. Game-thread only; fail-safe
  (never throws, no-op if the SDK is not initialized).
- `io.*` disk metrics: a new opt-in `bTrackDiskIo` project setting (Project
  Settings > Framedash, default OFF) chains an `IPlatformFile` wrapper at init
  that counts synchronous disk-read bytes/time/ops and attaches them as
  `io.read_bytes` / `io.read_time_ms` / `io.read_ops` (deltas since the
  previous heartbeat) on `perf_heartbeat`. Wrapping the platform file layer is
  invasive, so it stays opt-in; the IoDispatcher/IoStore path (zen loader,
  Nanite streaming) bypasses `IPlatformFile`, so raw counters undercount
  Nanite-heavy IO. `ReportIoSample(Bytes, ReadTimeMs, Ops)` is
  Blueprint-callable and works regardless of the `bTrackDiskIo` setting.

## [0.1.5] - 2026-07-05

### Added

- Prefer-IPv4-with-IPv6-fallback ingest connect via a direct-socket TLS
  fallback (parity with the Unity SDK fix). On a transport-level failure
  (status 0) of the primary `IHttpRequest` attempt -- which cannot pin an
  address family (engine libcurl, no portable `CURLOPT_IPRESOLVE`) -- the
  transport resolves the endpoint to concrete IPv4/IPv6 addresses on a
  background thread and retries within the same attempt over an `FSocket`
  connected to the resolved IPv4 literal (IPv6 fallback; the family toggles
  only on repeated transport-level failure), with TLS via the engine SSL
  module's OpenSSL: full standard chain/expiry/hostname validation against
  the original FQDN (`SSL_VERIFY_PEER` + `SSL_set1_host` + SNI, TLS 1.2
  floor, engine trust roots) and `Host: <fqdn>` so Cloudflare routing is
  unchanged. Broken-IPv6 hosts (blackholed AAAA route) now deliver in-flush
  over IPv4 instead of parking every batch in the offline queue until the
  persisted cap. Retry accounting: `MaxRetries` bounds primary attempts;
  each transport-level primary failure may add one fallback POST (worst case
  2x POSTs and ~20s wall per attempt on total blackout). Endpoints whose
  ingest domain has pinned public keys, loopback/IP-literal/non-HTTPS
  endpoints, and platforms without the engine SSL module keep the previous
  `IHttpRequest`-only behavior unchanged.

## [0.1.4] - 2026-07-05

### Changed

- Transport whole-request timeout bounded 30s -> 10s. On a broken-IPv6 network
  (a global AAAA advertised via Router Advertisement with no working route)
  the connect attempt may still block up to the request timeout; IHttpRequest
  (libcurl) exposes no portable way to tune address-family behavior, so the
  shorter timeout fails fast instead of stalling 30s. The offline queue (on by
  default) keeps the timed-out batch so it is retried on the next
  run/initialization, once a run resolves a reachable IPv4. This is fail-fast,
  not an address-family fallback: a permanently-broken-IPv6 client that never
  yields IPv4 still bounds at the persisted-queue cap. Mirrors the Unity SDK
  fix (#1217); the full prefer-IPv4 transport (direct-socket path, like Unity
  #1218) is deferred -- IHttpRequest exposes no portable CURLOPT_IPRESOLVE.

## [0.1.3] - 2026-07-05

### Fixed

- Setup docs no longer silently drop all telemetry. An unquoted `EndpointUrl` in
  `Config/DefaultGame.ini` is truncated at `//` when UE reads the `.ini` (the
  value collapses to a bare `http:` / `https:`), which fails the endpoint check
  and drops every batch. The README now quotes the value (UE strips the quotes
  on read) and recommends omitting the line to use the compiled default; the SDK
  logs a targeted hint when it detects a truncated `http:` / `https:` endpoint.
- The redistributable release zip is no longer pinned to a single engine build.
  `RunUAT BuildPlugin` stamped the packaged descriptor with an `EngineVersion`
  equal to the build engine, which raised a blocking "designed for build X" modal
  on other 5.x versions and broke headless/CI starts; the packaging script now
  strips it so the plugin stays unpinned (UE 5.3+ floor unchanged).
- `DocsURL` now points at the live guide (`/en/sdk/unreal/`) instead of the
  dead `/en/sdk/ue5` URL.

## [0.1.2] - 2026-06-30

### Added

- Automated profiling sessions for CI: `BeginAutomatedSession(BuildId, Branch,
  Commit, Scenario)` (and `BeginAutomatedSessionFromEnvironment()`, which reads the
  `FRAMEDASH_BUILD_ID` / `FRAMEDASH_GIT_BRANCH` / `FRAMEDASH_GIT_COMMIT` /
  `FRAMEDASH_TEST_SCENARIO` environment variables) tag every subsequent event with
  CI metadata so build-over-build performance can be compared in the dashboard and
  via `framedash perf-diff`. The build id is stamped as the first-class `build_id`;
  branch, commit, and scenario ride in the existing attributes map as `ci.branch` /
  `ci.commit` / `ci.scenario`, so nanopb is not regenerated. `EndAutomatedSession()`
  stops the tagging. The session tags merge into every event -- including the
  automatic `perf_heartbeat` that carries the performance metrics -- and a per-event
  attribute with the same key overrides the session value. All three are
  Blueprint-callable.
- In-editor quickstart: activate a project from a Play-in-Editor session (no
  packaged build, no real players) by sending one explicit map-qualified
  `Track(EventName, MapId)`. A README "In-Editor Quickstart" section documents
  the Blueprint flow, and a copyable C++ sample actor ships under
  `Samples/InEditorQuickstart/` (staged into the redistributable but outside
  `Source/`, so UBT never compiles it). The actor's configuration fields are
  `WITH_EDITORONLY_DATA` and its activation logic is `WITH_EDITOR`, so both are
  stripped from packaged builds while the inert `UCLASS` shell remains. The actor
  validates the Map Id (always) and the Api Key (only when it must initialize)
  before sending, so a misconfigured actor emits no telemetry and the "already
  initialized" path works without re-entering a key; it forces a per-event
  sampling override of 1.0 so a lowered global `SamplingRate` cannot drop the
  activation ping. The README notes that the Blueprint path, unlike the C++ actor,
  is not stripped from packaged builds.

## [0.1.1] - 2026-06-22

### Changed

- Restore Unreal Engine 5.3+ build support. Several engine-API usages that only
  exist on newer releases had crept in and silently raised the compile floor to
  5.6 (each is fatal because `BuildPlugin` compiles with `-WarningsAsErrors`):
  - `Build.cs` used `CppCompileWarningSettings` (UE 5.6+); it now selects the
    per-release warning-suppression API (UE 5.3-5.4 / 5.5 / 5.6+).
  - The transport used the `UE_VERSION_NEWER_THAN_OR_EQUAL` macro (added in UE
    5.6); it now uses the equivalent `!UE_VERSION_OLDER_THAN`, defined on all 5.x.
  - The transport relied on `Containers/Ticker.h` being transitively included
    (only true on 5.6); it is now included explicitly.
  - `RemoveAt`/`RemoveAtSwap` passed `EAllowShrinking::No` (UE 5.4+); a small
    compat shim passes the pre-5.4 `bool` form on UE 5.3.

  Build-verified via RunUAT BuildPlugin (`-WarningsAsErrors`) on UE 5.3, 5.4,
  5.5, and 5.6.

### Security

- Detect a credential-leaking cross-origin redirect on the telemetry transport.
  The Unreal HTTP backend (libcurl) follows 3xx redirects and re-sends the
  `X-API-Key` header to the redirect target, and Unreal exposes no portable
  per-request toggle to disable following (unlike the Unity SDK's
  `redirectLimit = 0`). The transport now inspects each request's effective URL
  (on both success and transport failure) and, when a redirect crossed origin
  (scheme, host, or port, or a libcurl-differential `@`/`\` host), drops the
  batch without persisting or retrying and logs a security error instead of
  trusting the redirect target's response. This is defense in depth: it does not
  undo the one-time header transmission the redirect already performed, and -- as
  only the final effective URL is visible -- it cannot detect a chain that leaves
  and returns to the configured origin. The HTTPS-only endpoint policy (TLS
  authenticates the endpoint) keeps the realistic risk low. Detection requires
  `IHttpBase::GetEffectiveURL` (UE 5.4+); on UE 5.3 the transport keeps its prior
  behavior.

### Fixed

- Clamp every per-event field to the ingest server limits client-side
  (event name, map id, build id, player id, position, attributes, metrics, and
  all performance metrics). Ingest validation rejects the whole batch if any
  single field is out of range, so one over-limit field previously dropped every
  event in that flush. The caps now match the Godot SDK.
- Flush and heartbeat cadence no longer stalls while the game is paused or
  stretches under time dilation: the subsystem now ticks when paused and drives
  the 30s flush / 10s heartbeat timers from real wall-clock time instead of the
  engine-scaled delta.
- `SetPlayerId` called off the game thread no longer crashes via a fatal assert;
  it warns and ignores the call (the never-crash rule).

## [0.1.0] - 2026-06-06

Initial public pre-release (beta).

- Unreal Engine 5 telemetry plugin via the Game Instance Subsystem
  (`UFramedashSubsystem::InitializeTelemetry` and `Track`).
- Automatic performance heartbeats (frame time, GPU time, game/render thread,
  memory).
- Batched Protobuf transport (nanopb) with retry and a disk-backed offline queue.
- Source plugin supporting Unreal Engine 5.3 and newer.
