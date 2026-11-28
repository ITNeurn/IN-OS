# fault_test.ps1 - inject faults into running scheduler modules and verify:
#   (1) system does NOT hang after killing/hanging running tasks
#   (2) recovery logic reclaims crashed/stuck slots and slots get reused
#   (3) timer IRQ keeps firing (liveness) even in auto demo mode
# Pure ASCII: Chinese assertion strings are built from Unicode codepoints at runtime
# (PowerShell 5.1 mis-decodes UTF-8 Chinese literals in .ps1). Commands use English aliases.
$ErrorActionPreference = "Stop"
$ROOT = $PSScriptRoot
$QEMU = "C:\Program Files\qemu\qemu-system-aarch64.exe"
Set-Location $ROOT
# boot animation frames (extract_frames.py output); only load when present, kernel skips if absent
$fwArgs = @()
if (Test-Path (Join-Path $ROOT "frames.bin")) { $fwArgs = @("-fw_cfg","name=opt/in-os/frames,file=frames.bin") }
$err = Join-Path $ROOT "qemu_fault_err.log"
if (Test-Path $err) { Remove-Item $err }
Get-Process qemu-system-aarch64 -ErrorAction SilentlyContinue | Stop-Process -Force -ErrorAction SilentlyContinue
Start-Sleep -Milliseconds 500

$sport = 4575
Write-Host "[1/3] launch QEMU (serial only)"
$p = Start-Process -FilePath $QEMU `
    -ArgumentList (@("-M","virt","-cpu","cortex-a72","-m","256","-kernel","kernel.elf",
                    "-display","none",
                    "-chardev","socket,id=ser,host=127.0.0.1,port=$sport,server=on,wait=on",
                    "-serial","chardev:ser") + $fwArgs) `
    -RedirectStandardError $err -PassThru -WindowStyle Hidden

$sc = New-Object System.Net.Sockets.TcpClient
for ($i=0; $i -lt 50; $i++) { try { $sc.Connect("127.0.0.1",$sport); break } catch { Start-Sleep -Milliseconds 100 } }
if (-not $sc.Connected) { Write-Host "FAIL: serial connect"; if (-not $p.HasExited){Stop-Process -Id $p.Id -Force}; exit 1 }
$ss = $sc.GetStream(); $ss.ReadTimeout = 200; $sbuf = New-Object byte[] 8192
$serLog = New-Object System.Text.StringBuilder
function DrainS($ms=300) { $dl=(Get-Date).AddMilliseconds($ms); while((Get-Date) -lt $dl){ try { while($ss.DataAvailable){ $n=$ss.Read($sbuf,0,$sbuf.Length); if($n -gt 0){[void]$serLog.Append([Text.Encoding]::UTF8.GetString($sbuf,0,$n))} } } catch {}; Start-Sleep -Milliseconds 15 } }
DrainS 3000   # boot to CLI

Write-Host "[2/3] run fault-injection scenarios"
$script = @(
  "su","init","echo M_READY",
  # S1: kill one running task -> recover -> slot reuse
  "create 1 1 2","create 2 2 2","create 3 3 2",
  "step","step","step","step","step",
  "echo M_S1_BEFORE","tasks","kill 0","echo M_S1_KILLED","tasks",
  "recover","echo M_S1_RECOVERED","tasks","create 9 9 2","echo M_S1_REUSED",
  # S2: hang a task -> recover
  "hang 1","echo M_S2_HUNG","tasks","recover","echo M_S2_RECOVERED",
  # S3: batch kill while running -> liveness -> recover
  "init","create 21 21 2","create 22 22 2","create 23 23 2","create 24 24 2",
  "step","step","step",
  "kill 0","kill 1","kill 2","echo M_S3_ALIVE","recover","echo M_S3_RECOVERED","tasks",
  # S4: auto demo mode -> liveness via IRQ count -> batch kill -> auto recover
  "init","auto","echo M_S4_T0","irq","SLEEP:3000",
  "kill 0","kill 1","kill 2","kill 3","kill 4","kill 5","kill 6","kill 7",
  "SLEEP:2000","echo M_S4_T1","irq","echo M_S4_ALIVE","stop","echo M_S4_STOPPED"
)
foreach ($c in $script) {
  if ($c -like "SLEEP:*") { Start-Sleep -Milliseconds ([int]$c.Substring(6)); continue }
  $b = [Text.Encoding]::UTF8.GetBytes($c + "`n"); $ss.Write($b,0,$b.Length); $ss.Flush(); DrainS 300
}
DrainS 500
$sc.Close()
if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -ErrorAction SilentlyContinue }
$log = $serLog.ToString()
[IO.File]::WriteAllText((Join-Path $ROOT "fault_out.log"), $log, [Text.Encoding]::UTF8)

Write-Host "[3/3] assertions"
# build Chinese assertion substrings from codepoints (script stays ASCII)
function CZ([int[]]$cp){ -join ($cp | ForEach-Object { [char]$_ }) }
$SLOT   = CZ @(0x69FD,0x4F4D)                 # slot (Chinese)
$CRASH  = CZ @(0x5D29,0x6E83,0x6062,0x590D)   # CRASH_RECOVER state name
$STUCK  = CZ @(0x5361,0x6B7B,0x68C0,0x6D4B)   # STUCK_DETECT state name
$RUN    = CZ @(0x8FD0,0x884C,0x4E2D)          # RUNNING state name
$IRQLBL = CZ @(0x4E2D,0x65AD,0x89E6,0x53D1,0x6B21,0x6570)  # "irq trigger count" label
function Sect($m1,$m2){ $i=$log.IndexOf($m1); if($i -lt 0){return ""}; $i+=$m1.Length; if($m2){$j=$log.IndexOf($m2,$i); if($j -lt 0){$j=$log.Length}} else {$j=$log.Length}; return $log.Substring($i,$j-$i) }

$results = @()
function AddRes($name,$ok,$detail){ $script:results += [pscustomobject]@{Name=$name;Ok=$ok;Detail=$detail} }

# liveness: every marker must appear (CLI responded all the way to the end)
$markers = @("M_READY","M_S1_BEFORE","M_S1_KILLED","M_S1_RECOVERED","M_S1_REUSED","M_S2_HUNG","M_S2_RECOVERED","M_S3_ALIVE","M_S3_RECOVERED","M_S4_T0","M_S4_T1","M_S4_ALIVE","M_S4_STOPPED")
$missing = @(); foreach($m in $markers){ if($log.IndexOf($m) -lt 0){ $missing += $m } }
AddRes "no-hang: all stage markers present (CLI responsive to the end)" ($missing.Count -eq 0) ($(if($missing.Count -eq 0){"all 13 markers seen"}else{"missing: "+($missing -join ",")}))

# S1: after kill, the killed slot shows CRASH, others still RUNNING
$s1 = Sect "M_S1_KILLED" "M_S1_RECOVERED"
AddRes "S1 kill: killed slot enters CRASH_RECOVER" ($s1.Contains($CRASH)) ($(if($s1.Contains($CRASH)){"crash state seen"}else{"no crash state"}))
AddRes "S1 kill: other tasks still RUNNING (no cascade hang)" ($s1.Contains($RUN)) ($(if($s1.Contains($RUN)){"running tasks remain"}else{"no running tasks"}))

# S1: slot reuse after recover => create 9 gets slot 0
$s1r = Sect "M_S1_RECOVERED" "M_S1_REUSED"
AddRes "S1 recover+reuse: create 9 reclaims slot 0" ($s1r.Contains($SLOT+"=0")) ($(if($s1r.Contains($SLOT+"=0")){"slot 0 reused"}else{"slot 0 not reused"}))

# S2: hang shows STUCK_DETECT
$s2 = Sect "M_S2_HUNG" "M_S2_RECOVERED"
AddRes "S2 hang: task enters STUCK_DETECT" ($s2.Contains($STUCK)) ($(if($s2.Contains($STUCK)){"stuck state seen"}else{"no stuck state"}))

# S3: liveness after batch kill is covered by M_S3_ALIVE marker (above)

# S4: IRQ count strictly increases across the auto-demo batch-kill window
$s4 = Sect "M_S4_T0" "M_S4_STOPPED"
$mm = [regex]::Matches($s4, ($IRQLBL + '=(\d+)'))
$irqOk = $false; $irqDetail = "irq samples=" + $mm.Count
if ($mm.Count -ge 2) {
  $first = [uint64]$mm[0].Groups[1].Value; $last = [uint64]$mm[$mm.Count-1].Groups[1].Value
  $irqOk = ($last -gt $first); $irqDetail = "irq $first -> $last"
}
AddRes "S4 liveness: timer IRQ count increases during fault window" $irqOk $irqDetail

# no CPU exception/panic anywhere
$noPanic = ($log -notmatch "PANIC") -and ($log -notmatch "Data Abort") -and ($log -notmatch "Alignment") -and ($log -notmatch "Undefined")
AddRes "no CPU exception/panic during fault injection" $noPanic ""

$passCount = 0; foreach($r in $results){ if($r.Ok){$passCount++} }
foreach($r in $results){ Write-Host ("  [{0}] {1}  ({2})" -f $(if($r.Ok){'OK'}else{'BAD'}), $r.Name, $r.Detail) }
Write-Host ("----- {0}/{1} assertions passed -----" -f $passCount, $results.Count)
Write-Host "full serial log saved to fault_out.log"
if (Test-Path $err) { $e = Get-Content $err -ErrorAction SilentlyContinue; if ($e) { Write-Host "----- stderr -----"; $e } }
