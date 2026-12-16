param([switch]$Rehearse)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\Store.ps1"
. "$PSScriptRoot\Kit.ps1"
Write-Host 'THE HUB  ·  Windows 副屏实验包 1.0.16' -ForegroundColor Cyan
Write-Host '安装会为独立测试机添加 ROOT 显示适配器，并为当前用户复制、设置登录启动和启动 HubDisplay。'
Write-Host '卸载会停止本用户发送端并移除上述组件。仅设备步骤需要系统授权。不会更改桌面布局或 USB 绑定。'
$trusted=Test-Path -LiteralPath "$PSScriptRoot\Signed.json"
$null=Assert-HubKit -Signed:$trusted
if($Rehearse){& "$PSScriptRoot\Demo.ps1";exit 0}
if($trusted){Write-Host '已验证实验签名副本。请核实独立机授权及还原点。'}
else{Write-Host '未签名原包，校验通过。只允许离线演练与诊断。' -ForegroundColor Yellow}
while($true){
    Write-Host '  1  离线演练    2  只读诊断    0  退出'
    if($trusted){Write-Host '  3  安装或重试    4  卸载或重试    5  安装并检查跟踪（保留已有启动配置）'}
    $choice=Read-Host '选择操作，直接回车退出'
    if(!$choice -or $choice -eq '0'){break}
    try{
        if($choice -eq '1'){& "$PSScriptRoot\Demo.ps1";continue}
        if($choice -eq '2'){& "$PSScriptRoot\Setup.ps1" -Operation Status;continue}
        if(!$trusted -or $choice -notin '3','4','5'){Write-Warning '不可用的选项';continue}
        $op=if($choice -eq '4'){'Remove'}else{'Install'}
        Write-Host "操作 $op。仅限已授权、有干净还原点的独立系统，禁止用于日用机。"
        if((Read-Host '确认符合隔离条件并执行此操作？输入 YES 确认') -cne 'YES'){continue}
        & "$PSScriptRoot\Setup.ps1" -Operation $op -Confirmed -IsolatedLab -Trace:($choice -eq '5')
        if($LASTEXITCODE -eq 20){Write-Warning '请先选 4，用同一用户和原签名副本核清旧回执，再选 3 或 5。'}
        elseif($LASTEXITCODE -in 21,22){Write-Warning '保留原签名副本和日志，核实权限后重选 4。'}
        elseif($LASTEXITCODE -eq 12){Write-Warning '已安装，当前跟踪或登录配置未达到采集要求。请按上方提示恢复。'}
        elseif($LASTEXITCODE){Write-Warning "操作未完成，返回码 $LASTEXITCODE"}
        elseif($op -eq 'Install'){Write-Host '首次显示时按需选择扩展、方向与触摸校准。'}
    }catch{Write-Warning $_.Exception.Message;Write-Host '保留此副本，检查诊断及 README 后重新选择操作。'}
}
exit 0
