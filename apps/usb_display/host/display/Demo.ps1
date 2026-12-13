# The rehearsal has no live adapter, elevation, registry, PnP, player or USB calls.
$ErrorActionPreference='Stop'
. "$PSScriptRoot\Plan.ps1"
Write-Host '【内存模拟】以下状态均为合成输入，不代表真实设备。'
function Assert-Step($Pass,$Label){if(!$Pass){throw "Simulation failed $Label"}}
function Reset-Simulation {
    $script:model=@{Environment=$true;Complete=$true;Trusted=$true;Owned=$true;Pending=$false
        Ready=$false;Node=$false;Boards=1;Identity=$true;Binding=$true;Running=0;File=$false;Startup=$false
        LoginTrace=$false;Prompts=0;Nodes=0;Runs=0;Starts=0;Fault='';Code=106;Calls=@()}
}
$memory={
    param($Step,$Value)
    $m=$script:model
    $m.Calls+=$Step
    switch($Step){
        Inspect {return $m.Clone()}
        Open {if($m.Fault -eq 'guid'){return 5};return 0}
        Device {
            ++$m.Prompts
            if($m.Fault -eq 'cancel'){return 1223}
            if($Value -eq 'Remove'){$m.Node=$m.Ready=$false;return 0}
            if(!$m.Node){$m.Node=$true;++$m.Nodes}
            if($m.Fault -eq 'restart'){return 3010}
            if($m.Fault -eq 'interrupt'){return 5}
            $m.Ready=$true
            return 0
        }
        Copy {if($m.Fault -eq 'copy'){throw 'copy failed'};$m.File=$true}
        Partial {return $m.Pending}
        Trace {return @{Active=$m.LoginTrace;Reason='未配置'}}
        Register {$m.LoginTrace=[bool]$Value;Assert-Step (!$m.Startup -and $m.File) 'duplicate Run';$m.Startup=$true;++$m.Runs}
        Start {
            Assert-Step (!$m.Running -and $m.File) 'duplicate sender'
            if($m.Fault -eq 'start'){throw 'start failed'}
            ++$m.Starts;++$m.Running
        }
        State {return $m.Code}
        Stop {$m.Running=0}
        Unregister {$m.Startup=$m.LoginTrace=$false}
        Clean {$m.File=$false}
        default {throw $Step}
    }
}
function Show-Result($Case,$Result){
    $m=$script:model
    Write-Output "PASS $Case result=$Result prompts=$($m.Prompts) created=$($m.Nodes) registrations=$($m.Runs) starts=$($m.Starts) running=$($m.Running) calls=$($m.Calls -join '/')"
    $m.Calls=@()
}
foreach($case in 'Environment','Complete','Trusted','Owned','Pending','Boards','absent','Identity','Binding','confirm','guid','cancel','restart','interrupt','copy','start'){
    Reset-Simulation
    $m=$script:model
    $m.Fault=$case
    $expected='refused'
    switch($case){
        'Pending' {$m.Pending=$true}
        'Boards' {$m.Boards=2}
        'absent' {$m.Boards=0}
        'cancel' {$expected=1223}
        'restart' {$expected=3010}
        'interrupt' {$expected=5}
        {$_ -in 'Environment','Complete','Trusted','Owned','Identity','Binding'} {$m[$case]=$false}
    }
    try{$result=Invoke-HubPlan Install $memory ($case -ne 'confirm')}
    catch{$result='refused';Write-Host "Expected refusal $case $($_.Exception.Message)"}
    $uac=[int]($case -in 'restart','cancel','interrupt','copy','start')
    Assert-Step ($result -eq $expected -and $m.Prompts -eq $uac -and !$m.Running -and $m.Runs -eq [int]($case -eq 'start')) $case
    Show-Result $case $result
    if($uac){
        $m.Fault=''
        $result=Invoke-HubPlan Install $memory $true
        Assert-Step (!$result -and $m.Nodes -eq 1 -and $m.Runs -eq 1 -and $m.Starts -eq 1 -and $m.Prompts -eq (2-[int]($case -in 'copy','start'))) 'retry'
        Show-Result "$case-retry" $result
    }
}
Reset-Simulation
$m=$script:model
foreach($case in 'first','repeat','login','detach','replug','uninstall','reinstall'){
    $m.Code=113
    $rc=0
    switch($case){
        'login' {
            Assert-Step $m.Startup 'missing login'
            $m.Running=0;$m.Boards=0;$m.Code=100
            & $memory Start
        }
        'detach' {$m.Boards=0;$m.Code=100}
        'replug' {$m.Boards=1}
        'uninstall' {$rc=Invoke-HubPlan Remove $memory $true}
        default {$rc=Invoke-HubPlan Install $memory $true}
    }
    if($case -in 'login','detach','replug'){Write-Host (Get-HubStateText (& $memory State))}
    $removed=$case -eq 'uninstall'
    $count=1+[int]($case -eq 'reinstall')
    $starts=$count+[int]($case -notin 'first','repeat')
    Assert-Step (!$rc -and $m.Nodes -eq $count -and $m.Runs -eq $count -and $m.Starts -eq $starts -and
        $m.Prompts -eq ($count+[int]($case -in 'uninstall','reinstall')) -and $m.Running -eq [int](!$removed) -and
        $m.Startup -ne $removed -and $m.File -ne $removed -and $m.Node -ne $removed) $case
    Show-Result $case $rc
}
Write-Host '演练通过，未更改本机。'
