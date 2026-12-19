#Requires -Version 7.0
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Output,
    [Parameter(Mandatory)][string]$Baseline,
    [Parameter(Mandatory)][string]$BaselineCommit,
    [Parameter(Mandatory)][string]$Candidate,
    [Parameter(Mandatory)][string]$CandidateCommit,
    [Parameter(Mandatory)][string]$Branch,
    [Parameter(Mandatory)][string]$Scenario,
    [Parameter(Mandatory)][string]$Hardware,
    [Parameter(Mandatory)][string]$Graphics,
    [string]$BaselineExe,
    [string]$CandidateExe,
    [string]$GameArgsJson = '[]'
)
$ErrorActionPreference = 'Stop'
foreach ($label in @($Baseline, $BaselineCommit, $Candidate, $CandidateCommit, $Branch, $Scenario, $Hardware, $Graphics)) {
    if ([string]::IsNullOrWhiteSpace($label) -or $label.Length -gt 128 -or $label -match '[\x00-\x1F\x7F]') {
        throw 'Use nonblank labels of at most 128 UTF-16 code units without control characters.'
    }
}
if ($Baseline -ceq $Candidate) { throw 'Use distinct build IDs for baseline and candidate.' }

$launch = $PSBoundParameters.ContainsKey('BaselineExe') -or $PSBoundParameters.ContainsKey('CandidateExe')
if ($launch) {
    $executables = foreach ($exe in @($BaselineExe, $BaselineExe, $CandidateExe)) {
        if (!$exe -or ![IO.Path]::IsPathFullyQualified($exe) -or [IO.Path]::GetExtension($exe) -ine '.exe' -or
            !(Test-Path -LiteralPath $exe -PathType Leaf)) {
            throw 'Supply existing absolute .exe paths for both builds.'
        }
        $exe
    }
    $gameArgs = ConvertFrom-Json -InputObject $GameArgsJson -NoEnumerate
    if ($gameArgs -isnot [array]) { throw 'Use a JSON array of argument strings.' }
    foreach ($argument in $gameArgs) {
        if ($argument -isnot [string]) { throw 'Use a JSON array of argument strings.' }
    }
} elseif ($PSBoundParameters.ContainsKey('GameArgsJson')) {
    throw 'Game arguments require both executables.'
}

function New-FramedashRunEnvironment([string]$Build, [string]$Revision) {
    [ordered]@{
        FRAMEDASH_PERFORMANCE_RUN_ID = [guid]::NewGuid().ToString('D')
        FRAMEDASH_BUILD_ID = $Build
        FRAMEDASH_GIT_COMMIT = $Revision
        FRAMEDASH_GIT_BRANCH = $Branch
        FRAMEDASH_TEST_SCENARIO = $Scenario
        FRAMEDASH_PERFORMANCE_HARDWARE = $Hardware
        FRAMEDASH_PERFORMANCE_GRAPHICS = $Graphics
    }
}

$runs = @(
    New-FramedashRunEnvironment $Baseline $BaselineCommit
    New-FramedashRunEnvironment $Baseline $BaselineCommit
    New-FramedashRunEnvironment $Candidate $CandidateCommit
)
$compare = 'framedash run-diff --baseline {0} --repeat {1} --candidate {2} --format json' -f $runs.FRAMEDASH_PERFORMANCE_RUN_ID
$json = [ordered]@{ runs = $runs; compare = $compare } | ConvertTo-Json -Depth 4
$path = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$stream = [IO.File]::Open($path, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
try {
    $bytes = [Text.Encoding]::UTF8.GetBytes($json)
    $stream.Write($bytes, 0, $bytes.Length)
} finally {
    $stream.Dispose()
}
if ($launch) {
    foreach ($i in 0..2) {
        $start = [Diagnostics.ProcessStartInfo]::new($executables[$i])
        $start.UseShellExecute = $false
        $start.WorkingDirectory = Split-Path -LiteralPath $executables[$i]
        $null = $start.Environment.Remove('FRAMEDASH_API_KEY')
        foreach ($pair in $runs[$i].GetEnumerator()) { $start.Environment[$pair.Key] = $pair.Value }
        foreach ($argument in $gameArgs) { $start.ArgumentList.Add($argument) }
        Write-Host ("Launching {0} / {1}" -f @('baseline', 'repeat', 'candidate')[$i], $runs[$i].FRAMEDASH_PERFORMANCE_RUN_ID)
        $process = [Diagnostics.Process]::Start($start)
        try {
            $process.WaitForExit()
            if ($process.ExitCode -ne 0) { throw "Game exited with code $($process.ExitCode). Use a fresh plan after investigation." }
        } finally {
            $process.Dispose()
        }
    }
}
Write-Output $compare
