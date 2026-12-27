# PowerShell 7. Run against an already built Win64 Editor target.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Project,
    [string]$EngineRoot = $env:UE_ROOT
)
$ErrorActionPreference = 'Stop'
if (!$EngineRoot) { throw 'Pass -EngineRoot or set UE_ROOT to the folder containing Engine.' }
$uproject = Get-Item -LiteralPath $Project
if ($uproject.PSIsContainer -or $uproject.Extension -ne '.uproject') { throw 'Pass one .uproject file.' }
$editor = Join-Path $EngineRoot 'Engine/Binaries/Win64/UnrealEditor-Cmd.exe'
if (!(Test-Path -LiteralPath $editor -PathType Leaf)) { throw "Missing editor: $editor" }
$run = Join-Path $uproject.DirectoryName ('Saved/DreamSFX/Checks/' + [guid]::NewGuid().ToString('N'))
$inputFile = Join-Path $run 'request.json'
$report = Join-Path $run 'report.json'
$log = Join-Path $run 'editor.log'
$cases = 'confirm', 'blast-cancel', 'blast-impact'
$requests = @(@{action = 'check'; args = @{library = 'factory'; all = $true}})
foreach ($case in $cases) { $requests += @{action = 'verify'; args = @{preset = $case}} }
[void](New-Item -ItemType Directory -Path $run)
@{requests = $requests; continueOnError = $true} | ConvertTo-Json -Depth 6 |
    Set-Content -LiteralPath $inputFile -Encoding utf8NoBOM
Write-Host "DreamSFX report: $report"
& $editor $uproject.FullName -run=DreamSFXAgent "-Request=$inputFile" "-Report=$report" "-abslog=$log" `
    -unattended -nullrhi -nosound -NoDreamMCP -nop4 -nosplash
$exitCode = $LASTEXITCODE
if (!(Test-Path -LiteralPath $report -PathType Leaf)) { throw "No report. See $log" }
$batch = Get-Content -LiteralPath $report -Raw | ConvertFrom-Json -Depth 64
if ($exitCode -ne 0 -or $batch.ok -ne $true -or $batch.results.Count -ne $requests.Count) {
    $batch.results | Where-Object { !$_.ok } | ForEach-Object { Write-Host $_.summary }
    throw "DreamSFX failed or did not complete every request. See $report and $log"
}
foreach ($item in $batch.results) {
    if ($item.ok -ne $true -or $item.writes.Count) { throw "Unexpected failure or project write. See $report" }
}
$library = $batch.results[0].data
$expected = @(Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot '../Resources/Presets') -Filter '*.dsfx' -File -Recurse).Count
if ($expected -eq 0 -or $library.library -ne 'factory' -or $library.scope -ne 'library' -or
    $library.validated -ne $expected -or $library.results.Count -ne $expected) {
    throw "Expected $expected factory sources. Check which DreamSFX installation the host uses. See $report"
}
for ($i = 0; $i -lt $cases.Count; ++$i) {
    $item = $batch.results[$i+1]
    $signal = $item.data.render
    if ($signal.backend -ne 'both' -or $signal.metaComparison.bitIdentical -ne $true -or
        $signal.frames -le 0 -or $signal.clippedSamples -ne 0 -or $signal.silent -ne $false) {
        throw "Signal check failed for $($cases[$i]). See $report"
    }
    if ($i -gt 0) {
        $expectedStarts = $i - 1
        $checks = @($signal.voiceAssertions | Where-Object { $_.bank -eq 'firstCrack' })
        if ($checks.Count -ne 1 -or $checks[0].actual -ne $expectedStarts -or !$checks[0].passed) {
            throw "Unexpected firstCrack count in $($cases[$i]). See $report"
        }
    }
    $clips = @($item.artifacts | Where-Object { $_.kind -eq 'audio' })
    $count = if ($i -eq 0) { 2 } else { 1 }
    if ($clips.Count -ne $count) { throw "Expected $count WAVs for $($cases[$i]). See $report" }
    foreach ($clip in $clips) {
        $path = Join-Path $uproject.DirectoryName $clip.path
        if ((Get-Item -LiteralPath $path).Length -le 44) { throw "Empty WAV: $path" }
    }
    Write-Host "$($cases[$i])  $($item.summary)"
}
Write-Output "DreamSFX quick check passed: $expected factory sources, $($cases.Count) scenarios, no source or asset writes."
