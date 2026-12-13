# Local files and archived text only. No serial port, PnP or Trace from the logged-in session.
param([Parameter(Mandatory)][string]$Lab,[Parameter(Mandatory)][string]$Temp,
      [Parameter(Mandatory)][string]$Archive)
$ErrorActionPreference='Stop'
. "$Lab\Kit.ps1"
. "$PSScriptRoot\Monitor.ps1"
function Assert-Trace($ok,$label){
    if(!$ok){throw $label}
    "PASS trace=$label"
}
$log=Join-Path $Temp 'private.csv'
$copy=Join-Path $Temp 'consumed.csv'
[IO.File]::WriteAllText($log,'5,heart')
$begin=Read-HubTraceChunk $log
[IO.File]::AppendAllText($log,"beat,7"+[char]10+"100,heartbeat,")
$a=Read-HubTraceChunk $log $begin $copy
Assert-Trace (!$a.Text -and $a.Ignored -eq 7 -and $a.End -lt $a.Seen) 'partial-preflight'
[IO.File]::AppendAllText($log,"7"+[char]13)
$b=Read-HubTraceChunk $log $a $copy
Assert-Trace (!$b.Text -and $b.End -eq $a.End) 'wait-LF'
[IO.File]::AppendAllText($log,([char]10).ToString()+"110,heartbeat,7"+[char]10)
$c=Read-HubTraceChunk $log $b $copy
Assert-Trace ($c.Text.Split([char]10).Count -eq 3 -and $c.End -eq (Get-Item $log).Length) 'split-complete'
$d=Read-HubTraceChunk $log $c $copy
Assert-Trace (!$d.Text -and $d.End -eq $c.End) 'no-double-count'
Add-Type -TypeDefinition @'
public class TraceAppend {
    public static System.Threading.Tasks.Task Start(string path){
        return System.Threading.Tasks.Task.Factory.StartNew(()=>{
            using(var file=new System.IO.FileStream(path,System.IO.FileMode.Append,System.IO.FileAccess.Write,System.IO.FileShare.ReadWrite)){
                for(int i=0;i<60;i++){
                    foreach(var s in new string[]{(200+i)+",heart","beat,7\r\n"}){
                        var bytes=System.Text.Encoding.ASCII.GetBytes(s);
                        file.Write(bytes,0,bytes.Length);file.Flush();System.Threading.Thread.Sleep(2);
                    }
                }
            }
        });
    }
}
'@
$task=[TraceAppend]::Start($log)
$reads=0
do{
    $d=Read-HubTraceChunk $log $d $copy
    $reads++
    Start-Sleep -Milliseconds 5
}while(!$task.IsCompleted)
$task.Wait()
$d=Read-HubTraceChunk $log $d $copy
Assert-Trace ($reads -gt 1 -and [IO.File]::ReadAllText($log).Substring($begin.End) -ceq [IO.File]::ReadAllText($copy)) "concurrent-append reads=$reads"
foreach($case in 'locked','truncated','changed','replaced'){
    $cursor=Read-HubTraceChunk $log
    $lock=$null
    switch($case){
        locked {$lock=[IO.File]::Open($log,'Open','ReadWrite','None')}
        truncated {[IO.File]::WriteAllText($log,"short")}
        changed {[IO.File]::WriteAllText($log,"other")}
        replaced {
            $other=Join-Path $Temp 'second.csv'
            [IO.File]::WriteAllText($other,"other")
            [IO.File]::Replace($other,$log,(Join-Path $Temp 'old.csv'))
        }
    }
    $err=''
    try{$null=Read-HubTraceChunk $log $cursor}catch{$err=$_.Exception.Message}finally{if($lock){$lock.Dispose()}}
    $why=@{locked='.';truncated='truncated';changed='overwritten';replaced='replaced'}
    Assert-Trace ($err -match $why[$case]) "$case $err"
}
$serial=[IO.File]::ReadAllText((Join-Path $Archive 'serial.log'))
$records=[IO.File]::ReadAllLines((Join-Path $Archive 'load.jsonl'))
$parts=@($serial -split '(?m)^# [^\r\n]+ usb_display (?:status|perf)\r?\n')
if($parts.Count -ne 1+2*$records.Count){throw 'UART framing'}
for($i=0;$i -lt $records.Count;$i++){
    $status=ConvertFrom-HubUart 'status' $parts[1+2*$i]
    $perf=ConvertFrom-HubUart 'perf' $parts[2+2*$i]
    $raw=$records[$i]|ConvertFrom-Json
    if($status.usb_B -isnot [long] -or $status.generation -isnot [long]){throw 'typed CSV fields'}
    foreach($k in 'theme_version','generation','configured','suspended','active','stream','usb_B','dropped','gaps','xruns','read_errors','fifo_overflow'){
        if($null -eq $status[$k] -or $status[$k] -ne $raw.board.$k){throw "status $i $k"}
    }
    if($perf.seq -ne $raw.perf.seq -or $perf.at_us -ne $raw.perf.at_us){throw "PERF $i"}
}
Assert-Trace ($records.Count -eq 370) 'historical-UART-370'
