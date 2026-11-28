# tolerance_test.ps1 - run the fault-tolerance campaign inside the arm64 kernel and assert results
# Scenario coverage (all real, via the repaired core modules + real RAM backends):
#   S1 memory corruption -> snapshot restore (byte-exact, N rounds, randomized corruption)
#   S2 snapshot bit-flip -> CRC detects, bad block skipped, good block restored
#   S3 batch kill/hang -> recover reclaims exactly the faulted slots
#   S4 watchdog real thresholds (timeout -> crash, deadlock -> stuck)
#   S5 task pool exhaustion -> graceful failure
#   S6 freeze storm -> only frozen tasks pause
# Pure ASCII on purpose (PowerShell 5.1 mis-decodes UTF-8 Chinese literals in .ps1).
param([int]$Rounds = 20)
$ErrorActionPreference = "Stop"
$ROOT  = $PSScriptRoot
$QEMU  = "C:\Program Files\qemu\qemu-system-aarch64.exe"
Set-Location $ROOT
# boot animation frames (extract_frames.py output); only load when present, kernel skips if absent
$fwArgs = @()
if (Test-Path (Join-Path $ROOT "frames.bin")) { $fwArgs = @("-fw_cfg","name=opt/in-os/frames,file=frames.bin") }
$err = Join-Path $ROOT "qemu_tol_err.log"
if (Test-Path $err) { Remove-Item $err }
Get-Process qemu-system-aarch64 -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

$port = 4595
Write-Host "[1/3] launch QEMU"
$p = Start-Process -FilePath $QEMU `
    -ArgumentList (@("-M","virt","-cpu","cortex-a72","-m","256","-kernel","kernel.elf",
                    "-display","none","-monitor","none",
                    "-chardev","socket,id=ser,host=127.0.0.1,port=$port,server=on,wait=on",
                    "-serial","chardev:ser") + $fwArgs) `
    -RedirectStandardError $err -PassThru -WindowStyle Hidden

$sc = New-Object System.Net.Sockets.TcpClient
for ($i=0; $i -lt 50; $i++) { try { $sc.Connect("127.0.0.1",$port); break } catch { Start-Sleep -Milliseconds 100 } }
if (-not $sc.Connected) { Write-Host "FAIL: serial connect"; if (-not $p.HasExited){Stop-Process -Id $p.Id -Force}; exit 1 }
$ss = $sc.GetStream(); $ss.ReadTimeout = 200; $buf = New-Object byte[] 8192
$sb = New-Object System.Text.StringBuilder
function DrainS($ms=300) { $dl=(Get-Date).AddMilliseconds($ms); while((Get-Date) -lt $dl){ try { while($ss.DataAvailable){ $n=$ss.Read($buf,0,$buf.Length); if($n -gt 0){[void]$sb.Append([Text.Encoding]::UTF8.GetString($buf,0,$n))} } } catch {}; Start-Sleep -Milliseconds 15 } }
function Send($line){ $b=[Text.Encoding]::UTF8.GetBytes($line+"`n"); $ss.Write($b,0,$b.Length); $ss.Flush(); DrainS 350 }

DrainS 3000
Write-Host "[2/3] run fault-tolerance campaign"
Send "su"
Send "stress $Rounds"
DrainS 4000
$sc.Close()
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
$log = $sb.ToString()
[IO.File]::WriteAllText((Join-Path $ROOT "tolerance_out.log"), $log, [Text.Encoding]::UTF8)

Write-Host "[3/3] assertions"
$okCount   = ([regex]::Matches($log, "\[OK\]")).Count
$failCount = ([regex]::Matches($log, "\[FAIL\]")).Count
$panic     = ($log -match "PANIC") -or ($log -match "Data Abort") -or ($log -match "Undefined") -or ($log -match "Alignment")
$results = @()
$results += [pscustomobject]@{Name="no CPU exception/panic"; Ok=(-not $panic); Detail=""}
$results += [pscustomobject]@{Name="all scenarios OK (expect 13)"; Ok=($okCount -eq 13); Detail="OK=$okCount"}
$results += [pscustomobject]@{Name="no FAIL items"; Ok=($failCount -eq 0); Detail="FAIL=$failCount"}
$pass = 0; foreach($r in $results){ if($r.Ok){$pass++} }
foreach($r in $results){ Write-Host ("  [{0}] {1}  ({2})" -f $(if($r.Ok){'OK'}else{'BAD'}), $r.Name, $r.Detail) }
Write-Host ("----- {0}/{1} checks passed -----" -f $pass, $results.Count)
Write-Host "----- serial log -----"
Write-Host $log
if (Test-Path $err) { $e = Get-Content $err -ErrorAction SilentlyContinue; if ($e) { Write-Host "----- stderr -----"; $e } }
