# Shared by offline adversarial samples and the isolated-system recorder.
function Test-HubSample($Row,$Expected,[long]$PreviousTick){
    foreach($name in $Expected.Keys){
        $known=$Expected[$name]
        $found=@($Row.stats | Where-Object ProcessName -EQ $name)
        if(!$found.Count){"$name missing";continue}
        if($found.Count -ne 1){"$name duplicate";continue}
        $item=$found[0]
        if(!$item.Id -or $item.Id -ne $known.Id -or !$item.Start -or $item.Start -ne $known.Start){"$name restarted"}
        if(!$item.Path -or $item.Path -ne $known.Path){"$name path"}
        if(!$item.Hash -or $item.Hash -ne $known.Hash){"$name hash"}
    }
    if($Row.boardPnP -ne 0 -or $Row.board.configured -ne 1){"device absent"}
    if($Row.hidResult -ne 0){"HID missing"}
    if($Row.pathResult -ne 0 -or !($Row.paths -match '\bhubPaths=1\b')){"display absent"}
    if(!$Row.tick -or ($PreviousTick -and (($Row.tick-$PreviousTick) -gt 7500 -or $Row.tick -le $PreviousTick))){"sampling interrupted"}
    if(!$Row.perf.counters -or !$Row.board.theme_version){"incomplete UART"}
    if($Row.board.theme_version -notin '2.25.0-hslo','2.25.0-fs'){'firmware identity'}
    foreach($section in 'board','perf','counters'){
        $inputRow=$Row.$section
        if($section -eq 'board'){$fields='configured suspended generation active stream usb_B dropped gaps xruns read_errors fifo_overflow'}
        if($section -eq 'perf'){$fields='schema running session seq at_us window_us age_us'}
        if($section -eq 'counters'){$inputRow=$Row.perf.counters;$fields='usb_bytes present_requests submitted'}
        foreach($key in $fields.Split(' ')){
            $n=$inputRow.$key
            if(($n -isnot [int] -and $n -isnot [long]) -or $n -lt 0){"missing or invalid $section.$key"}
        }
    }
    if(!$Row.trace.Identity -or $null -eq $Row.trace.Offset -or $null -eq $Row.trace.End){'missing trace cursor'}
}
function Get-HubProcesses {
    # Enumerate again on each sample. A replacement remains a failure even with the right hash.
    foreach($p in (Get-Process -Name HubDisplay,HubMusic -ErrorAction SilentlyContinue)){
        $info=$p|Select-Object ProcessName,Id,Path,CPU,WorkingSet64,PrivateMemorySize64,Handles
        $start=$hash=$null
        try{
            $start=$p.StartTime.ToUniversalTime().Ticks
            $hash=(Get-FileHash -LiteralPath $info.Path -ErrorAction Stop).Hash
            if($p.HasExited){$start=$null}
        }catch{$hash=$null}
        $info|Add-Member NoteProperty Start $start
        $info|Add-Member NoteProperty Hash $hash
        $info
    }
}

function ConvertFrom-HubUart([string]$Command,[string]$text){
    if($Command -eq 'perf'){
        if($text -match 'PERF (\{[^\r\n]+\})'){return ($Matches[1]|ConvertFrom-Json)}
        throw 'Missing complete PERF sample'
    }
    if($text -notmatch 'theme_version=2\.25\.0-(hslo|fs)'){throw 'Check boot identity and raw UART integrity'}
    $row=@{}
    foreach($key in 'theme_version','active','home','rotate','touch_rotate','configured','generation','suspended','stream','sid','gen','song','ms','jpg','lines','flags','invalid','usb_B','xruns','dropped','gaps','gap_fill','read_errors','fifo_overflow','mute','db256','completed','failed','bridge'){
        if($text -match ("\b"+$key+"=([\w.-]+)")){
            if($key -eq 'theme_version'){$row[$key]=$Matches[1]}
            elseif($Matches[1] -match '^-?[0-9]+$'){$row[$key]=[long]$Matches[0]}
        }
    }
    return $row
}
