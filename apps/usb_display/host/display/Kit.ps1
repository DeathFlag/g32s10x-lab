# Build manifest detects missing/mixed components. Trust comes from a verified
# source archive and the lab signatures, never from a self-supplied hash list.
$kitFiles=@('First-Run.cmd','Wizard.ps1','Plan.ps1','Demo.ps1','Setup.ps1','Store.ps1','Device.ps1',
    'Kit.ps1','Sign-Lab.ps1','HubDisplay.exe','HubNode.exe','Driver\HubIdd.inf','Driver\HubIdd.dll','Driver\hubidd.cat')
# Record the last complete line, not a size sampled before the read.
function Initialize-HubTrace {
    if('HubTraceClock' -as [type]){return}
    Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.Runtime.InteropServices;
public static class HubTraceClock {
    [DllImport("kernel32.dll")] public static extern ulong GetTickCount64();
    [DllImport("kernel32.dll",SetLastError=true)]
    static extern bool GetFileInformationByHandle(Microsoft.Win32.SafeHandles.SafeFileHandle h,[Out] uint[] info);
    public static string Key(FileStream f){
        uint[] a=new uint[13];
        if(!GetFileInformationByHandle(f.SafeFileHandle,a))throw new IOException("File ID unavailable");
        return String.Format("{0:X8}-{1:X8}{2:X8}-{3:X8}{4:X8}",a[7],a[11],a[12],a[2],a[1]);
    }
    public static string Anchor(FileStream f,long end){
        int n=(int)Math.Min(256,end);
        f.Position=end-n;
        byte[] bytes=new byte[n];
        if(f.Read(bytes,0,n)!=n)throw new IOException("Trace truncated");
        using(var sha=System.Security.Cryptography.SHA256.Create()){
            return Convert.ToBase64String(sha.ComputeHash(bytes));
        }
    }
}
'@
}
function Read-HubTraceChunk([string]$Path,$Cursor,[string]$Destination){
    Initialize-HubTrace
    $f=[IO.File]::Open($Path,'Open','Read','ReadWrite')
    try{
        $id=[HubTraceClock]::Key($f)
        if(!$Cursor){
            $start=$f.Length
            $skip=$false
            if($start){$f.Position=$start-1;$skip=$f.ReadByte() -ne 10}
            return @{Identity=$id;End=$start;Seen=$start;Anchor=[HubTraceClock]::Anchor($f,$start)
                Skip=$skip;EndTick=[long][HubTraceClock]::GetTickCount64()}
        }
        if($id -cne $Cursor.Identity){throw 'Trace replaced'}
        if($f.Length -lt $Cursor.Seen){throw 'Trace truncated'}
        if([HubTraceClock]::Anchor($f,$Cursor.Seen) -cne $Cursor.Anchor){throw 'Trace overwritten'}
        $start=[long]$Cursor.End
        $f.Position=$start
        $buffer=New-Object byte[] 1048576
        $n=$f.Read($buffer,0,$buffer.Length)
        $tick=[long][HubTraceClock]::GetTickCount64()
        if($n -eq $buffer.Length -or ($start+$n) -lt $Cursor.Seen){throw 'Trace overflow or short read'}
        $text=[Text.Encoding]::ASCII.GetString($buffer,0,$n)
        $count=$text.LastIndexOf([char]10)+1
        $skip=0
        if($Cursor.Skip -and $count){$skip=$text.IndexOf([char]10)+1}
        if($Destination -and $count){
            $out=[IO.File]::Open($Destination,'Append','Write','Read')
            try{$out.Write($buffer,0,$count)}finally{$out.Dispose()}
        }
        return @{Offset=$start;End=($start+$count);Seen=($start+$n);Identity=$id
            Skip=($Cursor.Skip -and !$count);Ignored=$skip;Anchor=[HubTraceClock]::Anchor($f,($start+$n))
            BeginTick=$Cursor.EndTick;EndTick=$tick;Text=$text.Substring($skip,($count-$skip))}
    }finally{$f.Dispose()}
}
function Measure-HubTrace([string]$Path,[int]$SenderId,[int]$WaitMs=3600,[string]$Destination){
    $result=@{Active=$false;Reason='未见本进程新增计数，检查日志是否可写'}
    try{
        $cursor=Read-HubTraceChunk $Path
        Start-Sleep -Milliseconds $WaitMs
        $result=Read-HubTraceChunk $Path $cursor $Destination
        $result.Active=Test-HubHeartbeat $result.Text $result.BeginTick $result.EndTick $SenderId
        $result.Reason=if($result.Active){''}else{'未见本进程新增完整心跳'}
        $result.Remove('Text')
    }catch{$result.Active=$false;$result.Reason="日志无法打开或读取。$($_.Exception.Message)"}
    return $result
}
function Assert-HubKit([switch]$Signed) {
    if(![Environment]::Is64BitProcess -or [Environment]::OSVersion.Version.Build -lt 22000 -or
       $env:PROCESSOR_ARCHITECTURE -ne 'AMD64'){throw 'Windows 11 x64 required'}
    $message=Get-Content -LiteralPath "$PSScriptRoot\Build.json" -Raw|ConvertFrom-Json
    foreach($folder in $PSScriptRoot,"$PSScriptRoot\Driver"){
        if((Get-Item -LiteralPath $folder -Force).Attributes -band [IO.FileAttributes]::ReparsePoint){throw 'Package directory link'}
    }
    foreach($file in $kitFiles){
        $path=Join-Path $PSScriptRoot $file
        $item=Get-Item -LiteralPath $path -Force
        if($item.Attributes -band [IO.FileAttributes]::ReparsePoint){throw "Unexpected link $file"}
        if(!$message.$file -or ($item.Extension -in '.exe','.dll' -and $item.VersionInfo.FileVersion -ne '1.0.16.0')){
            throw "Wrong package version $file"
        }
        if($Signed -and $item.Extension -in '.dll','.cat'){continue}
        if((Get-FileHash -LiteralPath $path).Hash -ne $message.$file){throw "Package checksum mismatch $file"}
    }
    $dir="$PSScriptRoot\Driver"
    $hashes=Get-HubHashes $dir
    if($Signed){
        $proof=Get-Content -LiteralPath "$PSScriptRoot\Signed.json" -Raw|ConvertFrom-Json
        if($proof.Version -ne '1.0.16.0' -or $proof.Signer -notmatch '^[0-9a-fA-F]{40}$'){throw 'Signed copy version or signer mismatch'}
        foreach($file in $members){
            if($hashes[$file] -ne $proof.Hashes.$file){throw "Signed copy mismatch $file"}
        }
        foreach($file in 'HubIdd.cat','HubIdd.dll'){
            $s=Get-AuthenticodeSignature -LiteralPath "$dir\$file"
            if($s.Status -ne 'Valid' -or $s.SignerCertificate.Thumbprint -ne $proof.Signer){
                throw "Invalid lab signature $file"
            }
        }
        $tool=Get-Command signtool.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1
        foreach($file in 'HubIdd.dll','HubIdd.inf'){
            & $tool.Source verify /pa /c "$dir\HubIdd.cat" "$dir\$file" | Out-Null
            if($LASTEXITCODE){throw "Invalid catalog member $file"}
        }
    }
    return $hashes
}
