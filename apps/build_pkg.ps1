# build_pkg.ps1 - build an IN-OS EL0 source file into an INPK package.
# Usage:  powershell -ExecutionPolicy Bypass -File build_pkg.ps1 <name>
#        e.g.  build_pkg.ps1 dtop
# Output: <name>.inpk next to the source (<name>.S in this folder)
# Pure ASCII source (PS 5.1 GBK decode safety).
$ErrorActionPreference = "Stop"

if ($args.Count -lt 1) {
    Write-Host "usage: build_pkg.ps1 <name>   (e.g. build_pkg.ps1 dtop)"
    exit 1
}
$name = $args[0]
$appDir = $PSScriptRoot
if (-not $appDir) { $appDir = Split-Path -Parent $MyInvocation.MyCommand.Path }

$src = Join-Path $appDir ($name + ".S")
if (-not (Test-Path $src)) { Write-Host "FAIL: source not found: $src"; exit 1 }

$NDK = "C:\Users\PC\AppData\Local\Android\Sdk\ndk\26.3.11579264\toolchains\llvm\prebuilt\windows-x86_64\bin"
$CLANG = Join-Path $NDK "clang.exe"
$LD    = Join-Path $NDK "ld.lld.exe"
$OBJCOPY = Join-Path $NDK "llvm-objcopy.exe"
foreach ($t in @($CLANG,$LD,$OBJCOPY)) { if (-not (Test-Path $t)) { Write-Host "FAIL: toolchain missing: $t"; exit 1 } }

$work = Join-Path $env:TEMP ("inos_pkg_" + $name)
New-Item -ItemType Directory -Force -Path $work | Out-Null
$obj  = Join-Path $work ($name + ".o")
$elf  = Join-Path $work ($name + ".elf")
$bin  = Join-Path $work ($name + ".bin")
$out  = Join-Path $appDir ($name + ".inpk")

Write-Host "[1/4] compile $src"
& $CLANG --target=aarch64-none-elf -ffreestanding -nostdlib -mcpu=cortex-a72 -mgeneral-regs-only -c $src -o $obj
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL: compile"; exit 1 }

Write-Host "[2/4] link (entry 0x80001000)"
& $LD -Ttext=0x80001000 $obj -o $elf
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL: link"; exit 1 }

Write-Host "[3/4] extract raw binary payload"
& $OBJCOPY -O binary $elf $bin
if ($LASTEXITCODE -ne 0) { Write-Host "FAIL: objcopy"; exit 1 }

$payload = [System.IO.File]::ReadAllBytes($bin)
if ($payload.Length -gt 4096) { Write-Host "FAIL: payload $($payload.Length) > 4096"; exit 1 }
if ($payload.Length -eq 0)   { Write-Host "FAIL: empty payload"; exit 1 }

Write-Host "[4/4] wrap INPK (magic + be32 len + payload)"
$pkg = New-Object byte[] ($payload.Length + 8)
$pkg[0] = [byte][char]'I'; $pkg[1] = [byte][char]'N'; $pkg[2] = [byte][char]'P'; $pkg[3] = [byte][char]'K'
$len = [BitConverter]::GetBytes([uint32]$payload.Length)
[Array]::Reverse($len)   # big-endian
[Array]::Copy($len, 0, $pkg, 4, 4)
[Array]::Copy($payload, 0, $pkg, 8, $payload.Length)
[System.IO.File]::WriteAllBytes($out, $pkg)

Write-Host ""
Write-Host ("OK: " + $out)
Write-Host ("     total " + $pkg.Length + " bytes (payload " + $payload.Length + ")")
Write-Host ""
Write-Host "Install on IN-OS serial console:"
Write-Host ("  su")
Write-Host ("  install " + $name + " <type>")
Write-Host "  # then send this file's bytes (4-byte big-endian total_len header + package body)"
