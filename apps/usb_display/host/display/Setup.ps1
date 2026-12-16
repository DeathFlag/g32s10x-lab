param([Parameter(Mandatory)][ValidateSet('Install','Remove','Status','Console','Resume')][string]$Operation,
      [switch]$IsolatedLab,[switch]$Trace,[switch]$Confirmed)
$ErrorActionPreference='Stop'
$root=Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) 'THE HUB\Display6'
$target=Join-Path $root 'HubDisplay.exe'
$run='HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$name='THE HUB Display 6'
$quoted='"'+$target+'"'
$traceArgs='--log "'+(Join-Path (Split-Path $root) 'Display6.csv')+'"'
$traced="$quoted $traceArgs"
function Invoke-HubSender([string]$Option) {
    if(!(Test-Path -LiteralPath $target)){throw 'Display component is not installed for this account.'}
    $p=Start-Process -WindowStyle Hidden -FilePath $target -ArgumentList $Option -Wait -PassThru
    if($p.ExitCode -ne 0){throw "Sender unavailable. Exit code $($p.ExitCode)"}
}
. "$PSScriptRoot\Plan.ps1"
. "$PSScriptRoot\Store.ps1"
. "$PSScriptRoot\Kit.ps1"
function Get-HubRun {
    if(Test-Path -LiteralPath $run){
        $key=Get-Item -LiteralPath $run
        $value=$key.GetValue($name,$null,[Microsoft.Win32.RegistryValueOptions]::DoNotExpandEnvironmentNames)
        if($null -ne $value -and $key.GetValueKind($name) -ne 'String'){throw 'Unknown Run value type'}
        return $value
    }
}
function Get-HubProcess {
    $list=Get-CimInstance -ClassName Win32_Process -Filter "Name='HubDisplay.exe'" -ErrorAction Stop
    foreach($item in $list){
        if(!$item.ExecutablePath -or $item.ExecutablePath -ne $target -or $item.SessionId -ne [Diagnostics.Process]::GetCurrentProcess().SessionId){
            throw 'Unverified sender process. Close the other display session first.'
        }
        $owner=Invoke-CimMethod -InputObject $item -MethodName GetOwnerSid -ErrorAction Stop
        $p=Get-Process -Id $item.ProcessId -ErrorAction Stop
        if($owner.ReturnValue -ne 0 -or $owner.Sid -ne [Security.Principal.WindowsIdentity]::GetCurrent().User.Value -or
           $p.Path -ne $target -or $p.HasExited -or
           [Math]::Abs(($p.StartTime.ToUniversalTime()-$item.CreationDate.ToUniversalTime()).TotalMilliseconds) -gt 1){
            throw 'Sender identity changed'
        }
        $p
    }
}
function Assert-HubFiles {
    foreach($item in (Split-Path $root),$root,$target){
        if((Test-Path -LiteralPath $item) -and ((Get-Item -LiteralPath $item -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)){
            throw "Unexpected link $item"
        }
    }
    if((Test-Path -LiteralPath $target) -and
       (Get-FileHash -LiteralPath $target).Hash -ne (Get-FileHash -LiteralPath "$PSScriptRoot\HubDisplay.exe").Hash){
        throw 'Unrecognized sender. Use its own kit.'
    }
}
function Get-HubBoardInfo {
    $all=@(Get-PnpDevice -PresentOnly -ErrorAction Stop)
    if(!$all.Count){throw 'Empty PnP inventory'}
    $boards=@($all|Where-Object InstanceId -Like 'USB\VID_A108&PID_AD13\*')
    $ok=$boards.Count -eq 1 -and $boards[0].InstanceId -eq 'USB\VID_A108&PID_AD13\AD100'
    $bound=$ok
    if($ok){
        foreach($mi in '00','01','02','04'){
            $part=@($all|Where-Object InstanceId -Like "USB\VID_A108&PID_AD13&MI_$mi\*")
            $svc=if($mi -eq '00'){'WinUSB'}elseif($mi -eq '02'){'usbaudio'}else{'HidUsb'}
            if($part.Count -ne 1 -or $part[0].Status -ne 'OK'){$bound=$false;continue}
            $props=Get-PnpDeviceProperty -InstanceId $part[0].InstanceId -KeyName DEVPKEY_Device_Parent,DEVPKEY_Device_Service
            if(($props|Where-Object KeyName -EQ DEVPKEY_Device_Service).Data -ne $svc -or
               ($props|Where-Object KeyName -EQ DEVPKEY_Device_Parent).Data -ne $boards[0].InstanceId){$bound=$false}
        }
    }
    return @{Count=$boards.Count;Identity=$ok;Binding=$bound}
}
function Get-HubInspection {
    $board=Get-HubBoardInfo
    $n=Get-HubNode
    $current=Get-HubRun
    $pending=Read-HubPending
    Assert-HubFiles
    $ready=$false
    if($signed -and $pending){
        foreach($member in $members){
            if($pending.Hashes.$member -ne $hashes[$member]){throw 'Pending belongs to a different signed copy'}
        }
    }
    if($signed -and !$pending -and $Operation -ne 'Remove'){$ready=Test-HubReady $hashes $n}
    if($n.Inf -and (Get-HubPublishedHash $n.Inf) -ne $hashes['HubIdd.inf']){throw 'ROOT binding belongs to another package'}
    $active=@(Get-HubProcess)
    $sender=if($active.Count -eq 1){Get-HubSenderKey $active[0]}
    return [pscustomobject]@{Sender=$sender;RunValue=$current;Environment=$ordinary;Complete=$true;Trusted=$signed;Node=[bool]$n
        Receipt=[bool](Get-HubReceipt);LoginTrace=($current -eq $traced)
        Pending=[bool]$pending;Ready=$ready;Boards=$board.Count;Identity=$board.Identity;Binding=$board.Binding
        Owned=($null -eq $current -or $current -in @($quoted,$traced));Startup=[bool]$current
        File=(Test-Path -LiteralPath $target);Running=$active.Count}
}
function Start-HubUser {
    Assert-HubFiles
    $argsUser=@{FilePath=$target;WindowStyle='Hidden';PassThru=$true}
    if((Get-HubRun) -eq $traced){$argsUser.ArgumentList=$traceArgs}
    $p=Start-Process @argsUser
    Start-Sleep -Seconds 2
    if($p.HasExited){throw "Sender exited $($p.ExitCode). Retry after checking the tray."}
}
function Test-HubPartial {
    $record=Read-HubPending
    if(!$record){return $false}
    foreach($member in $members){
        if($record.Hashes.$member -ne $hashes[$member]){throw 'Pending identity changed'}
    }
    return $record.Instance -eq $device -and $record.Version -eq '1.0.16.0' -and
        $record.Provider -eq $driverProvider -and $record.Original -eq 'HubIdd.inf' -and
        (Test-HubRemovalStep $record.Step)
}
function Get-HubSenderKey($Process){
    return "$($Process.Id)/$($Process.StartTime.ToUniversalTime().Ticks)/$($Process.Path)"
}
function Stop-HubUser($Expected){
    Assert-HubFiles
    $active=@(Get-HubProcess)
    if(!$active.Count){return}
    if($active.Count -ne 1 -or !$Expected -or (Get-HubSenderKey $active[0]) -ne $Expected){throw 'Sender replaced'}
    Invoke-HubSender '--exit'
    $active | Wait-Process -Timeout 12 -ErrorAction Stop
    if(Get-HubProcess){throw 'Sender still active'}
}
function Unregister-HubUser($Expected){
    $actual=Get-HubRun
    if($null -eq $actual){return}
    if($actual -notin @($quoted,$traced) -or $actual -cne $Expected){throw 'Run item changed'}
    Remove-ItemProperty -LiteralPath $run -Name $name -ErrorAction Stop
    if($null -ne (Get-HubRun)){throw 'Run item remains'}
}
function Clear-HubUser {
    Assert-HubFiles
    if((Get-HubProcess) -or $null -ne (Get-HubRun)){throw 'Sender or Run still present'}
    if(Test-Path -LiteralPath $target){Remove-Item -LiteralPath $target}
    if((Test-Path -LiteralPath $root) -and !(Get-ChildItem -LiteralPath $root -Force)){Remove-Item -LiteralPath $root}
}
$live={
    param($Step,$Value)
    switch($Step){
        Inspect {Get-HubInspection}
        Open {
            $p=Start-Process -FilePath "$PSScriptRoot\HubDisplay.exe" -ArgumentList '--check-usb' -WindowStyle Hidden -Wait -PassThru
            return $p.ExitCode
        }
        Device {
            try{
                $flags='-NoProfile -NonInteractive -File "'+(Join-Path $PSScriptRoot 'Device.ps1')+'" -Operation '+$Value+' -IsolatedLab'
                $p=Start-Process -FilePath "$env:windir\System32\WindowsPowerShell\v1.0\powershell.exe" -ArgumentList $flags -Verb RunAs -WindowStyle Hidden -Wait -PassThru
                return $p.ExitCode
            }catch{
                if($_.Exception.NativeErrorCode -eq 1223 -or $_.Exception.InnerException.NativeErrorCode -eq 1223){return 1223}
                throw "请求授权失败，未请求重启发送端。$($_.Exception.Message)"
            }
        }
        Partial {return Test-HubPartial}
        Trace {
            $sender=@(Get-HubProcess)
            if($sender.Count -ne 1){throw 'Sender changed while checking trace'}
            $cmd=(Get-CimInstance Win32_Process -Filter "ProcessId=$($sender[0].Id)").CommandLine
            if(!$cmd -or $cmd.IndexOf($traceArgs,[StringComparison]::OrdinalIgnoreCase) -lt 0){
                return @{Active=$false;Reason='当前进程未指定本日志或参数无法核实'}
            }
            return Measure-HubTrace (Join-Path (Split-Path $root) 'Display6.csv') $sender[0].Id
        }
        Stop {Stop-HubUser $Value}
        Copy {
            Assert-HubFiles
            New-Item -ItemType Directory -Path $root -Force|Out-Null
            $stage=Join-Path $root ([guid]::NewGuid().ToString('N')+'.tmp')
            try{
                Copy-Item -LiteralPath "$PSScriptRoot\HubDisplay.exe" -Destination $stage
                if((Get-FileHash -LiteralPath $stage).Hash -ne (Get-FileHash -LiteralPath "$PSScriptRoot\HubDisplay.exe").Hash){throw 'Copy failed'}
                [IO.File]::Move($stage,$target)
            }finally{if(Test-Path -LiteralPath $stage){Remove-Item -LiteralPath $stage}}
        }
        Register {
            if($null -ne (Get-HubRun)){throw 'Run item changed'}
            if(!(Test-Path -LiteralPath $run)){New-Item -Path $run -Force|Out-Null}
            $startup=if($Value){$traced}else{$quoted}
            New-ItemProperty -LiteralPath $run -Name $name -Value $startup -PropertyType String|Out-Null
            if((Get-HubRun) -ne $startup){throw 'Run verification failed'}
        }
        Unregister {Unregister-HubUser $Value}
        Start {Start-HubUser}
        State {
            $sender=Get-HubProcess
            $p=Start-Process -FilePath "$PSScriptRoot\HubDisplay.exe" -ArgumentList "--state $($sender.Id)" -WindowStyle Hidden -Wait -PassThru
            return $p.ExitCode
        }
        Clean {Clear-HubUser}
        default {throw "Unknown step $Step"}
    }
}
$signed=Test-Path -LiteralPath "$PSScriptRoot\Signed.json"
$hashes=Assert-HubKit -Signed:$signed
$ordinary=[Environment]::UserInteractive -and (Get-CimInstance Win32_OperatingSystem).ProductType -eq 1 -and !([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
if($Operation -eq 'Status'){
    $info=Get-HubInspection
    $info|Format-List
    if($info.Running -eq 1 -and $signed -and $ordinary){Get-HubStateText (& $live State)}
    return
}
if(!$signed){throw '未签名原包仅可诊断和演练'}
if(!$ordinary){throw '请在独立 Windows 11 x64 上使用普通登录用户'}
if($Operation -eq 'Console'){Assert-HubFiles;Invoke-HubSender '--console';return}
if($Operation -eq 'Resume'){Assert-HubFiles;Invoke-HubSender '--resume';return}
if(!$IsolatedLab -or !$Confirmed){throw '只允许已确认的隔离系统。请使用 First-Run.cmd'}
$gate=New-Object Threading.Mutex($false,'Local\TheHubDisplay6UserSetup')
try{
    try{$held=$gate.WaitOne(0)}catch [Threading.AbandonedMutexException]{$held=$true}
    if(!$held){throw 'Another setup is active'}
    $rc=Invoke-HubPlan $Operation $live $true $Trace.IsPresent
    if($rc -eq 20){Write-Warning '旧回执未核清。请用原用户和原签名副本先 Remove 后 Install。'}
    elseif($rc -in 21,22){Write-Warning '卸载未完成，保留副本并重试 Remove。'}
    elseif($rc -eq 3010){Write-Warning '仅重启隔离系统，使用同一用户和签名副本重试原操作'}
    elseif($rc -eq 12){Write-Warning '跟踪未就绪，不能开始长测'}
    elseif($rc -eq 1223){Write-Warning '授权已取消，可重新选择操作'}
    elseif($rc){Write-Warning "设备步骤失败 ($rc)，保留签名副本，检查 SetupAPI、引用及 Pending 后重试"}
    exit $rc
}finally{
    if($held){$gate.ReleaseMutex()}
    $gate.Dispose()
}
