# Mirrors in standalone kits cannot import build-time files after deployment.
$ErrorActionPreference='Stop'
$src=$PSScriptRoot
$header=[IO.File]::ReadAllText("$src\display_version.h")
if($header -notmatch '(?m)^#define HUB_RELEASE\(f\) f\((\d+,\d+,\d+,\d+)\)\r?$'){throw 'Missing display version'}
$version=$Matches[1].Replace(',','.')
$short=([version]$version).ToString(3)
if(!$header.Contains('#define HUB_VERSION_STRING HUB_STRING(HUB_RELEASE(HUB_DOTS))')){throw 'Resource string mismatch'}
$copies=@{'HubIdd.inf'=1;'Store.ps1'=5;'Setup.ps1'=1;'Sign-Lab.ps1'=1;'Kit.ps1'=2;
          'NOTICE'=1;'BASIC.md'=2;'DEVELOPMENT.md'=5;'README.md'=2}
foreach($file in $copies.Keys){
    $text=[IO.File]::ReadAllText((Join-Path $src $file))
    $numbers=[regex]::Matches($text.Replace('10.0.26100.0','SDK'),'(?<![\d.])\d+\.\d+\.\d+\.\d+(?!\.\d|\d)')
    $matched=@($numbers | Where-Object {$_.Value -eq $version}).Count
    if($matched -lt $copies[$file]){throw "Version mismatch in $file ($matched)"}
    if($file -match '\.ps1$|\.inf$' -and $numbers.Count -ne $matched){throw "Mixed identity in $file"}
    if($file -eq 'HubIdd.inf' -and $text -notmatch ('(?m)^DriverVer=\d+/\d+/\d+,'+[regex]::Escape($version)+'\r?$')){throw 'DriverVer'}
}
if(![IO.File]::ReadAllText("$src\Wizard.ps1").Contains(" $short'")){throw 'Wizard mismatch'}
Write-Host "Checked Display $version resource, DriverVer, installation, maintenance, receipts and packaging"
