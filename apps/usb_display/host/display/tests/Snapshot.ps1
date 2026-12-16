# Synthetic checkpoints never create a real Before marker.
param([Parameter(Mandatory)][ValidateSet('Before','Bare','Installed','Detached','Reconnected','Removed','Reinstalled')][string]$Step,
      [Parameter(Mandatory)][string]$Results,[switch]$IsolatedLab,[switch]$Simulate)
$ErrorActionPreference='Stop'
if($Simulate -and $IsolatedLab){throw 'Select exactly one mode'}
if(!$IsolatedLab -and !$Simulate){throw 'Isolated system only'}
if($Simulate){$Results=Join-Path $Results 'SIMULATED'}
$probe=Join-Path $PSScriptRoot 'Probe.exe'
$folder=Join-Path $Results $Step
if(Test-Path -LiteralPath $folder){throw 'Choose an unused checkpoint'}
$marker=if($Simulate){'mock.ok'}else{'clean.ok'}
if($Step -ne 'Before' -and !(Test-Path "$Results\Before\$marker")){throw 'Establish clean Before checkpoint first'}
New-Item -ItemType Directory -Path $folder | Out-Null
if($Simulate){
    $installed=$Step -in 'Installed','Detached','Reconnected','Reinstalled'
    $connected=$Step -notin 'Before','Detached'
    $node=$proc=$present=$items=$old=$blocks=@()
    $run=$target=$installed
    $pending=$null
    $path='fixture'
    if($connected){$present=@('ad100')}
    if($installed){
        $node=@([pscustomobject]@{Status='OK'})
        $proc=@([pscustomobject]@{Path=$path})
    }
    $paths="hubPaths=$([int]($installed -and $connected)) privateInterface="
    if($installed){$paths+='\\synthetic'}
    if($Step -eq 'Bare'){
        foreach($mi in '00','01','02','04'){
            $service=if($mi -eq '00'){'WinUSB'}elseif($mi -eq '02'){'usbaudio'}else{'HidUsb'}
            $items+=[pscustomobject]@{Present=$true;InstanceId="USB\VID_A108&PID_AD13&MI_$mi\fixture";Status='OK';Service=$service}
        }
    }
    $paths|Set-Content "$folder\synthetic.txt"
    Write-Output "SIMULATED $Step $paths"
}else{
Get-Date -Format o | Set-Content "$folder\time.txt"
Get-CimInstance Win32_OperatingSystem | Select-Object Caption,Version,OSArchitecture,LastBootUpTime | ConvertTo-Json > "$folder\os.json"
$pattern='VID_A108&PID_AD13|ROOT\\THEHUBDISPLAY|HubIdd\.inf|G32 USB Audio'
$items=@(Get-PnpDevice | Where-Object { $_.InstanceId -match $pattern -or $_.FriendlyName -match $pattern -or $_.Class -in 'Monitor','Display','AudioEndpoint' })
$items | Select-Object InstanceId,Status,Problem,Class,FriendlyName,Present | ConvertTo-Json -Depth 4 > "$folder\devices.json"
foreach($dev in $items){
    Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName DEVPKEY_Device_Parent,DEVPKEY_Device_ContainerId,DEVPKEY_Device_CompatibleIds,DEVPKEY_Device_HardwareIds,DEVPKEY_Device_Service,DEVPKEY_Device_DriverInfPath -ErrorAction Stop |
        Select-Object InstanceId,KeyName,Data | ConvertTo-Json -Depth 6 -Compress >> "$folder\properties.jsonl"
}
$old=@(Get-ChildItem "$env:windir\INF" -Filter 'oem*.inf' | Select-String -Pattern $pattern |
    Select-Object Filename,LineNumber,Line)
@{matches=$old}|ConvertTo-Json -Depth 5 > "$folder\old-inf.json"
$api=Get-Item "$env:windir\INF\setupapi.dev.log"
$api.Length | Set-Content "$folder\offset.txt"
$offset=0
if($Step -ne 'Before'){$offset=[long](Get-Content "$Results\Before\offset.txt")}
if($offset -gt $api.Length){throw 'SetupAPI log rotated. Preserve previous log and repeat from clean snapshot.'}
$f=[IO.File]::Open($api.FullName,'Open','Read','ReadWrite')
try{
    $rd=New-Object IO.StreamReader($f,[Text.Encoding]::Default,$true)
    $null=$rd.Peek()
    $enc=$rd.CurrentEncoding
    $rd.DiscardBufferedData()
    $null=$f.Seek($offset,'Begin')
    $blocks=@($rd.ReadToEnd() -split '(?m)(?=^>>>  \[)' | Where-Object {$_ -match $pattern})
    if($blocks.Count){$blocks -split '\r?\n' | Where-Object {$_ -match $pattern -or $_ -match 'Section (start|end)|Exit status|oem\d+\.inf|winusb|input\.inf|wdma_usb|!!!'} | Set-Content "$folder\setupapi-target.log" -Encoding UTF8}
    "from=$offset to=$($f.Position) blocks=$($blocks.Count) encoding=$($enc.WebName)"|Set-Content "$folder\setupapi-range.txt"
}finally{$f.Dispose()}
$usb='{8237B03F-1FDB-44BD-8222-D1DB087A2428}'
$idd='{D0173EDD-A754-46C1-95CA-3F584AC06A91}'
foreach($id in $usb,$idd){pnputil.exe /enum-interfaces /class $id /enabled > "$folder\$id.txt";if($LASTEXITCODE){throw "Interface query $id failed"}}
$root='ROOT\THEHUBDISPLAY\0000'
$path=Join-Path $env:LOCALAPPDATA 'THE HUB\Display6\HubDisplay.exe'
$run=(Get-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run' -Name 'THE HUB Display 6' -ErrorAction SilentlyContinue).'THE HUB Display 6'
$proc=@(Get-Process -Name HubDisplay -ErrorAction SilentlyContinue|Select-Object Id,Path)
$receipt=(Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\THE HUB\Display6' -Name Installed -ErrorAction SilentlyContinue).Installed
$pending=(Get-ItemProperty -LiteralPath 'HKLM:\SOFTWARE\THE HUB\Display6' -Name Pending -ErrorAction SilentlyContinue).Pending
$node=@($items|Where-Object InstanceId -EQ $root)
$present=@($items|Where-Object {$_.InstanceId -eq 'USB\VID_A108&PID_AD13\AD100' -and $_.Present})
$target=Test-Path -LiteralPath $path
@{Run=[bool]$run;ProcessCount=$proc.Count;File=$target;Pending=$pending;Receipt=$receipt;RootCount=$node.Count;BoardCount=$present.Count}|ConvertTo-Json -Depth 4 > "$folder\installed.json"
foreach($action in 'paths','audio'){
    & $probe $action > "$folder\$action.log"
    if($LASTEXITCODE){throw "$action failed $LASTEXITCODE"}
}
$paths=Get-Content "$folder\paths.log" -Raw
}
$installed=$Step -in 'Installed','Detached','Reconnected','Reinstalled'
if(!$Simulate -and $receipt -and ($receipt|ConvertFrom-Json).Version -ne '1.0.16.0'){throw 'Receipt version mismatch'}
if(!$Simulate -and [bool]$receipt -ne $installed){throw 'Unexpected 1.0.16 receipt state'}
if($Step -eq 'Before'){
    if(($items|Where-Object {$_.InstanceId -match $pattern -or $_.FriendlyName -match $pattern}) -or
        $old.Count -or $blocks.Count -or $proc.Count -or $pending -or $target -or $run -or $paths -notmatch 'hubPaths=0 privateInterface=\s*$'){
        throw 'Not a clean guest. Restore an earlier snapshot.'
    }
    Get-Date -Format o | Set-Content "$folder\$marker"
}
if($Step -eq 'Bare'){
    if($pending -or $target -or $run -or $node.Count -or $paths -notmatch 'hubPaths=0 privateInterface=\s*$'){throw 'Not bare'}
    if(!$Simulate){
        if($proc.Count -or (Get-Process -Name HubMusic -ErrorAction SilentlyContinue)){throw 'Stop competing writer before exclusive probe'}
    foreach($action in 'usb','hid'){
        & $probe $action > "$folder\$action.log"
        if($LASTEXITCODE){throw "Bare $action failed $LASTEXITCODE. Preserve this run."}
    }
    }
    if($present.Count -ne 1){throw 'Check composite serial and passthrough'}
    foreach($mi in '00','01','02','04'){
        $d=@($items | Where-Object {$_.Present -and $_.InstanceId -like "USB\VID_A108&PID_AD13&MI_$mi\*"})
        $svc=if($mi -eq '00'){'WinUSB'}elseif($mi -eq '02'){'usbaudio'}else{'HidUsb'}
        if($d.Count -ne 1 -or $d[0].Service -ne $svc -or $d[0].Status -ne 'OK'){throw "Verify MI_$mi $svc"}
    }
}
if($installed){
    if($node.Count -ne 1 -or $node[0].Status -ne 'OK' -or $pending -or !$target -or !$run -or $proc.Count -ne 1 -or $proc[0].Path -ne $path -or $paths -notmatch 'privateInterface=\\\\'){throw 'Root, interface or current user installation check failed'}
    if(!$Simulate -and (Get-FileHash -LiteralPath $path).Hash -ne (Get-FileHash "$PSScriptRoot\..\Display-Lab\HubDisplay.exe").Hash){throw 'Unexpected sender'}
    if($Step -eq 'Detached'){
        if($present.Count -or $paths -notmatch 'hubPaths=0 '){throw 'USB or logical display remains'}
    }elseif($present.Count -ne 1 -or $paths -notmatch 'hubPaths=1 '){throw 'Expected one THE HUB display with board attached'}
}
if($Step -eq 'Removed' -and ($run -or $proc.Count -or $pending -or $target -or $node.Count -or
    ($old|Where-Object Line -match 'THEHUBDISPLAY|HubIdd') -or $paths -notmatch 'hubPaths=0 privateInterface=\s*$')){throw 'Removal incomplete'}
Write-Output "$Step checkpoint complete. Review topology and independent board/optical evidence."
