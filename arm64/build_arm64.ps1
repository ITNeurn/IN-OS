# build_arm64.ps1 - build AArch64 IN OS kernel + run on QEMU virt feeding cmd.txt
$ErrorActionPreference = "Stop"
$ROOT  = $PSScriptRoot
$BIN   = "C:\Users\PC\AppData\Local\Android\Sdk\ndk\26.3.11579264\toolchains\llvm\prebuilt\windows-x86_64\bin"
$QEMU  = "C:\Program Files\qemu\qemu-system-aarch64.exe"
$CLANG = Join-Path $BIN "clang.exe"
$LD    = Join-Path $BIN "ld.lld.exe"
$OBJ   = Join-Path $BIN "llvm-objcopy.exe"
$CCFLAGS = @("--target=aarch64-none-elf","-ffreestanding","-nostdlib","-nostdinc",
             "-mcpu=cortex-a72","-mgeneral-regs-only","-Wall","-Wextra","-c")

Set-Location $ROOT
# boot animation frames (extract_frames.py output); only load when present, kernel skips if absent
$fwArgs = @()
if (Test-Path (Join-Path $ROOT "frames.bin")) { $fwArgs = @("-fw_cfg","name=opt/in-os/frames,file=frames.bin") }
$objects = @()
function C($src) {
    $o = [System.IO.Path]::GetFileNameWithoutExtension($src) + ".o"
    Write-Host "  CC $src"
    & $CLANG @CCFLAGS $src -o $o
    if ($LASTEXITCODE -ne 0) { throw "compile failed: $src" }
    $script:objects += $o
}

Write-Host "[1/3] compile sources"
C "boot.S"; C "klib.c"; C "sched.c"; C "cli.c"; C "plat_qemu.c"; C "irq.c"; C "kernel.c"; C "gui.c"; C "mmu.c"; C "core_backend.c"; C "core_chain.c"; C "trans_chain.c"; C "user.c"; C "user_asm.S"; C "pkg.c"; C "drv.c"; C "smpboot.c"; C "psci.c"; C "drv_loader.c"; C "input.c"; C "widget.c"; C "wm.c"; C "composite.c"; C "layout.c"; C "widgets.c"; C "ui_main.c"

Write-Host "[2/3] link kernel.elf"
& $LD -T link.ld @objects -o kernel.elf
if ($LASTEXITCODE -ne 0) { throw "link failed" }
& $OBJ -O binary kernel.elf kernel.bin
Write-Host ("  kernel.elf = {0} bytes, kernel.bin = {1} bytes" -f (Get-Item kernel.elf).Length, (Get-Item kernel.bin).Length)

Write-Host "[3/3] run on QEMU virt (serial over TCP, feed cmd.txt)"
$log = Join-Path $ROOT "qemu_out.log"
$err = Join-Path $ROOT "qemu_err.log"
$cmd = Join-Path $ROOT "cmd.txt"
foreach ($f in @($log,$err)) { if (Test-Path $f) { Remove-Item $f } }
$port = 4555
$p = Start-Process -FilePath $QEMU `
    -ArgumentList (@("-M","virt","-cpu","cortex-a72","-m","256","-kernel","kernel.elf","-display","none",
                    "-device","ramfb",
                    "-monitor","none",
                    "-chardev","socket,id=ser,host=127.0.0.1,port=$port,server=on,wait=on",
                    "-serial","chardev:ser") + $fwArgs) `
    -RedirectStandardError $err -PassThru -WindowStyle Hidden

$client = New-Object System.Net.Sockets.TcpClient
for ($i=0; $i -lt 50; $i++) {
    try { $client.Connect("127.0.0.1", $port); break } catch { Start-Sleep -Milliseconds 100 }
}
if (-not $client.Connected) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue; throw "connect to QEMU serial failed" }
$stream = $client.GetStream()
$stream.ReadTimeout = 200
$buf = New-Object byte[] 8192
$sb  = New-Object System.Text.StringBuilder
function Drain {
    while ($stream.DataAvailable) {
        $n = $stream.Read($buf, 0, $buf.Length)
        if ($n -le 0) { break }
        [void]$sb.Append([System.Text.Encoding]::UTF8.GetString($buf, 0, $n))
    }
}
Start-Sleep -Milliseconds 800; Drain   # 等 banner
foreach ($line in Get-Content $cmd -Encoding UTF8) {
    $bytes = [System.Text.Encoding]::UTF8.GetBytes($line + "`n")
    $stream.Write($bytes, 0, $bytes.Length); $stream.Flush()
    Start-Sleep -Milliseconds 400; Drain
}
Start-Sleep -Milliseconds 600; Drain
$client.Close()
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
[System.IO.File]::WriteAllText($log, $sb.ToString(), (New-Object System.Text.UTF8Encoding($false)))
Write-Host "----- QEMU serial output -----"
Get-Content $log
if (Test-Path $err) { $e = Get-Content $err -ErrorAction SilentlyContinue; if ($e) { Write-Host "----- stderr -----" ; $e } }
