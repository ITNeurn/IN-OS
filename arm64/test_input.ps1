# test_input.ps1 - verify serial input drives the GUI (compare screenshots before/after)
$ErrorActionPreference = "Continue"
$ROOT = $PSScriptRoot
$QEMU = "C:\Program Files\qemu\qemu-system-aarch64.exe"
Set-Location $ROOT
$ppm1 = Join-Path $env:USERPROFILE "fb1.ppm"
$ppm2 = Join-Path $env:USERPROFILE "fb2.ppm"
$err  = Join-Path $ROOT "qemu_in_err.log"
foreach ($f in @($ppm1,$ppm2,$err)) { if (Test-Path $f) { Remove-Item $f } }
Get-Process qemu-system-aarch64 -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

$sport=4560; $mport=4561
$p = Start-Process -FilePath $QEMU `
    -ArgumentList @("-M","virt","-cpu","cortex-a72","-m","256","-kernel","kernel.elf",
                    "-display","none","-device","ramfb",
                    "-chardev","socket,id=ser,host=127.0.0.1,port=$sport,server=on,wait=on",
                    "-serial","chardev:ser",
                    "-monitor","tcp:127.0.0.1:$mport,server,nowait") `
    -RedirectStandardError $err -PassThru -WindowStyle Hidden

function Conn($port){ for($i=0;$i -lt 60;$i++){ try{ $c=New-Object Net.Sockets.TcpClient; $c.Connect("127.0.0.1",$port); return $c }catch{ Start-Sleep -Milliseconds 100 } }; throw "no connect $port" }
function Drain($s,$ms){ $sb=New-Object Text.StringBuilder; $b=New-Object byte[] 4096; $dl=(Get-Date).AddMilliseconds($ms); while((Get-Date)-lt $dl){ try{ if($s.DataAvailable){ $n=$s.Read($b,0,4096); [void]$sb.Append([Text.Encoding]::ASCII.GetString($b,0,$n)) } else { Start-Sleep -Milliseconds 30 } }catch{} }; return $sb.ToString() }
function SendS($s,$txt){ $bytes=[Text.Encoding]::ASCII.GetBytes($txt); $s.Write($bytes,0,$bytes.Length); $s.Flush() }
try {
    $sc = Conn $sport; $ss = $sc.GetStream()
    [void](Drain $ss 2500)                      # boot
    $mc = Conn $mport; $ms = $mc.GetStream(); $ms.ReadTimeout=2000
    $mb=New-Object byte[] 8192
    function DrainM($ms){ $sb=New-Object Text.StringBuilder; $dl=(Get-Date).AddMilliseconds(700); while((Get-Date)-lt $dl){ try{ while($ms.DataAvailable){ $n=$ms.Read($mb,0,$mb.Length); [void]$sb.Append([Text.Encoding]::ASCII.GetString($mb,0,$n)) } }catch{}; Start-Sleep -Milliseconds 40 }; return $sb.ToString() }
    function DoDump($path){ [void](DrainM $ms); $cmd="screendump $path`n"; $bb=[Text.Encoding]::ASCII.GetBytes($cmd); $ms.Write($bb,0,$bb.Length); $ms.Flush(); Start-Sleep -Milliseconds 1100; [void](DrainM $ms) }

    Write-Host "send: stop (freeze auto demo for stable baseline)"
    SendS $ss "stop`n"; Start-Sleep -Milliseconds 600; [void](Drain $ss 300)
    DoDump $ppm1
    Write-Host "baseline screenshot -> fb1.ppm"

    Write-Host "send: create x3, stat, tasks, about"
    foreach ($c in @("create 111 0x1000 1","create 222 0x2000 2","create 333 0x3000 3","stat","tasks","about")) {
        SendS $ss "$c`n"; Start-Sleep -Milliseconds 500; [void](Drain $ss 200)
    }
    Start-Sleep -Milliseconds 800
    DoDump $ppm2
    Write-Host "after-input screenshot -> fb2.ppm"
} finally {
    if(-not $p.HasExited){ Stop-Process -Id $p.Id -Force }; Start-Sleep -Milliseconds 300
}

function PpmInfo($f){
    if(-not (Test-Path $f)){ return $null }
    $bytes=[IO.File]::ReadAllBytes($f)
    $hdr=[Text.Encoding]::ASCII.GetString($bytes,0,[Math]::Min(40,$bytes.Length))
    if($hdr -match 'P6\s+(\d+)\s+(\d+)\s+\d+\s'){
        $w=[int]$Matches[1]; $h=[int]$Matches[2]
        $o=$hdr.IndexOf("`n",$hdr.IndexOf("255"))+1
        $sum=0L; for($i=$o;$i -lt $bytes.Length;$i++){ $sum += $bytes[$i] }
        return [pscustomobject]@{dims="${w}x${h}"; bytes=$bytes.Length; pixsum=$sum}
    }
    return $null
}
$a = PpmInfo $ppm1; $b = PpmInfo $ppm2
Write-Host ("fb1: {0}  bytes={1}  pixel_sum={2}" -f $a.dims,$a.bytes,$a.pixsum)
Write-Host ("fb2: {0}  bytes={1}  pixel_sum={2}" -f $b.dims,$b.bytes,$b.pixsum)
if($a -and $b -and $a.dims -eq '1024x768' -and $b.dims -eq '1024x768'){
    if($a.pixsum -ne $b.pixsum){ Write-Host "PASS: serial input changed the framebuffer (GUI reacts to commands)" }
    else { Write-Host "WARN: framebuffer unchanged after input (auto was stopped; check input routing)" }
} else { Write-Host "FAIL: bad/missing screenshots" }
if(Test-Path $err){ $e=Get-Content $err -ErrorAction SilentlyContinue; if($e){ Write-Host "--- stderr ---"; $e } }
