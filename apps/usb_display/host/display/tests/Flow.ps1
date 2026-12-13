param([Parameter(Mandatory)][string]$Lab,[Parameter(Mandatory)][string]$Temp)
$ErrorActionPreference='Stop'
. "$Lab\Demo.ps1" *> $null
. "$Lab\Kit.ps1"
. "$PSScriptRoot\Monitor.ps1"
$observer={
    param($Step,$Value)
    if($Step -eq 'Device' -and $model.Fault -in 'elevation','partial','restart-remove','failed'){
        $model.Prompts++;$model.Calls+=$Step
        if($model.Fault -eq 'elevation'){throw 'elevation failed'}
        if($model.Fault -eq 'failed'){return 5}
        $model.Node=$model.Ready=$false;$model.Pending=$true
        if($model.Fault -eq 'partial'){return 5}
        return 3010
    }
    if($Step -eq 'Device' -and !$model.Fault){$model.Pending=$false}
    if($Step -eq 'Stop'){$script:lease='free';$script:pause.Dispose();$script:pause=$null}
    if($Step -eq 'Start'){$script:lease='sender';$script:pause=[Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,$eventName)}
    if($Step -eq 'Trace'){return $script:observation}
    & $memory $Step $Value
}
foreach($state in 'running','paused','paused-held','absent'){
    foreach($fault in 'unconfirmed','cancel','elevation','failed','partial','restart-remove','accepted'){
        Reset-Simulation
        $eventName='Local\Phase7Test-'+[guid]::NewGuid().ToString('N')
        $extra=$null
        $rc=Invoke-HubPlan Install $observer $true
        Assert-Step (!$rc -and $model.Running -eq 1) 'setup'
        if($state -like 'paused*'){$null=$pause.Set();$script:lease='released'}
        if($state -eq 'paused-held'){$extra=[Threading.EventWaitHandle]::OpenExisting($eventName)}
        if($state -eq 'absent'){& $observer Stop}
        $model.Fault=$fault
        $model.Calls=@()
        $model.Prompts=0
        $old=$pause
        $originalLease=$lease
        $rc=$null
        try{$rc=Invoke-HubPlan Remove $observer ($fault -ne 'unconfirmed')}catch{
            if($fault -notin 'unconfirmed','elevation'){throw}
            if($fault -eq 'elevation' -and $_.Exception.Message -ne 'elevation failed'){throw}
            $rc=-1
        }
        $wanted=@{unconfirmed=-1;cancel=1223;elevation=-1;failed=5;partial=5;'restart-remove'=3010;accepted=0}
        $changed=$fault -in 'accepted','partial','restart-remove'
        $running=(!$changed -and $state -ne 'absent')
        Assert-Step ($rc -eq $wanted[$fault] -and $model.Prompts -eq [int]($fault -ne 'unconfirmed') -and
           $model.Running -eq [int]$running -and $model.Starts -eq 1 -and $model.Startup -ne $changed -and
           $model.File -eq ($fault -ne 'accepted')) "$state/$fault $rc"
        if($running){Assert-Step ([object]::ReferenceEquals($old,$pause) -and $pause.WaitOne(0) -eq ($state -like 'paused*')) 'lost pause'}
        Assert-Step ($lease -eq $(if($changed){'free'}else{$originalLease})) 'simulated USB ownership'
        if(!$changed){Assert-Step ($model.Calls -notcontains 'Stop' -and $model.Calls -notcontains 'Start') 'process disturbed'}
        if($changed -and $state -ne 'absent'){Assert-Step ($model.Calls.IndexOf('Stop') -gt $model.Calls.IndexOf('Device')) 'premature stop'}
        "PASS flow=$state/$fault simulatedUSB=$originalLease->$lease result=$rc starts=$($model.Starts) running=$($model.Running) calls=$($model.Calls -join '/')"
        if($fault -ne 'accepted'){
            $model.Fault=''
            $n=$model.Prompts
            $rc=Invoke-HubPlan Remove $observer $true
            Assert-Step (!$rc -and $model.Prompts -eq $n+1 -and !$model.Node -and !$model.Pending -and !$model.File -and !$model.Running -and !$model.Startup) 'retry'
        }
        if($extra){Assert-Step ($extra.WaitOne(0)) 'surviving handle';$extra.Dispose()}
        $gone=$false
        try{$unexpected=[Threading.EventWaitHandle]::OpenExisting($eventName);$unexpected.Dispose()}catch [Threading.WaitHandleCannotBeOpenedException]{$gone=$true}
        Assert-Step $gone 'last handle must be closed'
        $rc=Invoke-HubPlan Install $observer $true
        Assert-Step (!$rc -and $model.Running -eq 1 -and $model.Starts -eq 2 -and !$pause.WaitOne(0)) 'reinstall'
        $pause.Dispose()
    }
}
foreach($key in 'first5','3then5','repeat5','prior-on','prior-off','current-only','old-log','unwritable'){
    Reset-Simulation
    $model.Code=113
    $script:observation=@{Active=$true;Reason=''}
    if($key -ne 'first5'){
        $on=$key -notin '3then5','prior-off','current-only'
        $rc=Invoke-HubPlan Install $memory $true $on
        Assert-Step (!$rc) 'initial'
        if($key -like 'prior-*'){$model.Running=0}
        $script:observation.Active=$on -or $key -eq 'current-only'
        if(!$script:observation.Active){$script:observation.Reason='not configured'}
    }
    if($key -in 'old-log','unwritable'){
        $f=Join-Path $Temp ($key+'.csv')
        [IO.File]::WriteAllText($f,"900,heartbeat,7"+[char]10)
        $lock=$null
        if($key -eq 'unwritable'){$lock=[IO.File]::Open($f,'Open','ReadWrite','None')}
        try{$script:observation=Measure-HubTrace $f 7 25}finally{if($lock){$lock.Dispose()}}
        Assert-Step (!$observation.Active -and $observation.Reason) 'stale trace'
    }
    $rc=Invoke-HubPlan Install $observer $true $true
    $login=$key -notin '3then5','prior-off','current-only'
    $good=$key -in 'first5','repeat5','prior-on'
    Assert-Step ($model.LoginTrace -eq $login -and $model.Prompts -eq 1 -and $model.Runs -eq 1 -and $model.Running -eq 1 -and
        $rc -eq $(if($good){0}else{12})) "incorrect result $key"
    "PASS menu=$key session=$($observation.Active) login=$($model.LoginTrace) rc=$rc"
    if($pause){$pause.Dispose()}
}
Assert-Step ((Test-HubHeartbeat '101,heartbeat,42' 100 105 42) -and
    !(Test-HubHeartbeat '90,heartbeat,42' 100 105 42) -and !(Test-HubHeartbeat '101,heartbeat,21' 100 105 42) -and
    !(Test-HubHeartbeat '111,heartbeat,42' 100 105 42)) 'trace interval'
$f=Join-Path $Temp 'new.csv'
[IO.File]::WriteAllText($f,"1,heartbeat,42"+[char]10)
Add-Type -TypeDefinition @'
public class FakeTrace {
 public static void Append(string path){
    System.Threading.ThreadPool.QueueUserWorkItem(_=>{
        System.Threading.Thread.Sleep(125);
        using(var file=new System.IO.FileStream(path,System.IO.FileMode.Append,System.IO.FileAccess.Write,System.IO.FileShare.ReadWrite))
        using(var w=new System.IO.StreamWriter(file))w.WriteLine(HubTick()+",heartbeat,42");
    });
 }
 [System.Runtime.InteropServices.DllImport("kernel32.dll",EntryPoint="GetTickCount64")]static extern ulong HubTick();
}
'@
[FakeTrace]::Append($f)
$o=Measure-HubTrace $f 42 650
Assert-Step ($o.Active -and $o.Offset -gt 0 -and $o.End -gt $o.Offset) 'fresh trace'
"PASS trace growth $($o|ConvertTo-Json -Compress)"
foreach($case in 'both','missing-display','missing-music','two-displays','two-helpers','duplicate','restarted','same-pid','path','hash','unreadable','board','display','hid','gap','incomplete'){
    $expect=@{HubDisplay=@{Id=1;Path='test\HubDisplay.exe';Hash='A';Start=10};HubMusic=@{Id=2;Path='test\HubMusic.exe';Hash='B';Start=20}}
    $a=[pscustomobject]$expect.HubDisplay.Clone();$a|Add-Member NoteProperty ProcessName HubDisplay
    $b=[pscustomobject]$expect.HubMusic.Clone();$b|Add-Member NoteProperty ProcessName HubMusic
    $row=@{stats=@($a,$b);tick=5100;boardPnP=0;board=@{configured=1;theme_version='2.25.0-hslo';suspended=0;generation=1
        active=0;stream=1;usb_B=960000;dropped=0;gaps=0;xruns=0;read_errors=0;fifo_overflow=0}
        hidResult=0;pathResult=0;paths='tick=1 hubPaths=1 ';trace=@{Identity='fixture';Offset=0;End=100}
        perf=@{schema=1;running=1;session=1;seq=5;at_us=5000000;age_us=100;window_us=1000000
            counters=@{submitted=10;usb_bytes=200000;present_requests=10}}}
    switch($case){
        'missing-display' {$row.stats=@($b)}
        'missing-music' {$row.stats=@($a)}
        'two-displays' {$row.stats=@($a,$a)}
        'two-helpers' {$row.stats=@($b,$b)}
        duplicate {$row.stats+=@($b)}
        restarted {$a.Id=9;$a.Hash='C'}
        'same-pid' {$b.Start++}
        path {$b.Path='wrong'}
        hash {$a.Hash='other'}
        unreadable {$b.Hash=$null}
        board {$row.boardPnP=1}
        display {$row.paths='hubPaths=0 '}
        hid {$row.hidResult=3}
        gap {$row.tick=9000}
        incomplete {$row.perf=$null}
    }
    $reasons=@(Test-HubSample $row $expect 100)
    Assert-Step (($case -eq 'both') -eq (!$reasons.Count)) "monitor $case"
    if($case -eq 'restarted'){Assert-Step ($reasons.Count -eq 2) 'replacement hash'}
    "PASS monitor=$case reasons=$($reasons -join '/')"
}
