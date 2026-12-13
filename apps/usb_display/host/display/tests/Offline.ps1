# Isolated runtime assertions. No import of the live adapter or Device.ps1.
param([Parameter(Mandatory)][string]$Lab,[Parameter(Mandatory)][string]$Temp)
$ErrorActionPreference='Stop'
$Lab=(Resolve-Path $Lab).Path
$script:forbidden=0
function Deny-LiveCall {++$script:forbidden;throw 'Unexpected live operation'}
function Start-Process {Deny-LiveCall}
function Get-PnpDevice {Deny-LiveCall}
function Get-WindowsDriver {Deny-LiveCall}
function New-ItemProperty {Deny-LiveCall}
function Remove-ItemProperty {Deny-LiveCall}
function Set-ItemProperty {Deny-LiveCall}
function Get-ItemProperty {Deny-LiveCall}
function pnputil.exe {Deny-LiveCall}
function Read-HubAst($File){
    $issues=$null
    $ast=[Management.Automation.Language.Parser]::ParseFile($File,[ref]$null,[ref]$issues)
    if($issues){throw ($issues|Out-String)}
    return $ast
}
foreach($file in Get-ChildItem "$PSScriptRoot\*.ps1","$Lab\*.ps1"){
    $null=Read-HubAst $file.FullName
    Write-Output "Syntax PASS $($file.Name)"
}
$pattern=Get-Content -LiteralPath "$PSScriptRoot\Pattern.ps1" -Raw
$pattern=$pattern.Substring($pattern.IndexOf('Add-Type -AssemblyName'))
$pattern=$pattern.Substring(0,$pattern.IndexOf('[HubPattern]::ShowLab'))
& ([scriptblock]::Create($pattern))
Write-Output 'Pattern C# compiled without showing UI'
foreach($file in 'Plan.ps1','Demo.ps1'){
    $ast=Read-HubAst "$Lab\$file"
    if($ast.Extent.Text -match 'HKCU:|HKLM:|Registry::|RunAs|Start-Process|pnputil|HubNode\.exe|Device\.ps1|Setup\.ps1|Get-WindowsDriver|Get-PnpDevice'){
        throw "Unexpected OS reference in $file"
    }
}
& "$Lab\Demo.ps1"
if($script:forbidden){throw 'Live action attempted'}
Write-Output 'Guard PASS mutation and system calls=0. Demo and Plan use memory only.'
# Test the real USB inventory predicate against memory devices.
$ast=Read-HubAst "$Lab\Setup.ps1"
$fn=$ast.Find({param($item) $item -is [Management.Automation.Language.FunctionDefinitionAst] -and $item.Name -eq 'Get-HubBoardInfo'},$true)
. ([scriptblock]::Create($fn.Extent.Text))
function Get-PnpDevice {return $rows}
function Get-PnpDeviceProperty($InstanceId,$KeyName){
    $mi=($InstanceId -split 'MI_')[1].Substring(0,2)
    $svc=if($mi -eq '00'){if($case -eq 'binding'){'Unknown'}else{'WinUSB'}}elseif($mi -eq '02'){'usbaudio'}else{'HidUsb'}
    $parent=if($case -eq 'parent'){'other'}else{$id}
    [pscustomobject]@{KeyName='DEVPKEY_Device_Service';Data=$svc}
    [pscustomobject]@{KeyName='DEVPKEY_Device_Parent';Data=$parent}
}
foreach($case in 'ok','absent','wrong','ambiguous','binding','parent','noHid'){
    $id='USB\VID_A108&PID_AD13\AD100'
    $rows=@([pscustomobject]@{InstanceId='unrelated'})
    if($case -ne 'absent'){$rows+=[pscustomobject]@{InstanceId=$id}}
    if($case -eq 'wrong'){$rows[1].InstanceId+='2'}
    if($case -eq 'ambiguous'){$rows+=[pscustomobject]@{InstanceId="$id-2"}}
    foreach($mi in '00','01','02','04'){
        if($mi -eq '04' -and $case -eq 'noHid'){continue}
        $rows+=[pscustomobject]@{InstanceId="USB\VID_A108&PID_AD13&MI_$mi\fixture";Status='OK'}
    }
    $board=Get-HubBoardInfo
    if($board.Binding -ne ($case -eq 'ok') -or $board.Identity -ne ($case -notin 'absent','wrong','ambiguous')){throw $case}
    Write-Output "PASS USB predicate $case count=$($board.Count) identity=$($board.Identity) binding=$($board.Binding)"
}
foreach($step in 'Before','Bare','Installed','Detached','Reconnected','Removed','Reinstalled'){
    & "$PSScriptRoot\Snapshot.ps1" -Step $step -Results $Temp -Simulate
}
& "$PSScriptRoot\Timeline.ps1" -Output "$Temp\timeline" -DryRun
if($script:forbidden){throw 'Live action attempted'}
Write-Output 'PASS offline collection'
