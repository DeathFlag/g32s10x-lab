# Produce a sequence of observed wire results and device snapshots. No live adapters.
param([Parameter(Mandatory)][string]$Source)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
. "$Source\Store.ps1"
. "$PSScriptRoot\Memory.ps1"
$rows=@()
function Snapshot {
    $i=Get-HubReceipt;$p=Read-HubPending
    return "$($m.node)/$($m.pkg)/$($i.Oem)/$($p.Step)/$($p.Oem)"
}
function Step($op,$want,$action='normal'){
    $before=Snapshot
    $m.events=@()
    $word=Invoke-HubNativeStep $op $hashes
    $after=Snapshot
    $state=if(Read-HubPending){5}elseif($m.node){6}elseif(Get-HubReceipt){7}else{1}
    Write-Host "$case $op fault=$($m.fault) action=$action boot=$($m.boot) [$before] -> [$after] wire=$word attempts(bind/node/delete)=$($m.binds)/$($m.nodes)/$($m.deletes) calls=$($m.events -join ',') foreign=$($m.foreign)"
    Require ($word -eq $want -and !$m.foreign) "wire=$word expected=$want"
    $script:rows+="$case $action $op $word $state $before $after"
}
$clear=0x43000000
foreach($case in 'files','bare'){
    Reset-Model
    $m.pkg='oem17.inf'
    Require ((Invoke-HubDeviceStep Install $hashes) -eq 20) 'lab compatibility'
    Write-Host 'PASS lab exit=20, no bind or removal'
    Step Install 26 start
    Require (!$m.binds -and !$m.deletes -and !(Read-HubPending)) 'premature modification'
    Step Install 26 reopen
    Step Remove $clear
    Require ($m.deletes -eq 1 -and !$m.pkg) 'residual not cleared once'
    Step Remove $clear repeat
    Require ($m.deletes -eq 1) 'duplicate removal'
    if($case -eq 'files'){$m.alloc='oem71.inf'}
    Step Install 0 reinstall
    Require ($m.binds -eq 1 -and $m.node -eq $m.alloc -and (Get-HubReceipt).Oem -eq $m.node) 'OEM mismatch'
}
foreach($case in 'provider','ambiguous','shared','query','changed','residue','legacy','changed-inf','wrong-version','empty'){
    Reset-Model
    $m.pkg='oem17.inf'
    Step Install 26 start
    $m.fault=$case
    if($case -eq 'changed'){$m.copies['HubIdd.cat']='wrong'}
    if($case -eq 'changed-inf'){$m.published='wrong'}
    if($case -eq 'wrong-version'){$m.version='1.0.9.0'}
    if($case -eq 'legacy'){Save-HubReceipt $hashes $m.pkg '';$m.journal.Installed=$m.journal.Installed.Replace($version,'1.0.9.0')}
    if($case -eq 'residue'){Save-HubReceipt $hashes $m.pkg '';$m.pkg=''}
    Step Remove 0x41000001 refused
    Require (!$m.deletes -and !$m.nodes -and !$m.binds) 'unsafe deletion'
}
foreach($case in 'rc5','throw','timeout3010','child1223','unknown','postthrow','interrupt','timeout-run','run-change','replacement','file-lock','success'){
    Reset-Model
    Step Install 0 seed
    $m.fault=$case
    $want=switch($case){
        rc5 {0x42000005}
        child1223 {0x420004c7}
        timeout3010 {0x44000bc2}
        {$_ -in 'throw','interrupt'} {0x45000015}
        default {$clear}
    }
    Step Remove $want fault
    if($case -eq 'rc5'){Require ((Read-HubPending).Step -eq 'package-result-5') 'lost cause'}
    if($case -eq 'interrupt'){Require ((Read-HubPending).Step -eq 'finish') 'missing retry marker'}
    $m.fault=''
    $m.boot='B'
    Step Remove $clear retry
    Require (!$m.node -and !$m.pkg -and !(Get-HubReceipt) -and !(Read-HubPending)) 'not cleared'
    Step Install 0 reinstall
    Require ($m.binds -eq 2 -and (Get-HubReceipt).Oem -eq $m.node) 'rebind'
}
[IO.File]::WriteAllLines((Join-Path $pwd 'steps.txt'),[string[]]$rows)
