# Only on a disposable, test-signing-enabled build guest. No trust or boot policy changes.
param([Parameter(Mandatory)][string]$Thumbprint,
      [Parameter(Mandatory)][string]$WdkRoot,
      [Parameter(Mandatory)][switch]$IsolatedLab)
$ErrorActionPreference='Stop'
if(!$IsolatedLab -or $Thumbprint -notmatch '^[0-9a-fA-F]{40}$'){throw 'Guest and test certificate required'}
. "$PSScriptRoot\Store.ps1"
. "$PSScriptRoot\Kit.ps1"
$null=Assert-HubKit
$c=Get-Item -LiteralPath "Cert:\CurrentUser\My\$Thumbprint"
if(!$c.HasPrivateKey -or $c.NotAfter -lt (Get-Date)){throw 'No valid private key in this guest'}
$sig=Get-Command signtool.exe -CommandType Application
$driver=Join-Path $PSScriptRoot 'Driver'
$cat=Join-Path $driver 'HubIdd.cat'
$dll=Join-Path $driver 'HubIdd.dll'
$inf=Join-Path $driver 'HubIdd.inf'
if((Get-AuthenticodeSignature -LiteralPath $dll).Status -ne 'NotSigned'){throw 'Use a fresh unsigned test copy'}
Write-Output 'Before signing'
Get-FileHash -Algorithm SHA256 -LiteralPath $dll,$cat,$inf | Format-List
function Invoke-HubSign([string]$Path) {
    & $sig.Source sign /fd SHA256 /sha1 $Thumbprint /s My $Path
    if($LASTEXITCODE){throw "Signing failed $LASTEXITCODE"}
}
Invoke-HubSign $dll
& "$WdkRoot\bin\10.0.26100.0\x86\Inf2Cat.exe" "/driver:$driver" /os:10_CO_X64,10_NI_X64,10_GE_X64
if($LASTEXITCODE){throw 'Failed to rebuild the catalog'}
Invoke-HubSign $cat
Write-Output 'After signing'
Get-FileHash -Algorithm SHA256 -LiteralPath $dll,$cat,$inf | Format-List
foreach($file in @($dll,$cat)){
    $s=Get-AuthenticodeSignature -LiteralPath $file
    if($s.Status -ne 'Valid' -or $s.SignerCertificate.Thumbprint -ne $Thumbprint){throw "Untrusted or unexpected signer $file"}
    & $sig.Source verify /v /pa $file
    if($LASTEXITCODE){throw 'Signature verification failed'}
}
foreach($file in @($dll,$inf)){
    & $sig.Source verify /v /pa /c $cat $file
    if($LASTEXITCODE){throw 'Catalog membership or local trust failure'}
}

@{Version='1.0.10.0';Signer=$Thumbprint;Hashes=(Get-HubHashes $driver)}|ConvertTo-Json|Set-Content -LiteralPath "$PSScriptRoot\Signed.json" -Encoding UTF8
$null=Assert-HubKit -Signed
