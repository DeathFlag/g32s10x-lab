param([Parameter(Mandatory)][string]$Output,[ValidateRange(1,7193)][int]$Seconds=90,
      [ValidatePattern('^COM[0-9]+$')][string]$Port,[switch]$Load,
      [ValidateSet('2.25.0-hslo','2.25.0-fs')][string]$Firmware='2.25.0-hslo',
      [string[]]$StaticRanges=@(),[switch]$IsolatedLab,[switch]$DryRun)
$ErrorActionPreference='Stop'
if(!$DryRun -and !$IsolatedLab){throw 'Only run inside a disposable guest'}
if($DryRun -and ($Load -or $Port -or $IsolatedLab)){throw 'DryRun does not create load'}
if($Load -and ($Seconds -lt 1800 -or !$Port)){throw 'Load needs >=1800 seconds and the verified UART'}
if(Test-Path -LiteralPath $Output){throw 'Use a new output directory'}
New-Item -ItemType Directory -Path $Output | Out-Null
if($DryRun){
    foreach($count in 0,1,0,1){
        @{kind='SIMULATED';boardPnP=(1-$count);paths="hubPaths=$count ";pathResult=0}|ConvertTo-Json -Compress|Add-Content "$Output\synthetic.jsonl"
    }
    Write-Output 'SIMULATED timeline only 0 1 0 1'
    return
}
. "$PSScriptRoot\Monitor.ps1"
. "$PSScriptRoot\..\Display-Lab\Plan.ps1"
. "$PSScriptRoot\..\Display-Lab\Kit.ps1"
$probe=Join-Path $PSScriptRoot 'Probe.exe'
$trace=Join-Path $env:LOCALAPPDATA 'THE HUB\Display6.csv'
Add-Type -TypeDefinition 'public class HubClock { [System.Runtime.InteropServices.DllImport("kernel32.dll")] public static extern ulong GetTickCount64(); [System.Runtime.InteropServices.DllImport("cfgmgr32.dll",CharSet=System.Runtime.InteropServices.CharSet.Unicode)] static extern int CM_Locate_DevNodeW(out uint id, string name, uint flags); public static int BoardResult(){uint id;return CM_Locate_DevNodeW(out id,@"USB\VID_A108&PID_AD13\AD100",0);} }'
function Read-HubBoard([string]$Command){
    $uart.Write("usb_display $Command"+[char]13)
    $text=''
    $start=[HubClock]::GetTickCount64()
    do {
        Start-Sleep -Milliseconds 30
        $text+=$uart.ReadExisting()
    }while($text.TrimEnd() -notlike '*/ $' -and [HubClock]::GetTickCount64()-$start -lt 3000)
    [IO.File]::AppendAllText("$Output\uart.log",("`n# $Command @ $start`n"+$text))
    return ConvertFrom-HubUart $Command $text
}
function Add-HubSample([string]$Kind){
    $tick=[HubClock]::GetTickCount64()
    $paths=@(& $probe paths)
    $pathResult=$LASTEXITCODE
    $stats=@(Get-HubProcesses)
    $row=[ordered]@{tick=$tick;utc=[DateTime]::UtcNow.ToString('o');kind=$Kind;boardPnP=[HubClock]::BoardResult();paths=$paths;pathResult=$pathResult;stats=$stats}
    if($uart){
        $row.board=Read-HubBoard 'status'
        $row.perf=Read-HubBoard 'perf'
    }
    if($Load){
        $row.hid=& $probe hid
        $row.hidResult=$LASTEXITCODE
        $row.run=$runId
        $row.index=$script:index
        $script:index++
        if($Kind -eq 'steady' -and !$script:steadyStart){$script:steadyStart=$tick}
        $row.scene='dynamic'
        foreach($range in $StaticRanges){
            $a,$b=$range.Split('-')
            $elapsed=$tick-$script:steadyStart
            if($Kind -eq 'steady' -and $elapsed -ge [long]$a -and $elapsed -lt [long]$b){$row.scene='static'}
        }
        if($row.board.active -eq 1){$row.scene='music'}
        $chunk=Read-HubTraceChunk $trace $script:cursor "$Output\display.csv"
        $chunk.Remove('Text')
        $script:cursor=$chunk
        $row.trace=$chunk
        $row.reasons=@(Test-HubSample $row $expected $script:previousTick)
        if($row.reasons.Count){$script:errors++}
        if($Kind -eq 'steady'){
            if(!$script:steadyStart){$script:steadyStart=$tick}
            $script:steadyEnd=$tick
        }
        $script:previousTick=$tick
    }
    $row.endTick=[HubClock]::GetTickCount64()
    $row | ConvertTo-Json -Compress -Depth 9 | Add-Content -LiteralPath "$Output\samples.jsonl" -Encoding UTF8
}
$uart=$null
$tone=$null
$errors=0
try{
    if($Port){
        $unit=@(Get-PnpDevice -Class Ports -PresentOnly|Where-Object {$_.InstanceId -eq 'USB\VID_1A86&PID_55D3\5CF7020601' -and $_.FriendlyName.EndsWith("($Port)")})
        if($unit.Count -ne 1){throw 'Wrong CH343 or port'}
        $uart=New-Object System.IO.Ports.SerialPort($Port,115200)
        $uart.DtrEnable=$false
        $uart.RtsEnable=$false
        $uart.ReadTimeout=1000
        $uart.WriteTimeout=1000
        $uart.Open()
        $uart.DiscardInBuffer()
    }
    if($Load){
        $expected=@{}
        $runId=[guid]::NewGuid().ToString('N')
        $script:index=0
        foreach($range in $StaticRanges){
            if($range -notmatch '^([0-9]+)-([0-9]+)$' -or [long]$Matches[2] -le [long]$Matches[1] -or [long]$Matches[2] -gt $Seconds*1000){throw 'Static ranges must be start-end ms within steady'}
        }
        $null=Get-Command python.exe -CommandType Application -ErrorAction Stop
        $script:steadyStart=$script:steadyEnd=0
        $script:previousTick=0
        $musicPath="$PSScriptRoot\..\HubMusic.exe"
        if(!(Test-Path -LiteralPath $musicPath)){$musicPath="$PSScriptRoot\..\HubDisplay\Music\HubMusic.exe"}
        Get-FileHash "$PSScriptRoot\..\Display-Lab\Driver\*","$PSScriptRoot\..\Display-Lab\*.exe",$musicPath,$probe | Export-Csv "$Output\versions.csv" -NoTypeInformation
        $initial=@(Get-HubProcesses)
        foreach($exe in 'HubDisplay','HubMusic'){
            $p=@($initial|Where-Object ProcessName -EQ $exe)
            $source=if($exe -eq 'HubDisplay'){"$PSScriptRoot\..\Display-Lab\HubDisplay.exe"}else{$musicPath}
            $installed=if($exe -eq 'HubDisplay'){Join-Path $env:LOCALAPPDATA 'THE HUB\Display6\HubDisplay.exe'}else{[IO.Path]::GetFullPath($source)}
            if($p.Count -ne 1 -or !$p[0].Start -or $p[0].Path -ne $installed -or $p[0].Hash -ne (Get-FileHash -LiteralPath $source).Hash){throw "Wrong count, path or hash for $exe"}
            $expected[$exe]=$p[0]
        }
        @{source='HubDisplay';run=$runId;expected=$expected;firmware=$Firmware;static=$StaticRanges}|ConvertTo-Json -Depth 5|Set-Content "$Output\run.json" -Encoding UTF8
        $fresh=Measure-HubTrace $trace $expected.HubDisplay.Id 3600 "$Output\display.csv"
        $script:cursor=$fresh
        $fresh|ConvertTo-Json|Set-Content "$Output\trace-check.json" -Encoding UTF8
        if(!$fresh.Active){throw "New sender trace required. $($fresh.Reason)"}
        & $probe audio > "$Output\before.log"
        if($LASTEXITCODE){throw 'Initial endpoint inventory failed'}
        Add-HubSample 'no-tone'
        Start-Sleep -Seconds 5
        Add-HubSample 'before-tone'
        $tone=Start-Process -WindowStyle Hidden -FilePath $probe -ArgumentList @('tone',($Seconds+7)) -PassThru -RedirectStandardOutput "$Output\tone.log"
        Start-Sleep -Seconds 1
        Add-HubSample 'warm'
        Start-Sleep -Seconds 3
        if($tone.HasExited){throw 'G32 directed tone failed'}
    }
    $clock=[Diagnostics.Stopwatch]::StartNew()
    $period=if($Load){5000}elseif($Port){1000}else{250}
    $due=0
    while($clock.Elapsed.TotalSeconds -lt $Seconds){
        Add-HubSample 'steady'
        $due+=$period
        $ms=[Math]::Min($Seconds*1000,$due)-$clock.ElapsedMilliseconds
        if($ms -gt 0){Start-Sleep -Milliseconds $ms}
    }
    if($Load){
        $left=$Seconds*1000-([long][HubClock]::GetTickCount64()-$script:steadyStart)
        if($left -gt 0){Start-Sleep -Milliseconds $left}
    }
    Add-HubSample 'steady'
    if($Load){
        if($script:steadyEnd-$script:steadyStart -lt 1800000){throw 'Insufficient continuous load'}
        if($tone.HasExited -or !$tone.WaitForExit(16000) -or $tone.ExitCode){throw 'Short or interrupted tone'}
        # Drain and tail are distinct intervals, outside steady.
        Add-HubSample 'stop'
        Start-Sleep -Seconds 2
        Add-HubSample 'drain'
        Start-Sleep -Seconds 3
        Add-HubSample 'tail'
        & $probe audio > "$Output\after.log"
        if($LASTEXITCODE){throw 'Final endpoint inventory failed'}
        if(Compare-Object (Get-Content "$Output\before.log") (Get-Content "$Output\after.log")){throw 'Check endpoint state'}
    }
    if($Load){
        Write-Host 'Acquisition finished. Checking complete evidence.'
        & python.exe -B -X utf8 "$PSScriptRoot\Analyze.py" $Output
        if($LASTEXITCODE){throw 'Continuous evidence rejected. See verdict and samples.'}
    }
    if($errors){throw "Review $errors missing path, HID or process samples"}
    Write-Host 'Recording finished. Check timing, counters, foreground choices and optical evidence separately.'
} catch {
    "Sampling aborted at $([DateTime]::UtcNow.ToString('o')) $($_.Exception.Message)"|Add-Content "$Output\errors.log"
    throw
} finally {
    if($uart){$uart.Close();$uart.Dispose()}
    if($tone -and !$tone.HasExited){$tone.Kill();$tone.WaitForExit()}
}
