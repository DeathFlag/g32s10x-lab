# Same store, install, removal and receipt cleanup as the signed package. No device script.
param([Parameter(Mandatory)][string]$Lab)
$ErrorActionPreference='Stop'
. "$PSScriptRoot\Test-Removal.ps1" -Lab $Lab | Out-Null
function Remove-ItemProperty($LiteralPath,$Name){
    if($LiteralPath -ne $journal){throw 'unexpected path'}
    switch($Name){
        Pending {$script:serialized=$null}
        Installed {$script:receipt=$null}
        default {throw 'unexpected journal'}
    }
}
function Test-Path($LiteralPath){
    if($LiteralPath -ne "$env:windir\INF\oem17.inf"){throw "unexpected path $LiteralPath"}
    ++$script:checks
    if($script:failure -eq 'unreadable'){throw 'Published path unreadable'}
    return $script:stored -or $script:failure -in 'residue','post-delete'
}
function Get-HubNode {
    if($script:rootPresent){[pscustomobject]@{Inf=$script:binding;Status='OK'}}
}
function Assert-HubUnreferenced($Name,[switch]$AllowRoot){
    if($Name -ne 'oem17.inf'){throw 'unexpected reference lookup'}
    if($script:shared -or (!$AllowRoot -and $script:rootPresent)){throw 'still referenced'}
}
$tests=[ordered]@{
    residue='still present';moved='identity';reuse='identity';dll='member mismatch';cat='member mismatch'
    published='published INF';root='identity conflict';pending='journal';copy='signed kit';empty='inventory'
    exception='DISM failed';shared='referenced';phantom='referenced';unreadable='unreadable'
    malformed='Malformed installation';'post-delete'='still present';normal='';absent='';orphan=''
    incomplete='';'restart-bind'='';'restart-node'='';'restart-package'='';'failed-delete'=''
}
foreach($case in $tests.Keys){
    $script:boot='boot1'
    $script:steps=@()
    $script:queries=$script:checks=$script:binds=$script:nodeRC=$script:deleteRC=$script:returnCode=$script:deletes=$script:nodeCalls=0
    $script:serialized=$script:receipt=$null
    $script:failure=''
    $script:keep=$script:shared=$script:stored=$script:rootPresent=$false
    $script:last=$false
    $script:binding=$script:published='oem17.inf'
    $script:storeHashes=$kit.Clone()
    $script:original='HubIdd.inf'
    $script:infHash='inf'
    if($case -eq 'restart-bind'){$script:returnCode=3010}
    $rc=Invoke-HubInstall $kit
    Assert-HubTest ($rc -eq $returnCode -and (Get-HubReceipt).Oem -eq 'oem17.inf') 'bad setup'
    $script:rootPresent=$case -in 'normal','root','restart-node','restart-package','failed-delete','restart-bind'
    $script:stored=$case -notin 'absent','residue','unreadable','phantom'
    $script:failure=$case
    switch($case){
        moved {$script:published='oem71.inf'}
        reuse {$script:original='other.inf'}
        dll {$script:storeHashes['HubIdd.dll']='new'}
        cat {$script:storeHashes['HubIdd.cat']='new'}
        published {$script:infHash='other'}
        root {$script:binding='oem71.inf'}
        pending {$script:serialized=@{Instance=$device;Provider='THE HUB Lab';Original='HubIdd.inf';Version='1.0.16.0';Oem='oem71.inf';Step='remove-package';Hashes=$kit}|ConvertTo-Json}
        copy {$other=$kit.Clone();$other['HubIdd.cat']='old';Save-HubReceipt $other 'oem17.inf' ''}
        malformed {Save-HubReceipt $kit '../other.inf' ''}
        {$_ -in 'shared','phantom'} {$script:shared=$true}
        incomplete {$script:receipt=$null}
        'restart-node' {$script:nodeRC=3010}
        'restart-package' {$script:deleteRC=3010}
        'failed-delete' {$script:deleteRC=5}
        'restart-bind' {
            $denied=''
            try{$null=Invoke-HubRemoval $kit}catch{$denied=$_.Exception.Message}
            Assert-HubTest ($denied -match '3010' -and !$deletes -and $receipt) 'same boot'
            $script:boot='boot2';$script:returnCode=0
        }
    }
    $rc=$null
    $issue=''
    try{$rc=Invoke-HubRemoval $kit}catch{$issue=$_.Exception.Message}
    $first=$rc
    if($tests[$case]){
        Assert-HubTest ($issue -match $tests[$case] -and $receipt -and !$nodeCalls -and $deletes -eq [int]($case -eq 'post-delete')) "incorrect refusal $issue"
        if($case -in 'residue','unreadable','post-delete'){Assert-HubTest ($checks -gt 0) 'skipped published check'}
        if($case -in 'pending','post-delete'){Assert-HubTest $serialized 'lost pending'}
    }else{
        Assert-HubTest (!$issue) "unexpected error $issue"
        if($case -in 'restart-node','restart-package','failed-delete'){
            Assert-HubTest ($rc -eq $(if($case -eq 'failed-delete'){5}else{3010}) -and $receipt -and $serialized) 'failed to preserve'
            if($rc -eq 3010){
                $calls=$nodeCalls+$deletes
                Assert-HubTest ((Invoke-HubRemoval $kit) -eq 3010 -and ($nodeCalls+$deletes) -eq $calls) 'duplicate operation'
                $script:boot='boot3'
            }
            $script:deleteRC=$script:nodeRC=0
            $rc=Invoke-HubRemoval $kit
        }
        $wanted=if($case -eq 'absent'){0}elseif($case -in 'restart-package','failed-delete'){2}else{1}
        Assert-HubTest ($rc -eq 0 -and !$serialized -and !$stored -and !$receipt -and !$rootPresent -and $checks -gt 0) 'incomplete cleanup'
        Assert-HubTest ((Invoke-HubRemoval $kit) -eq 0 -and $deletes -eq $wanted) 'repeated delete'
        Assert-HubTest ((Invoke-HubInstall $kit) -eq 0 -and $binds -eq 2 -and $receipt) 'reinstall'
    }
    "PASS receipt=$case first=$first checks=$checks nodeCalls=$nodeCalls deletes=$deletes installedOrReinstalled=$([bool]$receipt) pending=$([bool]$serialized) refusal=$issue"
}
