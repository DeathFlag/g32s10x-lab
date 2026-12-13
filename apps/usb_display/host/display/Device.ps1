#Requires -RunAsAdministrator
param([Parameter(Mandatory)][ValidateSet('Install','Remove')][string]$Operation,
      [Parameter(Mandatory)][switch]$IsolatedLab)
$ErrorActionPreference='Stop'
if(!$IsolatedLab -or ![Environment]::Is64BitProcess -or [Environment]::OSVersion.Version.Build -lt 22000){throw 'Use Windows 11 x64 in the isolated test environment.'}
$node=Join-Path $PSScriptRoot 'HubNode.exe'
$inf=Join-Path $PSScriptRoot 'Driver\HubIdd.inf'
. "$PSScriptRoot\Store.ps1"
. "$PSScriptRoot\Kit.ps1"
$kit=Assert-HubKit -Signed
$mutex=New-Object Threading.Mutex($false,'Global\TheHubLabDisplay6Setup')
try {
    try {$held=$mutex.WaitOne(0)} catch [Threading.AbandonedMutexException] {$held=$true}
    if(!$held){throw 'Another display setup is active'}
    exit (Invoke-HubDeviceStep $Operation $kit)
} finally {
    if($held){$mutex.ReleaseMutex()}
    $mutex.Dispose()
}
