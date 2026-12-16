$version=if($Baseline){'1.0.9.0'}else{'1.0.16.0'}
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
        if($m.fault -eq 'ambiguous'){[pscustomobject]@{Driver='oem88.inf';OriginalFileName='HubIdd.inf'}}
        [pscustomobject]@{Driver=$m.pkg;OriginalFileName="$env:windir\System32\DriverStore\FileRepository\hubidd.inf_amd64_abc\$inf"
            ProviderName=$(if($m.fault -eq 'provider'){'Unknown'}else{'THE HUB Lab'});ClassName='Display';Version=$m.version}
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
    if($m.fault -eq 'rc5'){return 5}
    if($m.fault -eq 'child1223'){return 1223}
    if($m.fault -eq 'throw'){throw 'deletion exception'}
    $m.pkg=''
    if($m.fault -in 'timeout3010','triple'){return 3010}
    return 0
}
