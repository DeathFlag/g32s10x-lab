# Offline. Keep only the serialized machine records across a restart.
param([Parameter(Mandatory)][string]$Source)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
. "$Source\Store.ps1"
. "$PSScriptRoot\Memory.ps1"
$normalNode=(Get-Command Remove-HubRoot -CommandType Function).ScriptBlock
$normalPackage=(Get-Command Remove-HubPackage -CommandType Function).ScriptBlock
function Remove-HubRoot($Binding){
    if($m.fault -eq 'node'){
        if(!$Binding -or $Binding -ne $m.node -or (Read-HubPending).Oem -ne $Binding){Unsafe}
        ++$m.nodes
        if($cause -eq 'throw'){throw 'simulated child exception'}
        if($cause -eq 3010 -or !$cause){$m.node=''}
        return $cause
    }
    return (& $normalNode $Binding)
}
function Remove-HubPackage($Name){
    if($m.fault -eq 'package'){
        if($m.node -or !$Name -or $Name -ne $m.pkg -or (Read-HubPending).Oem -ne $Name){Unsafe}
        ++$m.deletes
        if($cause -eq 'throw'){throw 'simulated child exception'}
        if($cause -eq 3010 -or !$cause){$m.pkg=''}
        return $cause
    }
    return (& $normalPackage $Name)
}
function Restore-Snapshot($snapshot,$boot){
    Reset-Model
    $saved=$snapshot|ConvertFrom-Json
    $m.node=$saved.node
    $m.pkg=$saved.pkg
    $m.boot=$boot
    foreach($prop in $saved.journal.PSObject.Properties){$m.journal[$prop.Name]=$prop.Value}
}
$rows=@()
$codes=@(0,5,21,22,1223,3010,16777215,16777216,2147483647,-2147483648,-1073741510,-1,2147483649,4294967295,'throw')
foreach($stage in 'node','package'){
    foreach($inputCode in $codes){
        $case="$stage-$inputCode"
        Reset-Model
        Require ((Invoke-HubNativeStep Install $hashes) -eq 0) 'install'
        $m.fault=$stage
        $cause=$inputCode
        if($cause -ne 'throw'){
            $signed=if($inputCode -gt 2147483647){$inputCode-4294967296}else{$inputCode}
            & "$env:SystemRoot\System32\cmd.exe" /d /c "exit /b $signed" | Out-Host
            $observed=$LASTEXITCODE
            Require ($observed -eq $signed) "signed=$observed"
            $bits=[BitConverter]::ToUInt32([BitConverter]::GetBytes([int]$observed),0)
            if($inputCode -gt 2147483647){$cause=$bits}else{$cause=$observed}
            Write-Host "CHILD stage=$stage input=$inputCode LASTEXITCODE=$observed unsigned=$bits"
        }
        $word=Invoke-HubNativeStep Remove $hashes
        $p=Read-HubPending
        $expected=if(!$cause){0x43000000}elseif($cause -eq 'throw'){0x45000015}
            elseif($cause -eq 3010){0x44000bc2}
            elseif($cause -lt 0 -or $cause -gt 16777215){if($stage -eq 'node'){0x48000015}else{0x47000015}}
            elseif($stage -eq 'node'){0x46000000 -bor $cause}else{0x42000000 -bor $cause}
        Require ($word -eq $expected -and !$m.foreign) "wire=$word expected=$expected"
        if($cause){Require ((Get-HubReceipt) -and $p -and !($m.events -like 'clear-*')) 'early cleanup'}
        if($cause -eq 'throw'){Require ($p.Step -eq "remove-$stage") 'missing interrupted step'}
        elseif($cause){Require ($p.Step -ceq "$stage-result-$cause" -and $p.LastResult -ceq $p.Step) 'cause'}
        else{Require (!$p -and !$m.node -and !$m.pkg -and !(Get-HubReceipt)) 'normal'}
        $snapshot=@{node=$m.node;pkg=$m.pkg;journal=$m.journal}|ConvertTo-Json -Compress
        $file=Join-Path $pwd "snapshot-$case.json"
        [IO.File]::WriteAllText($file,$snapshot)
        Write-Host ('STORE {0} wire=0x{1:X8} nodes={2} deletes={3} snapshot={4}' -f $case,$word,$m.nodes,$m.deletes,$snapshot)
        if($stage -eq 'package' -and $cause -eq -1){$badBase=$snapshot}
        foreach($boot in 'A','B'){
            Restore-Snapshot ([IO.File]::ReadAllText($file)) $boot
            $needNode=[int][bool]$m.node
            $needPackage=[int][bool]$m.pkg
            if($cause){Require ((Invoke-HubNativeStep Install $hashes) -eq 1 -and !$m.binds) 'pending install'}
            $retry=Invoke-HubNativeStep Remove $hashes
            if($boot -eq 'A' -and $cause -eq 3010){
                Require ($retry -eq $word -and !$m.nodes -and !$m.deletes -and (Read-HubPending)) 'same boot'
                Write-Host "RESTART $case same boot held, no mutation"
                continue
            }
            Require (!$m.node -and !$m.pkg -and !(Get-HubReceipt) -and !(Read-HubPending)) 'first recovery'
            if($cause){
                $events=@($m.events -like 'clear-*') -join '/'
                Require ($events -eq 'clear-Installed/clear-Pending') 'cleanup order'
            }
            $again=Invoke-HubNativeStep Remove $hashes
            Require ($retry -eq 0x43000000 -and $again -eq $retry -and !$m.node -and !$m.pkg -and
                     !(Get-HubReceipt) -and !(Read-HubPending) -and $m.nodes -eq $needNode -and
                     $m.deletes -eq $needPackage -and !$m.foreign) 'unsafe retry'
            $bind=Invoke-HubNativeStep Install $hashes
            Require (!$bind -and $m.binds -eq 1 -and $m.node -and $m.node -eq $m.pkg -and
                     (Get-HubReceipt).Oem -eq $m.pkg -and !$m.foreign) 'rebind'
            Write-Host ('RESTORE {0} boot={1} retry=0x{2:X8} repeat=0x{3:X8} nodeCalls={4} deletes={5} install={6} oem={7} foreign=0' -f $case,$boot,$retry,$again,$m.nodes,$m.deletes,$bind,$m.node)
            if($boot -eq 'B'){$rows+="$stage $cause $word $retry $again $bind"}
        }
    }
}
foreach($step in @('bad','finish!','remove-PACKAGE','x-result-1','node-result--2147483649','package-result-4294967296',
    'node-result-9999999999999','package-result-0','node-result--0','node-result-01','node-result-+1',
    "package-result--1`n",'node-result--1x','node-result---1','node-result-3010',@('finish','remove-package'))){
    Restore-Snapshot $badBase 'B'
    $p=Read-HubPending
    $p.Step=$step
    $p.PSObject.Properties.Remove('LastResult')
    $m.journal.Pending=$p|ConvertTo-Json -Compress
    $before=$m.journal.Pending
    Require ((Invoke-HubNativeStep Remove $hashes) -eq 0x41000001 -and $before -ceq $m.journal.Pending -and
             !$m.deletes -and !$m.nodes -and !$m.foreign) 'step accepted'
    Write-Host "REJECT malformed step=[$step] journal retained"
}
foreach($case in 'reuse','provider','ambiguous','shared','query','legacy','hash','origin','instance','oem','boot','last','returned','interrupt'){
    Restore-Snapshot $badBase 'B'
    $m.fault=$case
    switch($case){
        legacy {$m.journal.Installed=$m.journal.Installed.Replace($version,'1.0.9.0')}
        hash {$m.copies['HubIdd.dll']='other'}
        origin {$m.journal.Pending=$m.journal.Pending.Replace('HubIdd.inf','other.inf')}
        instance {$m.journal.Pending=$m.journal.Pending.Replace('0000','0001')}
        oem {$m.journal.Pending=$m.journal.Pending.Replace('oem17','oem71')}
        boot {$m.journal.Pending=$m.journal.Pending.Replace('"RestartBoot":""','"RestartBoot":123')}
        last {$p=Read-HubPending;$p.LastResult='node-result-5';$m.journal.Pending=$p|ConvertTo-Json -Compress}
        returned {$m.node=$m.pkg}
    }
    $before=$m.journal.Pending
    $rc=Invoke-HubNativeStep Remove $hashes
    if($case -eq 'interrupt'){
        Require ($rc -eq 0x45000015 -and (Read-HubPending).Step -eq 'finish' -and !$m.pkg -and $m.deletes -eq 1) 'lost finish'
        $m.fault=''
        Require ((Invoke-HubNativeStep Remove $hashes) -eq 0x43000000 -and $m.deletes -eq 1) 'finish retry'
    }else{
        Require ($rc -eq 0x41000001 -and $m.journal.Pending -ceq $before -and !$m.nodes -and !$m.deletes -and !$m.foreign) 'unsafe'
    }
    Write-Host "GUARD $case wire=$rc nodes=$($m.nodes) deletes=$($m.deletes) pending=$([bool]$m.journal.Pending) foreign=$($m.foreign)"
}
[IO.File]::WriteAllLines((Join-Path $pwd 'results.txt'),[string[]]$rows)
Write-Host "RESULTS PASS rows=$($rows.Count)"
