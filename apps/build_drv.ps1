# build_drv.ps1 - build a DRVP driver package from a position-independent .S source.
# Usage:  powershell -ExecutionPolicy Bypass -File build_drv.ps1 <name>
# Output: <name>.drvp next to <name>.S in this folder
# Pure ASCII source.
$ErrorActionPreference = "Stop"

if ($args.Count -lt 1) { Write-Host "usage: build_drv.ps1 <name>"; exit 1 }
$name = $args[0]
$appDir = $PSScriptRoot; if (-not $appDir) { $appDir = Split-Path -Parent $MyInvocation.MyCommand.Path }

$src = Join-Path $appDir ($name + ".S")
if (-not (Test-Path $src)) { Write-Host "FAIL: source not found: $src"; exit 1 }

$NDK = "C:\Users\PC\AppData\Local\Android\Sdk\ndk\26.3.11579264\toolchains\llvm\prebuilt\windows-x86_64\bin"
$CLANG  = Join-Path $NDK "clang.exe"
$LD     = Join-Path $NDK "ld.lld.exe"
$OBJCOPY= Join-Path $NDK "llvm-objcopy.exe"
foreach ($t in @($CLANG,$LD,$OBJCOPY)) { if (-not (Test-Path $t)) { Write-Host "FAIL: toolchain missing: $t"; exit 1 } }

$work = Join-Path $env:TEMP ("inos_drv_" + $name)
New-Item -ItemType Directory -Force -Path $work | Out-Null
$obj = Join-Path $work ($name + ".o")
$elf = Join-Path $work ($name + ".elf")
$bin = Join-Path $work ($name + ".bin")
$out = Join-Path $appDir ($name + ".drvp")

Write-Host "[1/4] compile (PIC, -fpie)"
# 位置无关: -fpie + 不依赖绝对地址 (代码内用 adr/adr 相对寻址)
& $CLANG --target=aarch64-none-elf -ffreestanding -nostdlib -mcpu=cortex-a72 -mgeneral-regs-only -fpie -c $src -o $obj
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL: compile"; exit 1 }

Write-Host "[2/4] link (base 0, entry = drv_entry)"
& $LD -Ttext=0 $obj -o $elf
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL: link"; exit 1 }

Write-Host "[3/4] extract raw payload"
& $OBJCOPY -O binary $elf $bin
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL: objcopy"; exit 1 }

$payload = [System.IO.File]::ReadAllBytes($bin)
if ($payload.Length -gt 2048) { Write-Host "FAIL: payload $($payload.Length) > 2048"; exit 1 }
if ($payload.Length -eq 0)   { Write-Host "FAIL: empty payload"; exit 1 }

Write-Host "[4/4] wrap DRVP (magic + be32 len + payload)"
$pkg = New-Object byte[] ($payload.Length + 8)
$pkg[0] = [byte][char]'D'; $pkg[1] = [byte][char]'R'; $pkg[2] = [byte][char]'V'; $pkg[3] = [byte][char]'P'
$len = [BitConverter]::GetBytes([uint32]$payload.Length)
[Array]::Reverse($len)
[Array]::Copy($len, 0, $pkg, 4, 4)
[Array]::Copy($payload, 0, $pkg, 8, $payload.Length)
[System.IO.File]::WriteAllBytes($out, $pkg)

Write-Host ""
Write-Host ("OK: " + $out)
Write-Host ("     total " + $pkg.Length + " bytes (payload " + $payload.Length + ")")
Write-Host "Install on IN-OS serial console:"
Write-Host ("  su")
Write-Host ("  install " + $name)
Write-Host ("  # send 4-byte big-endian total_len + this file's bytes")
Write-Host ("  drvload " + $name)
