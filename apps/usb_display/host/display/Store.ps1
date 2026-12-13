# State survives node removal, reboot and a second invocation from another directory.
# Only Device.ps1 (elevated, isolated guest) calls the mutating functions.
$device='ROOT\THEHUBDISPLAY\0000'
$journal='HKLM:\SOFTWARE\THE HUB\Display6'
$members=@('HubIdd.inf','HubIdd.dll','HubIdd.cat')

function Get-HubHashes([string]$Directory) {
    $result=[ordered]@{}
    foreach($file in $members){
        $item=Get-Item -LiteralPath (Join-Path $Directory $file) -Force
        if($item.Attributes -band [IO.FileAttributes]::ReparsePoint){throw "Unexpected link $file"}
        $result[$file]=(Get-FileHash -Algorithm SHA256 -LiteralPath $item.FullName).Hash
    }
    return $result
}
function Read-HubPending {
    if(Test-Path -LiteralPath $journal){
        $value=(Get-Item -LiteralPath $journal).GetValue('Pending')
        if($null -ne $value){
            $record=$value|ConvertFrom-Json
            if($record -is [array] -or !$record.Instance -or !$record.Hashes -or !$record.Step){throw 'Malformed removal journal'}
            return $record
        }
    }
}
function Save-HubPending($Record,[string]$Step) {
    $Record.Step=$Step
    if($Step -like '*-result-3010'){$Record.RestartBoot=Get-HubBoot}
    $Record.Utc=[DateTime]::UtcNow.ToString('o')
    if(!(Test-Path -LiteralPath $journal)){New-Item -Path $journal -Force | Out-Null}
    New-ItemProperty -LiteralPath $journal -Name Pending -PropertyType String -Force -Value ($Record|ConvertTo-Json -Compress) | Out-Null
    Write-Host "Pending step=$Step instance=$device inf=$($Record.Oem)"
}
function Clear-HubPending($Record) {
    $now=Read-HubPending
    if(!$now){throw 'Removal journal missing before cleanup'}
    if(($now|ConvertTo-Json -Compress) -cne ($Record|ConvertTo-Json -Compress)){throw 'Removal journal changed'}
    Remove-ItemProperty -LiteralPath $journal -Name Pending -ErrorAction Stop
    if(Read-HubPending){throw 'Pending journal still present'}
}
function Get-HubNode {
    $all=@(Get-PnpDevice -ErrorAction Stop)
    if(!$all.Count){throw 'Missing PnP inventory'}
    $match=@($all | Where-Object InstanceId -EQ $device)
    if(@($all | Where-Object { $_.InstanceId -like 'ROOT\THEHUBDISPLAY\*' -and $_.InstanceId -ne $device }).Count -or
       $match.Count -gt 1){throw 'Ambiguous ROOT identity'}
    if(!$match.Count){return}
    $hw=(Get-PnpDeviceProperty -InstanceId $device -KeyName DEVPKEY_Device_HardwareIds -ErrorAction Stop).Data
    if($match[0].Class -ne 'Display' -or @($hw).Count -ne 1 -or @($hw)[0] -ne 'ROOT\THEHUBDISPLAY'){throw 'Unexpected ROOT identity'}
    $id=(Get-PnpDeviceProperty -InstanceId $device -KeyName DEVPKEY_Device_DriverInfPath -ErrorAction Stop).Data
    if($id -and $id -notmatch '^oem[0-9]+\.inf$'){throw "Unexpected binding $id"}
    return [pscustomobject]@{Inf=[string]$id; Status=$match[0].Status}
}
function Get-HubPublishedHash([string]$Name) {
    return (Get-FileHash -LiteralPath "$env:windir\INF\$Name" -Algorithm SHA256).Hash
}
function Find-HubPackage([string]$Expected,$Kit) {
    # DISM returns original path and publisher independently of any remaining devnode.
    $list=@(Get-WindowsDriver -Online -All -ErrorAction Stop)
    if(!$list.Count){throw 'Empty driver inventory. Cannot prove absence.'}
    # Zero OEM packages is normal. An incomplete or unreadable inventory is not.
    foreach($entry in $list){
        if(!$entry.Driver -or !$entry.OriginalFileName){throw 'Incomplete driver inventory'}
    }
    $matches=@($list | Where-Object {
        ($Expected -and $_.Driver -eq $Expected) -or
        [IO.Path]::GetFileName($_.OriginalFileName) -eq 'HubIdd.inf'
    })
    if(!$matches.Count){
        if($Expected -and (Test-Path -LiteralPath "$env:windir\INF\$Expected" -ErrorAction Stop)){throw 'Published INF still present'}
        return
    }
    if($matches.Count -ne 1){throw 'Ambiguous driver inventory'}
    $p=$matches[0]
    if($p.Driver -notmatch '^oem[0-9]+\.inf$' -or ($Expected -and $p.Driver -ne $Expected) -or
       $p.ClassName -ne 'Display' -or $p.ProviderName -ne 'THE HUB Lab' -or [string]$p.Version -ne '1.0.10.0' -or
       [IO.Path]::GetFileName($p.OriginalFileName) -ne 'HubIdd.inf'){throw "Driver identity mismatch $($p.Driver)"}
    $dir=Split-Path -Parent $p.OriginalFileName
    if((Split-Path -Parent $dir) -ne "$env:windir\System32\DriverStore\FileRepository"){
        throw 'Unexpected DriverStore path'
    }
    $stored=Get-HubHashes $dir
    foreach($file in $members){
        if(!$Kit[$file] -or $stored[$file] -ne $Kit[$file]){throw "DriverStore member mismatch $file"}
    }
    $hash=Get-HubPublishedHash $p.Driver
    if($hash -ne $Kit['HubIdd.inf']){throw 'Different published INF'}
    return $p.Driver
}
function Assert-HubUnreferenced([string]$Name,[switch]$AllowRoot) {
    # Include phantom devices. Never use pnputil /force or /uninstall.
    $policy=if($AllowRoot){'allow-root'}else{'none'}
    & $node references $Name $policy | Out-Host
    if($LASTEXITCODE){throw "$Name still referenced or inventory failed ($LASTEXITCODE)"}
}
function Remove-HubRoot([string]$Binding) {
    if(!$Binding){$Binding='unbound'}
    & $node remove $Binding | Out-Host
    return $LASTEXITCODE
}
function Remove-HubPackage([string]$Name) {
    & "$env:windir\System32\pnputil.exe" /delete-driver $Name | Out-Host
    return $LASTEXITCODE
}
function Get-HubReceiptName($Receipt,$Kit) {
    if($null -eq $Receipt){return ''}
    if($Receipt.Version -ne '1.0.10.0'){throw 'Use the original signed kit. Receipt version mismatch'}
    foreach($file in $members){
        if(!$Kit[$file] -or $Receipt.Hashes.$file -isnot [string] -or $Receipt.Hashes.$file -ne $Kit[$file]){
            throw "Use the original signed kit. Changed $file"
        }
    }
    if($Receipt.Oem -isnot [string] -or
       ($Receipt.Oem -and $Receipt.Oem -notmatch '\Aoem[0-9]+\.inf\z') -or
       (!$Receipt.Oem -and !$Receipt.RestartBoot)){throw 'Malformed installation receipt'}
    if($Receipt.RestartBoot -and $Receipt.RestartBoot -eq (Get-HubBoot)){
        throw '3010: restart the isolated system before retrying.'
    }
    return $Receipt.Oem
}
function Assert-HubRecord($Original,$Now,[string]$Label){
    if(($Original|ConvertTo-Json -Compress) -cne ($Now|ConvertTo-Json -Compress)){throw "$Label changed"}
}
function Set-HubRemovalStep($Record,$Previous,[string]$Step){
    Assert-HubRecord $Previous (Read-HubPending) 'Removal journal'
    Save-HubPending $Record $Step
    Assert-HubRecord $Record (Read-HubPending) 'Removal journal'
}
function Invoke-HubRemoval($Kit,$Progress=@{}) {
    $receipt=Get-HubReceipt
    $installed=Get-HubReceiptName $receipt $Kit
    $pending=Read-HubPending
    $root=Get-HubNode
    $expected=[string]$root.Inf
    if($installed){
        if($expected -and $expected -ne $installed){throw 'ROOT and Installed identity conflict'}
        $expected=$installed
    }
    if($pending){
        if($pending.Step -notmatch '^(remove-(node|package)|(node|package)-result-[0-9]+|finish)$' -or
           $pending.Oem -isnot [string] -or $pending.Instance -ne $device -or $pending.Provider -ne 'THE HUB Lab' -or
           $pending.Original -ne 'HubIdd.inf' -or $pending.Version -ne '1.0.10.0' -or
           ($pending.Oem -and $pending.Oem -notmatch '\Aoem[0-9]+\.inf\z') -or
           ($expected -and $pending.Oem -ne $expected)){throw 'Unexpected removal journal or binding'}
        foreach($file in $members){
            if(!$Kit[$file] -or $pending.Hashes.$file -isnot [string] -or $pending.Hashes.$file -ne $Kit[$file]){throw "Use the original signed kit. Changed $file"}
        }
        if($pending.RestartBoot -and $pending.RestartBoot -eq (Get-HubBoot)){return 3010}
        $expected=[string]$pending.Oem
    }
    $name=Find-HubPackage $expected $Kit
    if($root -and $root.Inf -and !$name){throw 'Bound package not verified'}
    if($name){Assert-HubUnreferenced $name -AllowRoot}
    elseif($expected){Assert-HubUnreferenced $expected}
    # An object reappearing during finalization is not authorized by a cleanup marker.
    if($pending.Step -eq 'finish' -and ($root -or $name)){throw 'Device or package reappeared during finalization'}
    $previous=$pending
    if(!$pending){
        $pending=[pscustomobject]@{Instance=$device; Oem=$(if($expected){$expected}else{[string]$name}); RestartBoot=''; Original='HubIdd.inf'; Provider='THE HUB Lab'
            Version='1.0.10.0'; Hashes=$Kit; Step=''; Utc=''}
    } elseif($name -and $name -ne $pending.Oem){throw 'Published name changed during cleanup'}
    if($pending.PSObject.Properties.Name -notcontains 'RestartBoot'){
        $pending|Add-Member NoteProperty RestartBoot ''
    }
    if($root){
        Assert-HubRecord $receipt (Get-HubReceipt) 'Installation receipt'
        Set-HubRemovalStep $pending $previous 'remove-node'
        $previous=$pending
        $Progress.Started=$true
        $rc=Remove-HubRoot $root.Inf
        if($rc){
            Set-HubRemovalStep $pending $previous "node-result-$rc"
            return $rc
        }
    }
    if(Get-HubNode){throw 'ROOT device still present'}
    if($name){
        Assert-HubRecord $receipt (Get-HubReceipt) 'Installation receipt'
        Set-HubRemovalStep $pending $previous 'remove-package'
        $previous=$pending
        $Progress.Started=$true
        Assert-HubUnreferenced $name
        if(Find-HubPackage $name $Kit){
            $rc=Remove-HubPackage $name
            if($rc){
                Set-HubRemovalStep $pending $previous "package-result-$rc"
                return $rc
            }
        }
    }
    if((Get-HubNode) -or (Find-HubPackage $pending.Oem $Kit)){throw 'ROOT or driver package remains'}
    if($pending.Oem){Assert-HubUnreferenced $pending.Oem}
    # Even a receipt-only cleanup has a durable retry point. Keep it until
    # Installed is verified absent. A failed last read can outlive both values.
    $Progress.Started=$true
    Assert-HubRecord $receipt (Get-HubReceipt) 'Installation receipt'
    if($receipt -or $previous){
        if($pending.Step -ne 'finish'){Set-HubRemovalStep $pending $previous 'finish'}
        Assert-HubRecord $pending (Read-HubPending) 'Removal journal'
        Assert-HubRecord $receipt (Get-HubReceipt) 'Installation receipt'
        if($receipt){Remove-ItemProperty -LiteralPath $journal -Name Installed -ErrorAction Stop}
        if(Get-HubReceipt){throw 'Stale installation receipt'}
        Clear-HubPending $pending
    }elseif(Read-HubPending){throw 'Unexpected removal journal'}
    if(Get-HubReceipt){throw 'Installation receipt reappeared'}
    Write-Host 'Verified ROOT absent and package absent'
    return 0
}

# Protected machine receipt. An ordinary user can verify a completed install
# without querying online DISM or prompting for elevation on every launch.
function Get-HubReceipt {
    if(Test-Path -LiteralPath $journal){
        $v=(Get-Item -LiteralPath $journal).GetValue('Installed')
        if($null -ne $v){
            $value=$v|ConvertFrom-Json
            if(!$value -or $value -is [array] -or !$value.Hashes){throw 'Malformed installation receipt'}
            return $value
        }
    }
}
function Save-HubReceipt($Kit,[string]$Oem,[string]$RestartBoot) {
    if(!(Test-Path -LiteralPath $journal)){New-Item -Path $journal -Force|Out-Null}
    $data=@{Version='1.0.10.0';Hashes=$Kit;Oem=$Oem;RestartBoot=$RestartBoot}|ConvertTo-Json -Compress
    New-ItemProperty -LiteralPath $journal -Name Installed -PropertyType String -Value $data -Force|Out-Null
}
function Get-HubBoot {return (Get-CimInstance Win32_OperatingSystem).LastBootUpTime.ToUniversalTime().Ticks.ToString()}
function Test-HubReady($Kit,$RootNode) {
    $r=Get-HubReceipt
    if(!$r){return $false}
    foreach($file in $members){
        if(!$Kit[$file] -or $Kit[$file] -ne $r.Hashes.$file){throw 'Use the original signed copy for removal before changing versions.'}
    }
    if($r.RestartBoot -and $r.RestartBoot -eq (Get-HubBoot)){throw '3010: restart the isolated system before retrying.'}
    $null=Get-HubReceiptName $r $Kit
    if(!$RootNode.Inf -or $RootNode.Status -ne 'OK' -or $RootNode.Inf -ne $r.Oem){return $false}
    if((Get-HubPublishedHash $r.Oem) -ne $Kit['HubIdd.inf']){throw 'Changed published INF'}
    return $true
}
function Install-HubRoot {
    & $node install $inf | Out-Host
    return $LASTEXITCODE
}
function Invoke-HubInstall($Kit) {
    if(Read-HubPending){throw 'Complete pending removal with the original package first'}
    $current=Get-HubNode
    $ready=Test-HubReady $Kit $current
    $receipt=Get-HubReceipt
    $expected=Get-HubReceiptName $receipt $Kit
    if($expected -and $current.Inf -and $current.Inf -ne $expected){throw 'Installed binding changed'}
    if(!$expected){$expected=$current.Inf}
    $stored=Find-HubPackage $expected $Kit
    if(($expected -and (!$stored -or !$current.Inf)) -or ($stored -and !$current.Inf)){
        if(!$stored){Assert-HubUnreferenced $expected}
        throw 'Stale Installed receipt. Same user and original signed copy: Remove before Install.'
    }
    if($current.Inf -and !$stored){throw 'Unverified existing binding'}
    if($stored){Assert-HubUnreferenced $stored -AllowRoot}
    if($ready){return 0}
    if(!$stored -or !$current.Inf -or $current.Status -ne 'OK'){
        Assert-HubRecord $receipt (Get-HubReceipt) 'Installation receipt'
        if(Read-HubPending){throw 'Pending removal appeared during install'}
        $rc=Install-HubRoot
        if($rc -eq 3010){
            Save-HubReceipt $Kit ([string]$stored) (Get-HubBoot)
            $after=Get-HubNode
            $verified=Find-HubPackage $expected $Kit
            if($after.Inf -and $after.Inf -ne $verified){throw 'Unexpected binding after install'}
            if($verified){Save-HubReceipt $Kit $verified (Get-HubBoot)}
            return 3010
        }
        if($rc){throw "HubNode install exited $rc"}
    }
    for($i=0;$i -lt 30;$i++){
        Start-Sleep -Milliseconds 500
        $current=Get-HubNode
        if($expected -and $current.Inf -and $current.Inf -ne $expected){throw 'Published name changed during install'}
        if($current.Inf -and $current.Status -eq 'OK' -and (Find-HubPackage $current.Inf $Kit)){
            Assert-HubUnreferenced $current.Inf -AllowRoot
            Assert-HubRecord $receipt (Get-HubReceipt) 'Installation receipt'
            Save-HubReceipt $Kit $current.Inf ''
            if(!(Test-HubReady $Kit $current)){throw 'Installation receipt check failed'}
            return 0
        }
    }
    throw 'Adapter did not start. Inspect SetupAPI and UMDF logs, then retry with this copy.'
}

# Child exit codes distinguish a failed precondition from an authorized
# teardown whose last durable marker may already have been removed.
function Invoke-HubDeviceStep([string]$Operation,$Kit){
    $progress=@{Started=$false}
    try{
        if($Operation -eq 'Install'){return Invoke-HubInstall $Kit}
        if($Operation -ne 'Remove'){throw 'Unexpected device action'}
        $rc=Invoke-HubRemoval $Kit $progress
        if($rc -eq 1223){return 21} # child already running, not UAC cancellation
        return $rc
    }catch{
        Write-Warning $_.Exception.Message
        if($progress.Started){return 21}
        if($_.Exception.Message -like 'Stale Installed*'){return 20}
        if($_.Exception.Message -like '3010:*'){return 25}
        return 1
    }
}
