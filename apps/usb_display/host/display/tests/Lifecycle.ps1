# No live entry point. Extract only the user checks, never the launcher or device command.
param([Parameter(Mandatory)][string]$Lab,[switch]$Baseline)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
. "$Lab\Plan.ps1"
. "$Lab\Store.ps1"
$tokens=$errors=$null
$ast=[Management.Automation.Language.Parser]::ParseFile("$Lab\Setup.ps1",[ref]$tokens,[ref]$errors)
if($errors){throw $errors}
$functions=@('Get-HubInspection')
if(!$Baseline){$functions+='Get-HubSenderKey','Stop-HubUser','Unregister-HubUser','Clear-HubUser','Test-HubPartial'}
foreach($fn in $functions){
    $def=$ast.Find({param($n) $n -is [Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $fn},$true)
    if(!$def -or $def.Extent.Text -match 'Start-Process|RunAs|Get-CimInstance|Get-PnpDevice'){throw "unsafe extraction $fn"}
    . ([scriptblock]::Create($def.Extent.Text))
}
. "$PSScriptRoot\Memory.ps1"
$adapter={
    param($Step,$Value)
    Event $Step
    switch($Step){
        Inspect {
            if($m.fault -eq 'inspect' -and $m.deviceDone){throw 'inspection unavailable'}
            return Get-HubInspection
        }
        Open {return 0}
        Device {
            if($m.fault -eq 'cancel'){return 1223}
            if($m.fault -eq 'denied-uac'){throw 'before authorization'}
            if($Baseline){
                try{
                    if($Value -eq 'Install'){$rc=Invoke-HubInstall $hashes}
                    else{$rc=Invoke-HubRemoval $hashes}
                }catch{Write-Warning $_.Exception.Message;$rc=1}
            }else{$rc=Invoke-HubDeviceStep $Value $hashes}
            if($m.cut){throw 'whole application interrupted'}
            $m.deviceDone=$true
            if($m.fault -eq 'run-change'){$m.run='external'}
            if($m.fault -eq 'replace'){$m.pid=99}
            return $rc
        }
        Partial {if($Baseline){return [bool](Read-HubPending)};return Test-HubPartial}
        Copy {$m.file=$true}
        Register {$m.run=$quoted}
        Start {$m.pid=42;++$m.starts}
        State {return 113}
        Stop {if($Baseline){Invoke-HubSender '--exit'}else{Stop-HubUser $Value}}
        Unregister {if($Baseline){Remove-ItemProperty $run $name}else{Unregister-HubUser $Value}}
        Clean {if($Baseline){$m.file=$false}else{Clear-HubUser}}
        default {Unsafe}
    }
}
function Snapshot {
    $a=Get-HubReceipt;$b=Read-HubPending
    return "boot=$($m.boot) node=$($m.node) pkg=$($m.pkg) receipt=$($a.Oem) restart=$($a.RestartBoot) pending=$($b.Step)/$($b.Oem) pid=$($m.pid) run=$($m.run) file=$($m.file) binds=$($m.binds) nodes=$($m.nodes) deletes=$($m.deletes) stops=$($m.stops) unregister=$($m.unreg) starts=$($m.starts)"
}
function Attempt($Operation,$Wanted=0){
    $m.events=@();$m.deviceDone=$false
    $before=Snapshot
    $rc=-1
    try{$rc=Invoke-HubPlan $Operation $adapter ($m.fault -ne 'unconfirmed')}
    catch{Write-Warning $_.Exception.Message}
    Write-Host "$case $Operation fault=$($m.fault) [$before] -> [$(Snapshot)] rc=$rc calls=$($m.events -join '/') foreign=$($m.foreign)"
    Require (!$m.foreign -and $m.helpers -eq 'HubMusic/console/classes/external') 'foreign operation'
    if($Wanted -ne 'any'){Require ($rc -eq $Wanted) "unexpected exit $rc wanted $Wanted"}
    else{Require ($rc -ne 0) 'false success'}
}
function Stale {
    Reset-Model
    Save-HubReceipt $hashes 'oem17.inf' ''
}
if($Baseline){
    $case='old-R1';Stale;$m.alloc='oem71.inf';Attempt Install 1
    Require ($m.binds -eq 1 -and $m.node -ne (Get-HubReceipt).Oem) 'no old conflict'
    foreach($case in 'fail-Installed','timeout','timeout3010'){
        Reset-Model;Attempt Install;$m.fault=$case;Attempt Remove 'any'
        Require ($m.run -and $m.pid -and !$m.node -and !$m.pkg) 'old leak absent'
    }
    Write-Host 'REJECT old R1 R2 R3 by state, no digest predicate'
    exit 1
}
foreach($new in 'oem71.inf','oem17.inf'){
    $case="stale-$new";Stale;$m.alloc=$new
    Attempt Install 20
    Require (!$m.binds -and (Get-HubReceipt).Oem -eq 'oem17.inf') 'created prematurely'
    Attempt Remove;Attempt Install;Attempt Install
    Require ($m.binds -eq 1 -and (Get-HubReceipt).Oem -eq $new) 'wrong binding'
    Attempt Remove;Attempt Remove;Attempt Install
    Require ($m.binds -eq 2 -and $m.deletes -eq 1) 'reinstall failed'
    "PASS lifecycle=$case"
}
foreach($case in 'moved','reuse','root','residue','shared','empty','query','denied','inf','dll','cat','signed','published','legacy','orphan'){
    Stale;$m.fault=$case
    switch($case){
        moved {$m.pkg='oem71.inf'}
        root {$m.node=$m.pkg='oem71.inf'}
        signed { $m.journal.Installed=$m.journal.Installed.Replace('cat','different') }
        {$_ -in 'inf','dll','cat','published','reuse','legacy','orphan'} {
            $m.pkg='oem17.inf'
            if($case -in 'inf','dll','cat'){$m.copies["HubIdd.$case"]='other'}
            if($case -eq 'published'){$m.published='other'}
            if($case -eq 'legacy'){$m.version='1.0.9.0'}
        }
    }
    $before=$m.journal.Installed
    Attempt Install 'any'
    if($case -ne 'orphan'){Attempt Remove 'any'}
    Require (!$m.binds -and !$m.deletes -and !$m.nodes -and $before -ceq $m.journal.Installed) 'unsafe'
    $m.fault='';$m.node=$m.pkg='';$m.version=$version;$m.published='inf';$m.copies=([hashtable]$hashes).Clone()
    if($case -eq 'signed'){Save-HubReceipt $hashes 'oem17.inf' ''}
    Attempt Remove;Attempt Install
    "PASS lifecycle=$case"
}
foreach($case in 'broken','bind3010'){
    Reset-Model;$m.fault=$case;Attempt Install 'any'
    if($case -eq 'bind3010'){Attempt Install 'any';Attempt Remove 3010;$m.boot='B'}
    $m.fault='';Attempt Install
    Require ($m.binds -eq 1 -and $m.starts -eq 1) 'duplicate creation'
    "PASS lifecycle=$case"
}
foreach($mode in 'node','receipt','retry'){
    foreach($fault in 'fail-Installed','read-Installed','interrupt','fail-Pending','read-Pending','changed','pending-changed'){
        $case="$mode-$fault";Reset-Model;Attempt Install
        if($mode -eq 'receipt'){$m.pkg=$m.node=''}
        if($mode -eq 'retry'){$m.fault='fail-Installed';Attempt Remove 21}
        $m.fault=$fault
        if($fault -in 'changed','pending-changed' -and $mode -eq 'retry'){
            $m.journal.Pending=$m.journal.Pending.Replace('finish','remove-package')
        }
        Attempt Remove $(if($fault -eq 'interrupt'){-1}else{21})
        Require (!$m.node -and !$m.pkg -and $m.file -and ($m.cut -or (!$m.pid -and !$m.run))) 'unfinished session'
        Require ($m.journal.Pending -or $fault -eq 'read-Pending') 'lost progress'
        if($fault -in 'changed','pending-changed'){
            $k=if($fault -eq 'changed'){'Installed'}else{'Pending'}
            Require ($m.journal[$k] -match 'oem71') 'overwrote external change'
            $m.journal[$k]=$m.original
        }
        $m.fault='';$m.cut=$false;Attempt Remove;Attempt Remove;Attempt Install
        Require ($m.deletes -eq [int]($mode -ne 'receipt') -and $m.nodes -eq $m.deletes -and $m.binds -eq 2) 'duplicate teardown'
        "PASS lifecycle=$case"
    }
}
foreach($case in 'timeout','timeout3010','run-fail','run-noop','run-change','replace','both','triple','clean','inspect','file-replaced','unconfirmed','cancel','denied-uac','login'){
    Reset-Model;Attempt Install
    if($case -eq 'login'){$m.pid=0;$m.pid=42;++$m.starts}
    $m.fault=$case
    $early=$case -in 'unconfirmed','cancel','denied-uac'
    $restart=$case -in 'timeout3010','triple'
    Attempt Remove $(if($case -eq 'cancel'){1223}elseif($early){-1}elseif($restart){3010}elseif($case -eq 'login'){0}else{22})
    if($early){Require ($m.node -and $m.pid -and $m.run -and $m.file -and !$m.deletes -and !$m.stops) 'early mutation'}
    if($case -in 'timeout','timeout3010','replace','file-replaced'){Require ($m.pid -and !$m.run -and $m.file) 'skipped Run'}
    if($case -in 'run-fail','run-noop','run-change','both','triple'){Require ($m.run -and $m.file) 'missing Run failure'}
    if($case -eq 'run-change'){Require ($m.run -eq 'external') 'foreign Run removed';$m.run=$null}
    if($case -eq 'replace'){Require (!$m.stops -and $m.pid -eq 99) 'foreign stop';$m.pid=0}
    $m.fault=''
    if($restart){Require (Read-HubPending).RestartBoot 'no restart';Attempt Remove 3010;$m.boot='B'}
    Attempt Remove;Attempt Remove;Attempt Install
    Require ($m.deletes -eq 1 -and $m.binds -eq 2) 'duplicate deletion'
    "PASS lifecycle=$case"
}
