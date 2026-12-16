param([switch]$IsolatedLab,[switch]$Simulate)
$ErrorActionPreference='Stop'
if($Simulate.IsPresent -eq $IsolatedLab.IsPresent){throw 'Choose simulated or authorized isolated preflight'}
$lab=Join-Path (Split-Path $PSScriptRoot) 'Display-Lab'
. "$lab\Store.ps1"
. "$lab\Kit.ps1"
$signed=Test-Path -LiteralPath "$lab\Signed.json"
$null=Assert-HubKit -Signed:$signed
$music="$PSScriptRoot\..\HubMusic.exe"
if(!(Test-Path -LiteralPath $music)){$music="$PSScriptRoot\..\HubDisplay\Music\HubMusic.exe"}
if((Get-Item $music).VersionInfo.FileVersion -ne '2.26.0.0'){throw 'Unexpected music build'}
if((Get-Item -LiteralPath "$PSScriptRoot\Probe.exe").VersionInfo.FileVersion -ne '1.0.16.0'){throw 'Probe missing or wrong version'}
Write-Host "Checked Display 1.0.16 Music 2.26.0 signed-copy=$signed"
if($Simulate){
    Write-Host "SIMULATED preflight only. No live acceptance."
    & "$lab\Wizard.ps1" -Rehearse
    return
}
if((Get-CimInstance Win32_OperatingSystem).ProductType -ne 1){throw 'Windows 11 client required'}
& "$lab\Setup.ps1" -Operation Status
Write-Host 'Keep a clean restore point and all seven separate checkpoints. Never run on your daily machine.'
