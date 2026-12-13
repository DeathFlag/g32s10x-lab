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
$version=if($Baseline){'1.0.9.0'}else{'1.0.10.0'}
$run='memory-run';$name='suite';$target='memory-sender';$root='memory-root'
$quoted='owned';$traced='owned-log';$ordinary=$signed=$true
$hashes=[ordered]@{'HubIdd.inf'='inf';'HubIdd.dll'='dll';'HubIdd.cat'='cat'}
function Require($Condition,$Message){if(!$Condition){throw "$case $Message"}}
function Reset-Model {
    $script:m=@{boot='A';alloc='oem17.inf';binds=0;nodes=0;deletes=0;stops=0;unreg=0;starts=0;foreign=0
        published='inf';copies=([hashtable]$hashes).Clone();fault='';run=$null;pid=0;file=$false;events=@();journal=@{}
        helpers='HubMusic/console/classes/external';version=$version}
}
function Event($s){$m.events+=$s}
function Unsafe {++$m.foreign;throw 'wrong target'}
function Start-Process {Unsafe}
function New-Item {Unsafe}
function Get-PnpDevice {Unsafe}
function Get-HubBoardInfo {return @{Count=1;Identity=$true;Binding=$true}}
function Get-HubNode {if($m.node){return @{Inf=$m.node;Status='OK'}}}
function Get-HubRun {return $m.run}
function Get-HubBoot {return $m.boot}
function Assert-HubFiles {if($m.fault -eq 'file-replaced' -and $m.deviceDone){throw 'foreign file'}}
function Get-HubProcess {
    if($m.pid){return [pscustomobject]@{Id=$m.pid;StartTime=[datetime]::new(10000000+$m.pid);Path=$target}}
}
function Get-HubPublishedHash {return $m.published}
function Get-HubHashes {return $m.copies}
function Get-WindowsDriver([switch]$All,[switch]$Online){
    Require ($All -and $Online) 'not full inventory'
    Event 'All'
    if($m.fault -eq 'empty'){return}
    if($m.fault -eq 'query'){throw 'inventory failed'}
    [pscustomobject]@{Driver='input.inf';OriginalFileName='input.inf';Inbox=$true}
    if($m.pkg){
        $inf=if($m.fault -eq 'reuse'){'Other.inf'}else{'HubIdd.inf'}
        [pscustomobject]@{Driver=$m.pkg;OriginalFileName="$env:windir\System32\DriverStore\FileRepository\hubidd.inf_amd64_abc\$inf"
            ProviderName='THE HUB Lab';ClassName='Display';Version=$m.version}
    }
}
function Assert-HubUnreferenced($Name,[switch]$AllowRoot){
    Event "refs-$Name"
    if($m.fault -eq 'shared' -or (!$AllowRoot -and $m.node)){throw 'still referenced'}
}
function Test-Path($LiteralPath){
    if($LiteralPath -eq $journal){return $true}
    if($LiteralPath -eq $target){return $m.file}
    if($LiteralPath -eq $root){return $false}
    if($LiteralPath -like "$env:windir\INF\oem*.inf"){
        if($m.fault -eq 'denied'){throw 'INF unreadable'}
        return ($m.fault -eq 'residue')
    }
    Unsafe
}
function Get-Item($LiteralPath){
    if($LiteralPath -ne $journal){Unsafe}
    $key=[pscustomobject]@{}
    $key|Add-Member ScriptMethod GetValue {param($k)
        if($m.readFail -eq $k){$m.readFail='';throw "postcheck $k"}
        return $m.journal[$k]
    }
    return $key
}
function New-ItemProperty($LiteralPath,$Name,$Value,$PropertyType,[switch]$Force){
    if($LiteralPath -ne $journal -or $Name -notin 'Installed','Pending'){Unsafe}
    $m.journal[$Name]=$Value
    $step=($Value|ConvertFrom-Json).Step
    Event "set-$Name-$step"
    if($step -eq 'finish' -and $m.fault -in 'changed','pending-changed'){
        $k=if($m.fault -eq 'changed'){'Installed'}else{'Pending'}
        $m.original=$m.journal[$k]
        $m.journal[$k]=$m.original.Replace('oem17','oem71')
    }
}
function Remove-ItemProperty($LiteralPath,$Name){
    Event "clear-$Name"
    if($LiteralPath -eq $run){
        if($m.run -ne $quoted -or $Name -ne 'suite'){Unsafe}
        if($m.fault -in 'both','run-fail','triple'){throw 'Run delete denied'}
        ++$m.unreg
        if($m.fault -ne 'run-noop'){$m.run=$null}
        return
    }
    if($LiteralPath -ne $journal -or $Name -notin 'Installed','Pending'){Unsafe}
    if($m.fault -eq "fail-$Name"){throw "$Name delete denied"}
    $m.journal.Remove($Name)
    if($m.fault -eq "read-$Name"){$m.readFail=$Name}
    if($m.fault -eq 'interrupt' -and $Name -eq 'Installed'){$m.cut=$true;throw 'power cut'}
}
function Remove-Item($LiteralPath){
    if($LiteralPath -ne $target -or $m.pid -or $m.run){Unsafe}
    if($m.fault -eq 'clean'){throw 'locked'}
    $m.file=$false
}
function Start-Sleep {}
function Wait-Process {}
function Invoke-HubSender($Option){
    if($Option -ne '--exit' -or $m.pid -ne 42){Unsafe}
    ++$m.stops
    if($m.fault -in 'timeout','both','triple','timeout3010'){throw 'stop timeout'}
    $m.pid=0
}
function Install-HubRoot {
    Event "bind-$($m.alloc)"
    ++$m.binds
    $m.node=$m.pkg=$m.alloc
    if($m.fault -eq 'broken'){return 5}
    if($m.fault -eq 'bind3010'){return 3010}
    return 0
}
function Remove-HubRoot($Binding){
    if($Binding -ne $m.node -or (Read-HubPending).Oem -ne $Binding){Unsafe}
    Event "node-$Binding"
    ++$m.nodes
    $m.node=''
    return 0
}
function Remove-HubPackage($Name){
    if($m.node -or !$m.pkg -or $m.pkg -ne $Name -or (Read-HubPending).Oem -ne $Name){Unsafe}
    Event "delete-$Name"
    ++$m.deletes
    $m.pkg=''
    if($m.fault -in 'timeout3010','triple'){return 3010}
    return 0
}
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
