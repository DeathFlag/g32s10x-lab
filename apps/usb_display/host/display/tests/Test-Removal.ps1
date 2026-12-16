# Offline only. Exercise the production state machine and package matcher with a memory store.
param([string]$Lab=(Join-Path (Split-Path $PSScriptRoot) 'Display-Lab'))
$ErrorActionPreference='Stop'
. (Join-Path $Lab 'Store.ps1')
$script:boot='first'
function Get-HubBoot {return $script:boot}
function Get-HubReceipt {if($script:receipt){return ($script:receipt|ConvertFrom-Json)}}
function Read-HubPending {if($script:serialized){$script:serialized|ConvertFrom-Json}}
function Save-HubPending($Record,[string]$Step){
    $Record.Step=$Step
    if($Step -like '*-result-3010'){$Record.RestartBoot=Get-HubBoot}
    $script:serialized=$Record|ConvertTo-Json -Compress
    $script:steps+=$Step
}
function Remove-ItemProperty($LiteralPath,$Name){
    if($LiteralPath -ne $journal -or $Name -ne 'Pending'){throw 'Unexpected journal write'}
    $script:serialized=$null
}
function Get-HubNode {if($script:rootPresent){[pscustomobject]@{Inf='oem17.inf';Status='OK'}}}
function Get-WindowsDriver([switch]$Online,[switch]$All){
    if(!$Online -or !$All){throw 'Missing full inventory request'}
    $script:queries++
    if($script:failure -eq 'empty'){return}
    if($script:failure -eq 'exception'){throw 'DISM failed'}
    if($script:failure -eq 'malformed'){[pscustomobject]@{Driver='bad.inf'};return}
    [pscustomobject]@{Driver='input.inf';OriginalFileName='input.inf';Inbox=$true}
    if(!$script:last){[pscustomobject]@{Driver='oem4.inf';OriginalFileName='Other.inf'}}
    if($script:stored){
        [pscustomobject]@{Driver=$script:published;OriginalFileName="$env:windir\System32\DriverStore\FileRepository\hubidd.inf_amd64_abc\$script:original"
        ClassName='Display';ProviderName=$script:provider;Version='1.0.16.0'}
    }
}
function Get-HubHashes {return $script:storeHashes}
function Get-HubPublishedHash { return $script:infHash }
function Test-Path {return $script:stored -or $script:failure -eq 'residue'}
function Assert-HubUnreferenced($Name,[switch]$AllowRoot){
    if($script:shared -or (!$AllowRoot -and $script:rootPresent)){throw 'still referenced'}
}
function Remove-HubRoot($Binding){
    $record=Read-HubPending
    if($Binding -ne 'oem17.inf' -or $record.Step -ne 'remove-node' -or $record.Oem -ne $Binding -or
       $record.Hashes.'HubIdd.dll' -ne 'dll' -or $record.Instance -ne $device){throw 'Missing verified journal before node'}
    $script:rootPresent=$false
    $script:nodeCalls++
    return $script:nodeRC
}
function Remove-HubPackage($Name){
    if($Name -ne 'oem17.inf' -or $script:rootPresent -or (Read-HubPending).Step -ne 'remove-package'){throw 'Bad delete'}
    $script:deletes++
    if(!$script:deleteRC -and !$script:keep){$script:stored=$false}
    return $script:deleteRC
}
function Assert-HubTest($Value,[string]$Why){if(!$Value){throw "$case failed $Why"}}
$kit=@{'HubIdd.inf'='inf';'HubIdd.dll'='dll';'HubIdd.cat'='cat'}
foreach($case in 'normal','restart','retry','package-restart','orphan','repeated','already-gone','provider','reuse','member','published','other-reference','false-zero','pre-shared','changed-kit'){
    $script:queries=0
    $script:steps=@()
    $script:serialized=$null
    $script:rootPresent=$case -ne 'orphan'
    $script:stored=$true
    $script:nodeRC=$script:deleteRC=$script:nodeCalls=$script:deletes=0
    $script:keep=$case -eq 'false-zero'
    $script:shared=$case -eq 'pre-shared'
    $script:published='oem17.inf'
    $script:provider='THE HUB Lab'
    $script:original='HubIdd.inf'
    $script:storeHashes=$kit.Clone()
    $testKit=$kit.Clone()
    $script:infHash='inf'
    $rc=$null
    $expected=0
    switch($case){
        'retry' {$expected=$script:deleteRC=5}
        'package-restart' {$expected=$script:deleteRC=3010}
        {$_ -in 'restart','already-gone','provider','reuse','member','published','other-reference','changed-kit'} {$expected=$script:nodeRC=3010}
    }
    $rejected=''
    try {$rc=Invoke-HubRemoval $testKit} catch {$rejected=$_.Exception.Message}
    $first=$rc
    if($case -in 'false-zero','pre-shared'){
        Assert-HubTest ($rejected -match 'remains|still referenced') $rejected
        Assert-HubTest ($stored -and ($case -ne 'pre-shared' -or (!$nodeCalls -and !$deletes))) 'unsafe cleanup'
    }else{
        Assert-HubTest (!$rejected -and $rc -eq $expected) "rc $rc $rejected"
        if($expected -or $case -eq 'repeated'){
            if($expected){Assert-HubTest ($serialized -and !$rootPresent -and $stored) 'lost pending after error'}
            if($expected -eq 3010){$script:boot+='-reboot'}
            $script:deleteRC=$script:nodeRC=0
            switch($case){
                'already-gone' {$script:stored=$false}
                'provider' {$script:provider='Other'}
                'reuse' {$script:original='Other.inf'}
                'member' {$script:storeHashes['HubIdd.cat']='changed'}
                'published' {$script:infHash='other'}
                'other-reference' {$script:shared=$true}
                'changed-kit' {$testKit['HubIdd.dll']='different'}
            }
            $rc=$null
            try {$rc=Invoke-HubRemoval $testKit} catch {$rejected=$_.Exception.Message}
        }
        if($case -in 'provider','reuse','member','published','other-reference','changed-kit'){
            Assert-HubTest ($rejected -match 'identity|mismatch|published INF|referenced|original signed kit' -and $stored -and $serialized -and !$deletes) "unverified delete $rejected"
        }else{
            $count=if($case -eq 'already-gone'){0}elseif($case -in 'retry','package-restart'){2}else{1}
            Assert-HubTest (!$rejected -and !$rc -and !$stored -and !$rootPresent -and !$serialized -and $deletes -eq $count) "incomplete $rejected"
        }
    }
    Write-Output "PASS $case queries=$queries first=$first final=$rc pending=$([bool]$serialized) nodes=$nodeCalls deletes=$deletes steps=$($steps -join '/') stored=$stored refused=$rejected"
}


$script:last=$true
foreach($case in 'fresh','last','node3010','delete3010','external','empty','exception','malformed','residue','reused','foreign','referenced','changed-copy','changed-oem'){
    $script:steps=@()
    $script:serialized=$null
    $script:nodeRC=$script:deleteRC=$script:nodeCalls=$script:deletes=$script:queries=0
    $script:stored=$script:rootPresent=$case -ne 'fresh'
    $script:shared=$script:keep=$false
    $script:failure=''
    $script:provider='THE HUB Lab'
    $script:published='oem17.inf'
    $script:original='HubIdd.inf'
    $script:storeHashes=$kit.Clone()
    $script:infHash='inf'
    $testKit=$kit.Clone()
    $first=$rc=$null
    $rejected=''
    if($case -eq 'fresh'){
        $found=Find-HubPackage '' $testKit
        Assert-HubTest (!$found -and $queries -eq 1) 'expected no package'
        $first='absent'
    }else{
        if($case -eq 'delete3010'){$script:deleteRC=3010}
        elseif($case -ne 'last'){$script:nodeRC=3010}
        $first=Invoke-HubRemoval $testKit
        if($case -ne 'last'){
            Assert-HubTest ($first -eq 3010 -and $serialized -and !$rootPresent -and $stored) 'missing journal'
            $script:boot+='-reboot'
            $script:serialized=(Read-HubPending)|ConvertTo-Json -Compress
        }else{Assert-HubTest (!$first -and !$serialized -and !$stored) 'last package not removed'}
        $script:nodeRC=$script:deleteRC=0
        $script:failure=$case
        switch($case){
            {$_ -in 'external','residue','delete3010'} {$script:stored=$false}
            'reused' {$script:original='alien.inf'}
            'foreign' {$script:provider='other'}
            'referenced' {$script:shared=$true}
            'changed-copy' {$testKit['HubIdd.cat']='wrong'}
            'changed-oem' {$script:published='oem71.inf'}
        }
        try{$rc=Invoke-HubRemoval $testKit}catch{$rejected=$_.Exception.Message}
        if($case -in 'last','node3010','delete3010','external'){
            $wanted=if($case -eq 'external'){0}else{1}
            Assert-HubTest (!$rejected -and $rc -eq 0 -and !$serialized -and !$stored -and $deletes -eq $wanted -and $nodeCalls -eq 1) 'unsafe retry'
        }else{
            Assert-HubTest ($rejected -match 'driver inventory|DISM failed|still present|identity|referenced|original signed kit' -and $serialized -and !$deletes) "unsafe refusal $rejected"
        }
    }
    Write-Output "PASS extra=$case queries=$queries first=$first retry=$rc nodes=$nodeCalls deletes=$deletes pending=$([bool]$serialized) steps=$($steps -join '/') rejected=$rejected"
}

# Real install discovery before and after binding, including same-boot restart guard.
function Start-Sleep {}
function Save-HubReceipt($Kit,$Oem,$RestartBoot){
    $script:receipt=@{Version='1.0.16.0';Hashes=$Kit;Oem=$Oem;RestartBoot=$RestartBoot}|ConvertTo-Json -Compress
}
function Install-HubRoot {
    ++$script:binds
    $script:stored=$script:rootPresent=$true
    return $script:returnCode
}
foreach($case in 'clean-install','restart-install','broken-install','unreadable-install'){
    $script:queries=$script:binds=$script:returnCode=0
    $script:serialized=$script:receipt=$null
    $script:rootPresent=$script:stored=$script:shared=$false
    $script:published='oem17.inf'
    $script:boot='first'
    $script:failure=''
    if($case -eq 'restart-install'){$script:returnCode=3010}
    if($case -eq 'broken-install'){$script:returnCode=5}
    if($case -eq 'unreadable-install'){$script:failure='empty'}
    $first=$null
    try{$first=Invoke-HubInstall $kit}catch{$first=$_.Exception.Message}
    if($case -eq 'unreadable-install'){
        Assert-HubTest (!$binds -and $first -match 'Empty driver inventory') 'unsafe install'
    }else{
        if($case -eq 'restart-install'){
            Assert-HubTest ($first -eq 3010) 'restart status'
            $denied=''
            try{$null=Invoke-HubInstall $kit}catch{$denied=$_.Exception.Message}
            Assert-HubTest ($denied -match '3010') 'same boot'
            $script:boot='second'
        }elseif($case -eq 'broken-install'){Assert-HubTest ($first -match 'exited 5') 'interrupted bind'}
        else{Assert-HubTest ($first -eq 0) 'first bind'}
        $script:returnCode=0
        $retry=Invoke-HubInstall $kit
        Assert-HubTest ($binds -eq 1 -and !$retry -and (Test-HubReady $kit (Get-HubNode))) 'unexpected rebind'
    }
    Write-Output "PASS install=$case queries=$queries first=$first binds=$binds receipt=$([bool]$receipt) pending=$([bool]$serialized)"
}
