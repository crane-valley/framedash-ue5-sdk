# Windows Development and Test build probe

Internal Phase 0, Phase 2 and Phase 4 harness for one GameInstance on a rendered, cooked UE 5.8.4 Win64 Game target. Keep this project under Tests, outside distributable plugin code.

## Prerequisites

- Python 3.11+ with grpcio-tools and protobuf for the local schema decoder, Visual Studio C++ tools, Windows SDK, D3D12-capable GPU, and an engine that builds Test from source. Verify the engine's own supported toolchain versions.
- Use a UE source tree with dependencies restored. The Win64 AutomationTool also needs the IOS resources. Do not use the Launcher Game binaries as Test binaries.
- Use a short, new directory outside the engine and repository. The probe uses the engine's Template_Default map. Cook with a matching editor, engine revision and assets. The example uses a matching 5.8.4 Launcher editor for cooking and a 5.8.4 source build for the Test executable and staging.
- Run from this directory in PowerShell. Each build step must succeed before continuing. Use a dedicated stage directory because UAT can clean it. Keep results outside the stage before re-staging.

## Build and stage

The initial Windows build used Epic's 5.8.4-release tag, commit `f45729c0b6f097038e72b52d366a62baeca3275b`. Its GitDependencies exclusions were Mac, Linux, LinuxArm64, Android, TVOS, VisionOS and WinArm64. Keep the IOS resources available for UAT. The editor and source copies of Template_Default must match. The example uses loose cooked files for local staging only.

```powershell
$root = 'D:/FDP0'
$source = 'D:/UE584/Engine'
$editor = 'D:/EpicGames/UE_5.8/Engine'
$project = "$root/FdProbe/FdProbe.uproject"
python -B -m unittest test_probe
python -B prepare.py "$root/FdProbe"
& "$editor/Build/BatchFiles/Build.bat" FdProbeEditor Win64 Development "-Project=$project" -NoHotReloadFromIDE
& "$editor/Binaries/Win64/UnrealEditor-Cmd.exe" $project -run=Cook -TargetPlatform=Windows -Map=/Engine/Maps/Templates/Template_Default -unversioned -NoZenStore -unattended -NoP4 -nosound -stdout -NoSplash
& "$source/Build/BatchFiles/Build.bat" FdProbe Win64 Test "-Project=$project" -NoHotReloadFromIDE -MaxParallelActions=14 -NoXGE -NoFASTBuild -NoSNDBS -NoUBARemote
& "$source/Build/BatchFiles/RunUAT.bat" BuildCookRun "-project=$project" -noP4 -unattended -nocompileeditor -skipbuild -skipcook -stage -package -platform=Win64 -clientconfig=Test -NoBootstrapExe -NoSign -NoDebugInfo "-stagingdirectory=$root/Stage2"
```

The helper copies only project source and configuration, the plugin descriptor, Config, Resources and Source. It adds a probe to the isolated SDK copy immediately after the existing monotonic time read. An ambiguous or missing instrumentation anchor fails preparation. Never package that copy for distribution. Instrumentation never modifies the SDK in the repository.

## Run

```powershell
$exe = "$root/Stage2/Windows/FdProbe/Binaries/Win64/FdProbe-Win64-Test.exe"
python -B run_probe.py $exe --run 1 --frames 1000 --controls
python -B run_probe.py $exe --run 2 --frames 1000 --edges
python -B run_probe.py $exe --run 3 --frames 3600
python -B run_probe.py $exe --run 4 --frames 3600
python -B run_probe.py $exe --run 5 --frames 3600 --off
python -B run_probe.py $exe --run 6 --frames 3600 --fps 0
python -B run_probe.py $exe --run 7 --frames 3600 --fps 0 --off
```

Keep evidence outside version control. Use a fresh positive run number and 1,000 through 20,000 intervals. The default frame rate limit is 60. Pass `--fps 0` for an uncapped sensitivity check. The local handler acknowledges requests on an ephemeral loopback port. The runner saves only the test payload bodies alongside the CSV, with no request headers. Use synthetic data only. The probe has no cloud credentials or cloud ingestion step. The disabled control leaves the plugin loaded but does not initialize the SDK. For a second uncapped pair, reverse the order (run 8 off, 9 on). Repeat that four-run block with fresh numbers for a quick noise check.

After 120 warm-up frames the harness records N+1 observations for N intervals. It samples the existing SDK Tick timestamp and an independent OnBeginFrame timestamp with the engine frame counter, checks render-thread progress, and writes the raw CSV and build metadata under the staged project's Saved directory. A verified JSON is written only after the runner checks the child exit, selected Test code path, viewport, frame sequence, timestamps, callback count and local delivery. The control run additionally expects 100 paused frames and 100 frames under 0.25 time dilation. The edges run explicitly dispatches an extra world's tickable objects and reloads the map, checking for a change of World. It does not run a second game instance. Keep both separate from the stationary runs. The unfocused count records the observed state without forcing Windows to switch focus. The normal heartbeat and flush timers remain enabled. The explicit blocking flush runs after the last observation. Local decoding uses packages/proto/framedash/v1/telemetry.proto and provides no evidence of server persistence.

The reported p50/p95/p99 are nearest-rank values from raw timestamps for this fixture. They are not the cloud histogram intervals or a GPU/presentation measurement. Keep the machine free of concurrent heavy processing. Do not infer a general performance budget, device support, or a statistically significant change from these smoke runs.

## Bounded runs

The public C++ and Blueprint entry points require an initialized subsystem, a valid effective build ID and a rendered Windows Development or Test game outside the editor. Call on the game thread. Supply a fresh lowercase UUID v4 and non-blank scenario, hardware, graphics, commit and branch labels of up to 128 UTF-16 code units each. Initialization and automated session identity must remain stable. The SDK derives the viewport resolution and combines build configuration and RHI in `pr.configuration` (for example `Test/D3D12`).

1. Call `BeginPerformanceRun(Options)` once. False means the window did not start. The first SDK Tick seeds the monotonic clock. The next 120 intervals are excluded by default.
2. Wait for `IsPerformanceRunWindowEnded()`. The window stops after the target (3,600 intervals by default) or on interruption. A pause, time dilation, focus change, World or viewport size change, or a nonconsecutive frame number during collection prevents success. End early with `EndPerformanceRun(false)` on cancellation.
3. Call `EndPerformanceRun()` once. True means the completed end marker was accepted locally. A false result can leave an incomplete pair or only a start. Always verify both markers downstream. At a safe point outside measurement, this fixture uses `FlushBlocking(5000)` and checks the received bytes separately.

The performance markers use `ue5-subsystem-tick-v1`. Existing Unity-only clients do not accept this method. No cloud endpoint is required for the probe.

```powershell
python -B run_probe.py $exe --run 101 --frames 3600 --fps 0 --capture normal
python -B run_probe.py $exe --run 102 --frames 1000 --fps 0 --capture hitch
python -B run_probe.py $exe --run 103 --frames 1000 --fps 0 --capture labels
```

Additional capture cases use a fresh number each time. `early` closes before the target, `abort` cancels a full window, `identity` changes the build override, `controls` pauses and changes dilation, and `edges` reloads the map. `overflow` saturates the queue at end. `recovered` drains it before ending to exercise loss detection even after space becomes available. The runner expects an incomplete result for all of these cases. It checks the full histogram, strict hitch counts and Float32 duration against independently recomputed aggregates from the observed Tick timestamps. The independent frame timing series comes from OnBeginFrame.

## Preliminary overhead comparison

```powershell
$saved = (Get-Item $exe).Directory.Parent.Parent.FullName + '/Saved'
python -B measure.py $saved --first 10 --execute $exe
python -B measure.py $saved --first 10
```

The first command runs 37 launches. Omitting `--execute` only regenerates the comparison from existing evidence. A leaves the plugin loaded and uninitialized. B initializes the existing SDK. C adds the bounded measurement. Four B repeats precede ten uncapped 3,600-interval triads in varied order. Each difference uses the same triad. The output reports the median and one-sided percentile bootstrap upper limit from 10,000 resamples of the ten paired differences, using seed 20261219. Frame quantiles use nearest ranks in ms. Hitch rates are counts per 1,000 intervals. A final 60 FPS triad of 3,900 intervals crosses two regular flush periods and is kept separate. This is a preliminary sensitivity check on one scene.

For a separate direct timing build, add `--timing` to prepare.py with a fresh project and stage. Two QPC reads bracket the capture branch in the isolated plugin. The game's `.scope.csv` excludes warm-up and contains QPC ticks and their conversion factor. Compare mean elapsed time per run for alternating B and C launches, including the same timing overhead in both. Keep this binary out of the primary frame comparison.

When the initial result is inconclusive, add `--extend` to both commands using the same first number and binary. With `--execute`, this launches only the 40 additional uncapped runs in alternating BC and CB order. The extended analysis uses 30 paired C minus B differences. Comparisons with A retain the original ten triads. Keep both results. The repeated look is exploratory.

## Development on an installed engine

Use the release rehearsal below with one installed engine for both $source and $editor. Use Development for the game Build.bat call and -clientconfig=Development for staging. Append Development after verify or controls on the smoke command. Test is the default for older commands. The smoke check reads the actual compiled target flag, validates the stored configuration/RHI and submits an opposite-configuration control. Keep the Phase 0/2 instrumentation and timing studies on their original Test configuration.

See the [customer workflow](../../README.md#win64-frame-comparison-on-installed-unreal-engine) for the normal Blueprint and C++ setup. The probe is a developer-only fixture.

## Release rehearsal with the packaged SDK

Use an isolated, disposable local stack and the exact three artifacts under review. Keep the configuration file private and outside the evidence directory. Use a fresh short project path and a clean npm directory. Never point the probe at production. No accounts or cloud credentials are needed. Prerequisites include Docker Desktop, Node 22.24, the prepared workspace dependencies, built proto-ts package, and the engine requirements above.

From the repository root in PowerShell, set `$artifacts` to the directory with the two packed npm tarballs and one GitHub-flavor SDK ZIP. Set `$sha` to the expected SDK SHA-256 from the release manifest. Verify both npm hashes before installing. Stop on any failed command.

```powershell
$root = 'D:/FDP4'
$source = 'D:/UE584/Engine'
$editor = 'D:/EpicGames/UE_5.8/Engine'
$project = "$root/FdProbe/FdProbe.uproject"
$probe = 'sdks/ue5/Tests/PerformanceProject'
$settings = "$root/stack.local"
$zip = (Get-ChildItem "$artifacts/*.zip").FullName
$archives = (Get-ChildItem "$artifacts/*.tgz").FullName
New-Item -ItemType Directory "$root/client"
Push-Location "$root/client"
'{"private":true}' | Set-Content -LiteralPath ./package.json -Encoding utf8
npm install --prefix . --ignore-scripts --no-audit --no-fund @archives
npm ls --all
Pop-Location
node infra/self-hosted/configure.mjs --local --admin-email phase4@example.test --data-dir "$root/data" --output $settings
$env:FRAMEDASH_VERSION = 'ue5-rehearsal'
$dc = @('infra/self-hosted/compose.mjs','--configfile',$settings,'--','-p','fdue5p4','-f','infra/self-hosted/compose.yml','-f','infra/self-hosted/compose.local.yml')
node @dc up -d --build proxy consumer
pnpm ue5:release-smoke $root $settings "$root/check" check
Push-Location $probe
python -B -m unittest test_probe test_release test_plan
Pop-Location
python -B "$probe/prepare_release.py" "$root/FdProbe" $zip $sha
& "$editor/Build/BatchFiles/Build.bat" FdProbeEditor Win64 Development "-Project=$project" -NoHotReloadFromIDE
& "$editor/Binaries/Win64/UnrealEditor-Cmd.exe" $project -run=Cook -TargetPlatform=Windows -Map=/Engine/Maps/Templates/Template_Default -unversioned -NoZenStore -unattended -NoP4 -nosound -stdout -NoSplash
foreach ($variant in @('A','B')) {
    if ($variant -eq 'B') {
        python -B "$probe/prepare_release.py" "$root/FdProbe" $zip $sha --candidate
        if ($LASTEXITCODE) { throw 'Check the installed plugin and game source' }
    }
    & "$source/Build/BatchFiles/Build.bat" FdProbe Win64 Test "-Project=$project" -NoHotReloadFromIDE -NoXGE -NoFASTBuild -NoSNDBS -NoUBARemote
    if ($LASTEXITCODE) { throw 'Game build failed' }
    & "$source/Build/BatchFiles/RunUAT.bat" BuildCookRun "-project=$project" -noP4 -unattended -nocompileeditor -skipbuild -skipcook -stage -package -platform=Win64 -clientconfig=Test -NoBootstrapExe -NoSign -NoDebugInfo "-stagingdirectory=$root/StageP4-$variant"
    if ($LASTEXITCODE) { throw 'Game staging failed' }
}
pnpm ue5:release-smoke $root $settings "$root/evidence" verify
node @dc stop
```

The script uses a fresh tenant and project on each invocation, fixed loopback ports and temporary write/read keys. It removes its key rows on normal exit. The project, local configuration, volumes and test data remain local. Stop this dedicated stack after a failed run as well. Use a new evidence directory for each attempt. Never distribute the stack config, raw logs, client installation or staged game.

This path skips the Phase 2 hooks. The fixture's build ID and commit label use a SHA-256 of the game module template after applying the variant and before substituting the revision. This identifies a source fixture, not a Git commit. The report separately hashes each staged executable. B sleeps for 50 ms at 77 positions in the measured route. A and its repeat use the same staged executable. Both variants share cooked assets and the exact plugin sources. FdProbeEditor relinks the two Win64 editor DLLs during the cook preparation. The candidate check allows only those two packaged files to change.

Inspect `comparison.json`, the paired persisted markers and the independent OnBeginFrame observations. Each accepted game run must have two markers, 3,900 samples and no drops. The test checks that the installed CLI and Web API return the same data, that P99 detects the injected delay and that the two measurement sites agree on total elapsed time within 5 ms. The sites can observe different individual intervals. The different-cap and aborted controls launch the game again. To isolate cancellation, the second comparison uses two uncapped runs with identical settings. Use controls instead of verify to run just this pair after preflight. SDK mismatch and Unity method cases replay altered metadata through real ingestion and do not constitute other SDK or Unity player runs. Validate other devices, customer workloads, public builds and hosted ingestion separately.
