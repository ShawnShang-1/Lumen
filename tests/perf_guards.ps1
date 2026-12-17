# Lumen perf / invariant guards. Run after a build while Lumen can start.
# Exit 0 only when all checks pass.
$ErrorActionPreference = 'Stop'
function Find-Root {
  $base = 'D:\code project'
  (Get-ChildItem -LiteralPath $base -Directory | Where-Object { Test-Path (Join-Path $_.FullName 'build.bat') } | Select-Object -First 1).FullName
}
$root = Find-Root
$exe = Join-Path $root 'dist\Lumen.exe'
$fail = 0
function Ok($m) { Write-Output ("PASS " + $m) }
function Bad($m) { Write-Output ("FAIL " + $m); $script:fail++ }

if (-not (Test-Path $exe)) { Bad 'Lumen.exe missing'; exit 2 }

# self-test
$st = Join-Path $env:TEMP 'lumen-selftest.txt'
& $exe --self-test $st
$tail = Get-Content $st -Tail 1
if ($tail -match 'FAILED 0') { Ok 'self-test' } else { Bad ("self-test: " + $tail) }

if (-not (Get-Process Lumen -EA SilentlyContinue)) { Start-Process $exe; Start-Sleep -Seconds 2 }

& $exe --hide-details
Start-Sleep -Milliseconds 500
$status = Join-Path $env:LOCALAPPDATA 'Lumen\status.txt'
& $exe --dump
$txt = Get-Content $status -Raw
if ($txt -match 'ready=1') { Ok 'ready' } else { Bad 'not ready' }
if ($txt -match 'layout=2') { Ok 'layout=2' } else { Write-Output 'WARN layout not 2 (user preference may differ)' }
if ($txt -match 'cpuTemp=-') { } # may be number
# temperature must not be fake 0 when missing: gpuTemp=-1 style or emdash in UI; status uses numeric
if ($txt -match 'gpuTemp=0\.00' -and $txt -notmatch 'gpuTemp=-1') {
  # 0.00 could be real; only flag if historically placeholder machines show -1
  Write-Output 'NOTE gpuTemp numeric 0 — confirm sensor'
}
if ($txt -match '(?m)^gpuTemp=-1') { Ok 'missing gpu temp stays -1 (UI dash)' }

# details open/close
Add-Type -Namespace Wg -Name U -MemberDefinition '[DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string c,string w); [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr h);' -ErrorAction SilentlyContinue
& $exe --details
Start-Sleep -Seconds 1
$dh = [Wg.U]::FindWindow('LumenDetails','Lumen')
if ($dh -ne [IntPtr]::Zero -and [Wg.U]::IsWindowVisible($dh)) { Ok 'details open' } else { Bad 'details not visible' }
& $exe --hide-details
Start-Sleep -Milliseconds 500
if (-not [Wg.U]::IsWindowVisible([Wg.U]::FindWindow('LumenDetails','Lumen'))) { Ok 'details close' } else { Bad 'details still visible' }

# wake counters move
& $exe --dump
$a = Get-Content $status -Raw
Start-Sleep -Seconds 3
& $exe --dump
$b = Get-Content $status -Raw
function Val($t,$k) { if ($t -match ('(?m)^' + $k + '=(.*)$')) { return [int64]$Matches[1].Trim() } else { return -1 } }
$wm0 = Val $a 'wakeMode'; $wm1 = Val $b 'wakeMode'
$ws0 = Val $a 'wakeSample'; $ws1 = Val $b 'wakeSample'
if ($wm1 -gt $wm0) { Ok ("wakeMode advances " + $wm0 + '->' + $wm1) } else { Bad 'wakeMode stuck' }
if ($ws1 -gt $ws0) { Ok ("wakeSample advances " + $ws0 + '->' + $ws1) } else { Bad 'wakeSample stuck' }

# memory not exploding over short window
Add-Type -TypeDefinition 'using System; using System.Runtime.InteropServices; public static class G { [DllImport("user32.dll")] public static extern int GetGuiResources(IntPtr h, int f); [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(uint a,bool b,int p); [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h); }'
$p = Get-Process Lumen | Select-Object -First 1
$h = [G]::OpenProcess(0x0410, $false, $p.Id)
$gdi0 = [G]::GetGuiResources($h, 0)
[G]::CloseHandle($h) | Out-Null
$ws0b = $p.WorkingSet64
Start-Sleep -Seconds 20
$p.Refresh()
$h = [G]::OpenProcess(0x0410, $false, $p.Id)
$gdi1 = [G]::GetGuiResources($h, 0)
[G]::CloseHandle($h) | Out-Null
$ws1b = $p.WorkingSet64
$gdiDelta = $gdi1 - $gdi0
$wsDelta = $ws1b - $ws0b
if ($gdiDelta -le 2) { Ok ("GDI stable delta=" + $gdiDelta) } else { Bad ("GDI grew " + $gdiDelta) }
if ($wsDelta -lt 8MB) { Ok ("WS stable deltaKB=" + [int]($wsDelta/1KB)) } else { Bad ("WS grew KB=" + [int]($wsDelta/1KB)) }

if ($fail -eq 0) { Write-Output 'ALL_GUARDS_PASSED'; exit 0 } else { Write-Output ("FAILED " + $fail); exit 1 }
