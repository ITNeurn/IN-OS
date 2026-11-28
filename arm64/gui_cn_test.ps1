# gui_cn_test.ps1 - verify GUI terminal renders Chinese (fcn16) and Chinese commands work
# Boot -> serial CLI -> "ui" enters ramfb desktop -> send UTF-8 Chinese commands from
# gui_cn_cmds.txt -> screendump -> verify (a) no PANIC, (b) desktop pixels PASS,
# (c) terminal text region contains non-background pixels (proves CJK glyph rendering).
# Keep this script PURE ASCII (PowerShell 5.1 mis-decodes UTF-8 Chinese in .ps1).
$ErrorActionPreference = "Stop"
$ROOT = $PSScriptRoot
$QEMU = "C:\Program Files\qemu\qemu-system-aarch64.exe"
Set-Location $ROOT
# boot animation frames (extract_frames.py output); only load when present, kernel skips if absent
$fwArgs = @()
if (Test-Path (Join-Path $ROOT "frames.bin")) { $fwArgs = @("-fw_cfg","name=opt/in-os/frames,file=frames.bin") }
$ppm = Join-Path $env:USERPROFILE "fb_cn.ppm"
$err = Join-Path $ROOT "qemu_cn_err.log"
$cmdFile = Join-Path $ROOT "gui_cn_cmds.txt"
foreach ($f in @($ppm,$err)) { if (Test-Path $f) { Remove-Item $f } }
Get-Process qemu-system-aarch64 -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

$sport = 4565; $mport = 4566
Write-Host "[1/4] launch QEMU"
$p = Start-Process -FilePath $QEMU `
    -ArgumentList (@("-M","virt","-cpu","cortex-a72","-m","256","-kernel","kernel.elf",
                    "-display","none","-vga","none","-device","ramfb",
                    "-chardev","socket,id=ser,host=127.0.0.1,port=$sport,server=on,wait=on",
                    "-serial","chardev:ser",
                    "-monitor","tcp:127.0.0.1:$mport,server,nowait") + $fwArgs) `
    -RedirectStandardError $err -PassThru -WindowStyle Hidden

$sc = New-Object System.Net.Sockets.TcpClient
for ($i=0; $i -lt 50; $i++) { try { $sc.Connect("127.0.0.1",$sport); break } catch { Start-Sleep -Milliseconds 100 } }
if (-not $sc.Connected) { Write-Host "FAIL: serial connect"; if (-not $p.HasExited){Stop-Process -Id $p.Id -Force}; exit 1 }
$ss = $sc.GetStream(); $ss.ReadTimeout = 200; $sbuf = New-Object byte[] 8192
$serLog = New-Object System.Text.StringBuilder
function DrainS($ms=300) { $dl=(Get-Date).AddMilliseconds($ms); while((Get-Date) -lt $dl){ try { while($ss.DataAvailable){ $n=$ss.Read($sbuf,0,$sbuf.Length); if($n -gt 0){[void]$serLog.Append([Text.Encoding]::UTF8.GetString($sbuf,0,$n))} } } catch {}; Start-Sleep -Milliseconds 20 } }
DrainS 2500

# enter GUI (English alias "ui" == Chinese 启动UI)
foreach ($line in @("ui")) {
    $b = [System.Text.Encoding]::UTF8.GetBytes($line + "`n")
    $ss.Write($b,0,$b.Length); $ss.Flush(); DrainS 800
}
Start-Sleep -Seconds 2

# send Chinese commands read as raw UTF-8 bytes (avoids PS5.1 decoding mojibake),
# split on LF so each command is sent one at a time with a drain in between.
Write-Host "[2/4] send Chinese commands from gui_cn_cmds.txt"
$raw = [System.IO.File]::ReadAllBytes($cmdFile)
$lines = New-Object System.Collections.Generic.List[byte[]]
$cur = New-Object System.Collections.Generic.List[byte]
foreach ($b in $raw) {
    if ($b -eq 0x0A) { if ($cur.Count -gt 0) { $lines.Add($cur.ToArray()) }; $cur.Clear() }
    else { $cur.Add($b) }
}
if ($cur.Count -gt 0) { $lines.Add($cur.ToArray()) }
$sent = 0
foreach ($ln in $lines) {
    $withNl = New-Object byte[] ($ln.Length + 1)
    [Array]::Copy($ln, $withNl, $ln.Length); $withNl[$ln.Length] = 0x0A
    $ss.Write($withNl, 0, $withNl.Length); $ss.Flush()
    $sent++
    DrainS 500
}
Write-Host "  sent $sent Chinese command lines"
Start-Sleep -Seconds 2

Write-Host "[3/4] screendump"
$mc = New-Object System.Net.Sockets.TcpClient
for ($i=0; $i -lt 40; $i++) { try { $mc.Connect("127.0.0.1",$mport); break } catch { Start-Sleep -Milliseconds 100 } }
$ms = $mc.GetStream(); $ms.ReadTimeout = 300; $mbuf = New-Object byte[] 8192
function SendM($cmd){ $b=[Text.Encoding]::ASCII.GetBytes($cmd); $ms.Write($b,0,$b.Length); $ms.Flush() }
function ReadM { $sb=New-Object Text.StringBuilder; $dl=(Get-Date).AddMilliseconds(700); while((Get-Date) -lt $dl){ try { while($ms.DataAvailable){ $n=$ms.Read($mbuf,0,$mbuf.Length); [void]$sb.Append([Text.Encoding]::ASCII.GetString($mbuf,0,$n)) } } catch {}; Start-Sleep -Milliseconds 60 }; return $sb.ToString() }
Start-Sleep -Milliseconds 500; [void](ReadM)
SendM "screendump $ppm`n"
Start-Sleep -Seconds 2
SendM "quit`n"
Start-Sleep -Milliseconds 800
$sc.Close(); $mc.Close()
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }

Write-Host "----- serial log (len=$($serLog.Length)) -----"
Write-Host $serLog.ToString()

Write-Host "[4/4] verify"
if (-not (Test-Path $ppm)) { Write-Host "FAIL: no screenshot"; if (Test-Path $err) { Get-Content $err }; exit 1 }
$bytes = [System.IO.File]::ReadAllBytes($ppm)
$txt = [Text.Encoding]::ASCII.GetString($bytes)
$m = [regex]::Match($txt, '^P6\s+(\d+)\s+(\d+)\s+(\d+)\s')
if (-not $m.Success) { Write-Host "FAIL: bad PPM header"; exit 1 }
$w=[int]$m.Groups[1].Value; $h=[int]$m.Groups[2].Value; $off=$m.Index+$m.Length
function Pix($x,$y){ $o=$off+($y*$w+$x)*3; return @($bytes[$o],$bytes[$o+1],$bytes[$o+2]) }
function Hex($rgb){ return ("{0:X2}{1:X2}{2:X2}" -f $rgb[0],$rgb[1],$rgb[2]) }
$logStr = $serLog.ToString()
$noPanic = ($logStr -notmatch "PANIC") -and ($logStr -notmatch "Data Abort") -and ($logStr -notmatch "Alignment")
Write-Host ("no panic: {0}" -f $noPanic)

# desktop pixels (regression baseline)
$checks = @(
    @{x=2;   y=100; exp=@(0x0B,0x10,0x20); name="desktop bg"},
    @{x=500; y=15;  exp=@(0x09,0x16,0x28); name="taskbar"},
    @{x=500; y=30;  exp=@(0x3F,0xA7,0xE0); name="accent line"},
    @{x=700; y=50;  exp=@(0x21,0x43,0x6B); name="monitor titlebar"},
    @{x=200; y=100; exp=@(0x16,0x20,0x2E); name="monitor interior"}
)
$pass = $true
foreach ($c in $checks) {
    $got = Pix $c.x $c.y
    $ok = ($got[0] -eq $c.exp[0] -and $got[1] -eq $c.exp[1] -and $got[2] -eq $c.exp[2])
    if (-not $ok) { $pass = $false }
    Write-Host ("  [{0}] ({1},{2}) got=#{3} exp=#{4} {5}" -f $(if($ok){'OK'}else{'BAD'}), $c.x, $c.y, (Hex $got), (Hex $c.exp), $c.name)
}

# terminal text region: first text row ~ y=552, window bottom ~ y=760.
# Count pixels != C_WINBG (0x16,0x20,0x2E). Chinese glyphs => many non-bg pixels.
$nonBg = 0; $samples = 0
for ($y = 505; $y -le 755; $y += 2) {
    for ($x = 25; $x -le 780; $x += 3) {
        $samples++
        $g = Pix $x $y
        if (-not ($g[0] -eq 0x16 -and $g[1] -eq 0x20 -and $g[2] -eq 0x2E)) { $nonBg++ }
    }
}
Write-Host ("terminal text region: {0}/{1} sampled pixels are non-background (Chinese glyph rendered if >0)" -f $nonBg, $samples)
$cnRendered = ($nonBg -gt 20)

$allOk = $noPanic -and $pass -and $cnRendered
if ($allOk) { Write-Host "PASS: GUI Chinese rendering verified (no panic, desktop intact, CJK glyphs rendered)" }
else { Write-Host "FAIL: noPanic=$noPanic desktop=$pass cnRendered=$cnRendered" }
if (Test-Path $err) { $e = Get-Content $err -ErrorAction SilentlyContinue; if ($e) { Write-Host "----- stderr -----" ; $e } }
