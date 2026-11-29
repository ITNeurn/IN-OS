# run_gui.ps1 - run AArch64 GUI on QEMU, screendump, verify pixels
# P3.5: boot enters serial CLI first; send "ui" (alias of 启动UI) to enter ramfb desktop
# NOTE: keep this script pure ASCII. PowerShell 5.1 mis-decodes UTF-8 Chinese in
#       .ps1 files (even with BOM), which breaks serial reads. The cn_cmds.h alias
#       table accepts English aliases, so "ui"/"help"/etc work identically to Chinese.
$ErrorActionPreference = "Stop"
$ROOT = $PSScriptRoot
$QEMU = "C:\Program Files\qemu\qemu-system-aarch64.exe"
Set-Location $ROOT
# boot animation frames (extract_frames.py output); only load when present, kernel skips if absent
$fwArgs = @()
if (Test-Path (Join-Path $ROOT "frames.bin")) { $fwArgs = @("-fw_cfg","name=opt/in-os/frames,file=frames.bin") }
$ppm = Join-Path $env:USERPROFILE "fb.ppm"
$err = Join-Path $ROOT "qemu_gui_err.log"
foreach ($f in @($ppm,$err)) { if (Test-Path $f) { Remove-Item $f } }
Get-Process qemu-system-aarch64 -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

$sport = 4555; $mport = 4556
Write-Host "[1/3] launch QEMU (ramfb + serial/monitor TCP)"
$p = Start-Process -FilePath $QEMU `
    -ArgumentList (@("-M","virt","-cpu","cortex-a72","-m","256","-kernel","kernel.elf",
                    "-display","none","-vga","none","-device","ramfb",
                    "-chardev","socket,id=ser,host=127.0.0.1,port=$sport,server=on,wait=on",
                    "-serial","chardev:ser",
                    "-monitor","tcp:127.0.0.1:$mport,server,nowait") + $fwArgs) `
    -RedirectStandardError $err -PassThru -WindowStyle Hidden

# connect serial (wait=on), drain boot log, send "ui" to enter GUI
$sc = New-Object System.Net.Sockets.TcpClient
for ($i=0; $i -lt 50; $i++) { try { $sc.Connect("127.0.0.1",$sport); break } catch { Start-Sleep -Milliseconds 100 } }
if (-not $sc.Connected) { Write-Host "FAIL: serial connect"; if (-not $p.HasExited){Stop-Process -Id $p.Id -Force}; exit 1 }
$ss = $sc.GetStream(); $ss.ReadTimeout = 200; $sbuf = New-Object byte[] 8192
$serLog = New-Object System.Text.StringBuilder
function DrainS($ms=300) { $dl=(Get-Date).AddMilliseconds($ms); while((Get-Date) -lt $dl){ try { while($ss.DataAvailable){ $n=$ss.Read($sbuf,0,$sbuf.Length); if($n -gt 0){[void]$serLog.Append([Text.Encoding]::UTF8.GetString($sbuf,0,$n))} } } catch {}; Start-Sleep -Milliseconds 20 } }
DrainS 2500
# enter GUI via English alias "ui" (== Chinese 启动UI); AL_UI in cn_cmds.h
foreach ($line in @("ui")) {
    $b = [System.Text.Encoding]::UTF8.GetBytes($line + "`n")
    $ss.Write($b,0,$b.Length); $ss.Flush(); DrainS 600
}
Start-Sleep -Seconds 2   # let ramfb init + render desktop
foreach ($line in @("about","stat","tasks","help")) {
    $b = [System.Text.Encoding]::UTF8.GetBytes($line + "`n")
    $ss.Write($b,0,$b.Length); $ss.Flush(); DrainS 400
}
Write-Host "----- serial boot log (len=$($serLog.Length)) -----"
Write-Host $serLog.ToString()

Write-Host "[2/3] let it render, then screendump"
Start-Sleep -Seconds 2
$mc = New-Object System.Net.Sockets.TcpClient
for ($i=0; $i -lt 40; $i++) { try { $mc.Connect("127.0.0.1",$mport); break } catch { Start-Sleep -Milliseconds 100 } }
$ms = $mc.GetStream(); $ms.ReadTimeout = 300; $mbuf = New-Object byte[] 8192
function SendM($cmd){ $b=[Text.Encoding]::ASCII.GetBytes($cmd); $ms.Write($b,0,$b.Length); $ms.Flush() }
function ReadM { $sb=New-Object Text.StringBuilder; $dl=(Get-Date).AddMilliseconds(900); while((Get-Date) -lt $dl){ try { while($ms.DataAvailable){ $n=$ms.Read($mbuf,0,$mbuf.Length); [void]$sb.Append([Text.Encoding]::ASCII.GetString($mbuf,0,$n)) } } catch {}; Start-Sleep -Milliseconds 60 }; return $sb.ToString() }
Start-Sleep -Milliseconds 500
[void](ReadM)
Write-Host "----- monitor: xp /32bx 0x44000000 (framebuffer memory) -----"
SendM "xp /32bx 0x44000000`n"
Write-Host (ReadM)
SendM "screendump $ppm`n"
Start-Sleep -Seconds 2
SendM "quit`n"
Start-Sleep -Milliseconds 800
$sc.Close(); $mc.Close()
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }

Write-Host "[3/3] parse PPM and verify phone UI (540x960)"
if (-not (Test-Path $ppm)) { Write-Host "FAIL: no screenshot produced"; if (Test-Path $err) { Get-Content $err }; exit 1 }
$bytes = [System.IO.File]::ReadAllBytes($ppm)
$txt = [Text.Encoding]::ASCII.GetString($bytes)
$m = [regex]::Match($txt, '^P6\s+(\d+)\s+(\d+)\s+(\d+)\s')
if (-not $m.Success) { Write-Host "FAIL: bad PPM header"; exit 1 }
$w=[int]$m.Groups[1].Value; $h=[int]$m.Groups[2].Value; $off=$m.Index+$m.Length
function Pix($x,$y){ $o=$off+($y*$w+$x)*3; return @($bytes[$o],$bytes[$o+1],$bytes[$o+2]) }
function Hex($rgb){ return ("{0:X2}{1:X2}{2:X2}" -f $rgb[0],$rgb[1],$rgb[2]) }
function Div($a,$b){ return [int][math]::Truncate($a/$b) }
# replicate C phone_grad(): 135-deg diagonal 3-stop gradient, integer math (truncating, matches C)
function Grad($x,$y){
  $t = Div ((Div ($x*1000) ($w-1)) + (Div ($y*1000) ($h-1))) 2
  $G0=@(0x0A,0x13,0x27); $G1=@(0x16,0x29,0x4C); $G2=@(0x33,0x51,0x8A)
  if($t -lt 550){ $a=$G0; $b=$G1; $tt=550; $tn=$t } else { $a=$G1; $b=$G2; $tt=450; $tn=$t-550 }
  $r  = $a[0] + (Div (($b[0]-$a[0])*$tn) $tt)
  $g  = $a[1] + (Div (($b[1]-$a[1])*$tn) $tt)
  $bl = $a[2] + (Div (($b[2]-$a[2])*$tn) $tt)
  return @($r,$g,$bl)
}
Write-Host ("PPM: {0}x{1}" -f $w,$h)
$pass = $true
# 1) dimensions must be exactly 540x960
if ($w -ne 540 -or $h -ne 960) { $pass = $false; Write-Host ("  [BAD] dims {0}x{1} != 540x960" -f $w,$h) } else { Write-Host "  [OK] dimensions 540x960" }
# 2) gradient background: 3 sample points must match phone_grad() exactly
foreach ($pt in @(@(5,5), @(270,480), @(530,950))) {
  $x=$pt[0]; $y=$pt[1]
  $got = Pix $x $y; $exp = Grad $x $y
  $ok = ($got[0] -eq $exp[0] -and $got[1] -eq $exp[1] -and $got[2] -eq $exp[2])
  if (-not $ok) { $pass = $false }
  Write-Host ("  [{0}] ({1},{2}) got=#{3} exp=#{4}  gradient bg" -f $(if($ok){'OK'}else{'BAD'}), $x, $y, (Hex $got), (Hex $exp))
}
# 3) big clock rendered: scan clock rect for any pure-white pixel (0xFFFFFF)
$whiteFound = $false
for ($yy=80; $yy -lt 180 -and -not $whiteFound; $yy++) {
  for ($xx=24; $xx -lt 320 -and -not $whiteFound; $xx++) {
    $p = Pix $xx $yy
    if ($p[0] -eq 255 -and $p[1] -eq 255 -and $p[2] -eq 255) { $whiteFound = $true }
  }
}
if ($whiteFound) { Write-Host "  [OK] big clock white pixels present" } else { $pass = $false; Write-Host "  [BAD] no white pixels in clock rect" }
# 4) old desktop must be gone: top row should NOT be the old taskbar color 0x091628
$oldTb = Pix 500 15
if ($oldTb[0] -eq 0x09 -and $oldTb[1] -eq 0x16 -and $oldTb[2] -eq 0x28) { $pass = $false; Write-Host "  [BAD] old taskbar color still present (old UI not replaced)" } else { Write-Host "  [OK] old taskbar color absent (old UI replaced)" }
if ($pass) { Write-Host "PASS: phone UI (540x960) rendering verified" } else { Write-Host "FAIL: pixel mismatch"; exit 1 }
if (Test-Path $err) { $e = Get-Content $err -ErrorAction SilentlyContinue; if ($e) { Write-Host "----- stderr -----" ; $e } }
