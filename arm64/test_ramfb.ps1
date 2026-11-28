$ErrorActionPreference = "Continue"
$ROOT = $PSScriptRoot
$QEMU = "C:\Program Files\qemu\qemu-system-aarch64.exe"
Set-Location $ROOT
$ppm = Join-Path $env:USERPROFILE "fb.ppm"   # ASCII path: QEMU monitor mangles non-ASCII
$err = Join-Path $ROOT "qemu_test_err.log"
$serlog = Join-Path $ROOT "qemu_test_ser.log"
foreach ($f in @($ppm,$err,$serlog)) { if (Test-Path $f) { Remove-Item $f } }
Get-Process qemu-system-aarch64 -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

$sport = 4558; $mport = 4559
Write-Host "launch QEMU (-display none -device ramfb)"
$p = Start-Process -FilePath $QEMU `
    -ArgumentList @("-M","virt","-cpu","cortex-a72","-m","256","-kernel","kernel.elf",
                    "-display","none","-device","ramfb",
                    "-chardev","socket,id=ser,host=127.0.0.1,port=$sport,server=on,wait=on",
                    "-serial","chardev:ser",
                    "-monitor","tcp:127.0.0.1:$mport,server,nowait") `
    -RedirectStandardError $err -PassThru -WindowStyle Hidden

function Conn($port){ for($i=0;$i -lt 60;$i++){ try{ $c=New-Object Net.Sockets.TcpClient; $c.Connect("127.0.0.1",$port); return $c }catch{ Start-Sleep -Milliseconds 100 } }; throw "no connect $port" }
try {
    $sc = Conn $sport; $ss = $sc.GetStream(); $ss.ReadTimeout=5000
    $sb = New-Object Text.StringBuilder
    $b = New-Object byte[] 4096
    $deadline=(Get-Date).AddSeconds(3)
    while((Get-Date) -lt $deadline){
        try { $n=$ss.Read($b,0,4096); if($n -gt 0){ [void]$sb.Append([Text.Encoding]::ASCII.GetString($b,0,$n)) } else { Start-Sleep -Milliseconds 50 } }
        catch { Start-Sleep -Milliseconds 50 }
    }
    $ser = $sb.ToString()
    $ser | Out-File -FilePath $serlog -Encoding ascii
    Write-Host "--- serial (first 1200 chars) ---"; Write-Host ($ser.Substring(0,[Math]::Min(1200,$ser.Length)))

    $mc = Conn $mport; $ms = $mc.GetStream(); $ms.ReadTimeout=3000
    function Send($txt){ $bytes=[Text.Encoding]::ASCII.GetBytes($txt); $ms.Write($bytes,0,$bytes.Length); $ms.Flush() }
    function Draine($ms){ $sb2=New-Object Text.StringBuilder; $bb=New-Object byte[] 4096; $dl=(Get-Date).AddMilliseconds(700); while((Get-Date)-lt $dl){ if($ms.DataAvailable){ $n=$ms.Read($bb,0,4096); [void]$sb2.Append([Text.Encoding]::ASCII.GetString($bb,0,$n)) } else { Start-Sleep -Milliseconds 30 } }; return $sb2.ToString() }
    [void](Draine $ms)
    Send "info display`r`n"
    $r = Draine $ms
    Write-Host "--- info display ---"; Write-Host $r
    Send "screendump $ppm`r`n"
    Start-Sleep -Milliseconds 900
    $r2 = Draine $ms
    Write-Host "--- screendump reply ---"; Write-Host $r2
} finally {
    if(-not $p.HasExited){ Stop-Process -Id $p.Id -Force }
    Start-Sleep -Milliseconds 300
}

if (Test-Path $ppm) {
    $bytes = [IO.File]::ReadAllBytes($ppm)
    $hdr = [Text.Encoding]::ASCII.GetString($bytes,0,[Math]::Min(40,$bytes.Length))
    Write-Host "--- ppm header ---"; Write-Host $hdr
    if ($hdr -match "P6\s+(\d+)\s+(\d+)") {
        $w=[int]$Matches[1]; $h=[int]$Matches[2]
        Write-Host "ppm dims = ${w}x${h} (total $($bytes.Length) bytes)"
        $o = $hdr.IndexOf("`n", $hdr.IndexOf("255")) + 1
        function Px($x,$y){ $i=$o+($y*$w+$x)*3; return "$($bytes[$i]),$($bytes[$i+1]),$($bytes[$i+2])" }
        Write-Host "check (2,100) desktop: $(Px 2 100)"
        Write-Host "check (500,15) taskbar: $(Px 500 15)"
        Write-Host "check (500,30) accent:  $(Px 500 30)"
        Write-Host "check (200,45) titlebar: $(Px 200 45)"
        Write-Host "check (200,100) winbg:  $(Px 200 100)"
    }
} else { Write-Host "NO ppm file" }
if (Test-Path $err) { Write-Host "--- stderr ---"; Get-Content $err }
