# No OS calls here. Live and offline adapters implement the same operations.
function Get-HubStateText([int]$Code) {
    switch($Code){
        {$_ -in 100,101} {'等待设备或适配器握手';break}
        {$_ -in 102,104,106,107} {'等待系统启用显示，请检查显示设置中的扩展、方向和位置';break}
        {$_ -in 108,110,111} {'等待交换链或首帧，超时会让出 USB';break}
        112 {'收到有效桌面帧，正在写入 USB';break}
        {$_ -in 113,114,115} {'收到有效桌面帧，已写入 USB。请在面板核对画面';break}
        116 {'音乐页，视频暂停。可从板端返回投屏';break}
        118 {'等待设备重连，请检查线缆、AUTO 和接口占用';break}
        117 {'已暂停，保留原有控制台选择';break}
        default {throw "发送端状态异常 ($Code)，检查托盘、驱动和 USB 后重试"}
    }
}
function Test-HubHeartbeat([string]$Lines,[long]$Begin,[long]$End,[int]$SenderId){
    foreach($line in $Lines.Split([char]10)){
        if($line.TrimEnd([char]13) -match '\A([0-9]+),heartbeat,([0-9]+)\z' -and
           [long]$Matches[2] -eq $SenderId -and [long]$Matches[1] -ge $Begin -and [long]$Matches[1] -le $End){return $true}
    }
    return $false
}
function Get-HubTraceFeedback($Observation,[bool]$Login){
    $next=if($Login){'已配置，登录后须复查文件增长'}else{'未启用，保留原有启动配置'}
    $now=if($Observation.Active){'已验证本进程新增记录'}else{"未验证。$($Observation.Reason)"}
    $message="当前会话跟踪 $now。下次登录跟踪 $next。"
    if(!$Observation.Active -or !$Login){
        $message+='先核对日志目录权限、空间和启动参数。需要持续跟踪时，在独立机用原签名副本卸载后重装选 5。'
    }
    return $message
}
function Invoke-HubPlan([string]$Action,[scriptblock]$Adapter,[bool]$Authorized,[bool]$WithTrace=$false) {
    if($Action -notin 'Install','Remove'){throw 'Invalid action'}
    $s=& $Adapter Inspect
    if(!$s.Environment){throw '请在独立 Windows 11 x64 上使用普通登录用户'}
    if(!$s.Complete){throw '包不完整，请从原包恢复'}
    if(!$s.Trusted){throw '未签名或不受信任，仅可诊断和演练'}
    if(!$s.Owned -or $s.Running -gt 1){throw '身份或启动配置冲突，请检查原安装'}
    if($Action -eq 'Install'){
        if($s.Pending){throw '存在未完成卸载，请先使用原签名副本重试卸载'}
        if($s.Boards -gt 1 -or ($s.Boards -and !$s.Identity)){throw '目标歧义或序列号不符，请只接入 ad100'}
        if(!$s.Boards -and !$s.Ready){throw '等待设备，请接入 ad100 后重试'}
        if($s.Boards -and !$s.Binding){throw 'MI_00 WinUSB / HID / UAC 绑定缺失，请保留 Bare 记录'}
    }
    if(!$Authorized){throw '尚未确认隔离环境与操作'}
    if($Action -eq 'Install'){
        if($s.Boards -and !$s.Running){
            $rc=& $Adapter Open
            if($rc -ne 0){throw "设备实开失败 ($rc)，检查接口 GUID、AUTO 和独占占用"}
        }
        if(!$s.Ready){
            $rc=& $Adapter Device Install
            if($rc -eq 20){Write-Warning '旧回执未核清，未新增绑定。请用同一用户和原签名副本先执行 Remove，再 Install。'}
            elseif($rc -and $rc -notin 1223,3010){Write-Warning '检查原签名副本、回执、节点与仓库。身份冲突时保存日志并还原独立机快照，切勿强删。'}
            if($rc){return $rc}
            if(!(& $Adapter Inspect).Ready){throw '设备安装后身份或状态未通过'}
        }
        if(!$s.File){& $Adapter Copy}
        if(!$s.Startup){& $Adapter Register $WithTrace}
        if(!$s.Running){& $Adapter Start}
        $end=& $Adapter Inspect
        if(!$end.Ready -or !$end.Owned -or $end.Pending -or !$end.File -or !$end.Startup -or $end.Running -ne 1){
            throw '当前用户部署未完成，请用同一副本重试'
        }
        $code=& $Adapter State
        Write-Host "组件已安装。$(Get-HubStateText $code)"
        if($WithTrace){
            $observation=& $Adapter Trace
            Write-Host (Get-HubTraceFeedback $observation $end.LoginTrace)
            if(!$observation.Active -or !$end.LoginTrace){return 12}
        }
        return 0
    }
    # Leave the existing process and its pause handle intact until authorization.
    $rc=& $Adapter Device Remove
    if($rc -eq 1223){return $rc}
    if($rc -eq 25){Write-Warning '3010 安装重启尚未完成，保留会话。请重启独立机。';return 3010}
    if($rc -and $rc -notin 3010,21 -and !(& $Adapter Partial)){
        Write-Warning "设备步骤 $rc，未确认拆除。保留会话，核实原签名副本和身份冲突，必要时还原独立机快照。"
        return $rc
    }
    $issues=@()
    if($rc -eq 3010){$issues+='3010 需要重启独立机'}
    elseif($rc){$issues+="设备拆除或回执收尾未完成 ($rc)"}
    # Each operation has its own identity check and failure boundary.
    if($s.Running){
        try{& $Adapter Stop $s.Sender;Write-Host 'Stop OK'}
        catch{$issues+="Stop $($_.Exception.Message)"}
    }else{Write-Host 'Stop absent'}
    if($s.Startup){
        try{& $Adapter Unregister $s.RunValue;Write-Host 'Run OK'}
        catch{$issues+="Run $($_.Exception.Message)"}
    }else{Write-Host 'Run absent'}
    if(!$issues.Count){
        try{& $Adapter Clean;Write-Host 'Clean OK'}
        catch{$issues+="Clean $($_.Exception.Message)"}
    }else{Write-Host 'Clean deferred'}
    try{
        $end=& $Adapter Inspect
        if(!$end.Owned -or $end.Node -or $end.Receipt -or $end.Pending -or $end.File -or $end.Startup -or $end.Running){
            $issues+="复查 Owned=$($end.Owned) Node=$($end.Node) Installed=$($end.Receipt) Pending=$($end.Pending) File=$($end.File) Run=$($end.Startup) Running=$($end.Running)"
        }else{Write-Host 'Inspect clear'}
    }catch{$issues+="Inspect $($_.Exception.Message)"}
    if($issues.Count){
        Write-Warning (($issues -join ' / ')+'。保留文件和日志，检查进程、登录启动项权限及待办，用同一用户和原签名副本重试 Remove。')
        if($rc){return $rc}
        return 22
    }
    Write-Host '已验证专用节点、包、本用户启动项、进程及程序清除。'
    return 0
}
