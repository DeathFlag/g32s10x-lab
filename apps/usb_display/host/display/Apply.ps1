#Requires -RunAsAdministrator
param([Parameter(Mandatory)][ValidateSet('Install','Remove')][string]$Operation)
$ErrorActionPreference='Stop'
# This entry is signed and hash-pinned alongside the store and node utility.
# The native verifier holds the machine mutex and deny-write handles until exit.
$parent=Get-CimInstance Win32_Process -Filter "ProcessId=$PID"
$launcher=Get-Process -Id $parent.ParentProcessId -ErrorAction Stop
if($launcher.Path -cne (Join-Path $PSScriptRoot 'HubInstall.exe')){throw 'Restricted device component required'}
$node=Join-Path $PSScriptRoot 'HubNode.exe'
$inf=Join-Path $PSScriptRoot 'Driver\HubIdd.inf'
. "$PSScriptRoot\Store.ps1"
if($driverProvider -cne 'THE HUB'){throw 'Wrong provider'}
$kit=Get-HubHashes (Split-Path $inf)
exit (Invoke-HubNativeStep $Operation $kit)
