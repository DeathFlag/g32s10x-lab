# Offline schema round trip for a generated private fixture only.
param([Parameter(Mandatory)][string]$Temp)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\Monitor.ps1"
$run=Get-Content "$Temp\run.json" -Raw | ConvertFrom-Json
if($run.source -ne 'SIMULATED'){throw 'Synthetic fixture required'}
$expected=@{HubDisplay=$run.expected.HubDisplay;HubMusic=$run.expected.HubMusic}
$last=0
$lines=foreach($text in [IO.File]::ReadAllLines("$Temp\samples.jsonl")){
    $row=$text|ConvertFrom-Json
    $row.reasons=@(Test-HubSample $row $expected $last)
    if($row.reasons.Count){throw "$($row.index) $($row.reasons)"}
    $last=$row.tick
    $row|ConvertTo-Json -Compress -Depth 9
}
if($lines.Count -ne 368){throw 'Missing phases'}
$lines|Set-Content -LiteralPath "$Temp\roundtrip.jsonl" -Encoding UTF8
"SIMULATED PowerShell schema $($lines.Count) rows"
