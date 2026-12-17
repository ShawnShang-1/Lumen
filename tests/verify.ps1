# Regression checks for Lumen. Each assertion is a bug that already happened
# or a behavior the desktop/game modes must keep.
$ErrorActionPreference = "Continue"
$root = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$exe = Join-Path $root "dist\Lumen.exe"
$game = Join-Path $root "dist\LumenTestGame.exe"
$shot = Join-Path $root "docs\shots"
New-Item -ItemType Directory -Force -Path $shot | Out-Null
$fail = New-Object System.Collections.Generic.List[string]
function Assert($cond, $name) {
    if ($cond) { Write-Output "PASS $name" }
    else { Write-Output "FAIL $name"; $script:fail.Add($name) }
}
Add-Type -AssemblyName System.Drawing, System.Windows.Forms
Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public class LumenHit {
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X; public int Y; }
  [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr h, StringBuilder s, int n);
  [DllImport("user32.dll")] public static extern int GetGuiResources(IntPtr h, int flags);
  [DllImport("kernel32.dll")] public static extern IntPtr OpenProcess(uint a, bool b, int pid);
  [DllImport("kernel32.dll")] public static extern bool CloseHandle(IntPtr h);
  public static string At(int x, int y) {
    POINT p; p.X = x; p.Y = y;
    var s = new StringBuilder(128);
    GetClassName(WindowFromPoint(p), s, 128);
    return s.ToString();
  }
  public static int Gdi(int pid) {
    var h = OpenProcess(0x1000, false, pid);
    int n = GetGuiResources(h, 0);
    CloseHandle(h);
    return n;
  }
}
"@

function Status {
    & $exe --dump | Out-Null
    $map = @{}
    Get-Content "$env:LOCALAPPDATA\Lumen\status.txt" | ForEach-Object {
        $i = $_.IndexOf("=")
        if ($i -gt 0) { $map[$_.Substring(0, $i)] = $_.Substring($i + 1) }
    }
    return $map
}
function Assert-BesideIcons($s, $name) {
    $w = $s.widget.Split(",")
    $c = $s.clock.Split(",")
    $right = [int]$w[0] + [int]$w[2]
    $notify = [int]$s.iconsL
    $pagerL = [int]$s.pagerL
    $gap = $notify - $right
    Assert ($gap -ge 0 -and $gap -le 8) "$name widget is immediately left of the tray icons (gap=$gap notifyL=$notify widgetR=$right)"
    Assert ($pagerL -ge $right - 2) "$name sound and network stay to the right of the widget (pagerL=$pagerL widgetR=$right)"
    Assert ([int]$c[0] -ge $pagerL) "$name clock stays to the right of the icons (clock=$($c[0]) pagerL=$pagerL)"
}
function Shot($name) {
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    Add-Type -AssemblyName System.Windows.Forms
    $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
    $path = Join-Path $shot $name
    $bmp.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}

# Self-test of the pure rules, including the embed idempotence bug.
& $exe --self-test (Join-Path $shot "selftest.txt") | Out-Null
$self = Get-Content (Join-Path $shot "selftest.txt") -Tail 1
Assert ($self -eq "FAILED 0") "logic self-test"

Get-Process Lumen -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Milliseconds 400
Start-Process $exe -ArgumentList "--watch" | Out-Null
Start-Sleep -Seconds 2
& $exe --layout 2 | Out-Null
Start-Sleep -Milliseconds 600
$s = Status
Assert ($s.layout -eq "2") "default page under test is quiet (layout=$($s.layout))"
Assert-BesideIcons $s "desktop"
Assert ([int]$s.deskR -ge 1000) "show-desktop button stays at the screen edge"
Assert ($s.widgetVisible -eq "1") "widget visible on the desktop"
Assert ($s.cpuTemp -eq "-1.00" -or [double]$s.cpuTemp -lt 0) "missing temperature is not reported as zero"
Shot "desktop-widget.png"
$w = $s.widget.Split(",")
$cx = [int]$w[0] + [int]([int]$w[2] / 2)
$cy = [int]$w[1] + [int]([int]$w[3] / 2)
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class LumenClick {
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, uint dx, uint dy, uint d, int e);
}
"@
[LumenClick]::SetCursorPos($cx, $cy) | Out-Null
Start-Sleep -Milliseconds 100
[LumenClick]::mouse_event(2, 0, 0, 0, 0)
Start-Sleep -Milliseconds 40
[LumenClick]::mouse_event(4, 0, 0, 0, 0)
Start-Sleep -Milliseconds 500
$s = Status
Assert ($s.detailsVisible -eq "1") "clicking the widget opens details (at $cx,$cy details=$($s.detailsVisible))"
& $exe --hide-details | Out-Null

# Details layouts. Layout 0 used to clip the CPU name and draw the footer over the last process.
& $exe --details | Out-Null
Start-Sleep -Seconds 1
0..4 | ForEach-Object {
    & $exe --layout $_ | Out-Null
    Start-Sleep -Milliseconds 250
    $bmpPath = Join-Path $shot ("layout{0}.bmp" -f $_)
    & $exe --shot-details $bmpPath | Out-Null
    Assert (Test-Path $bmpPath) "layout $_ screenshot"
    if (Test-Path $bmpPath) {
        $img = New-Object System.Drawing.Bitmap $bmpPath
        $img.Save((Join-Path $shot ("layout{0}.png" -f $_)), [System.Drawing.Imaging.ImageFormat]::Png)
        $px = $img.GetPixel([int]($img.Width / 2), [int]($img.Height / 2))
        $wall = ($px.B -gt 150 -and $px.B -gt ($px.R + 40) -and $px.G -gt 70)
        Assert (-not $wall) "layout $_ details is the panel, not the wallpaper (center=$($px.R),$($px.G),$($px.B))"
        Assert ($img.Width -gt 300 -and $img.Height -gt 400) "layout $_ has a real window"
        $img.Dispose()
    }
}
& $exe --hide-details | Out-Null

# The paper screenshot used to save the zero-width sample (every process 0%,
# still in enumeration order) while a later dump looked sorted. The list file
# is written in the same call that saves the bitmap, before the timer can run.
$spinProc = Start-Process -FilePath "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" -ArgumentList "-NoProfile","-Command","`$n=0; while(`$n -lt 250000000){ `$n++ }" -WindowStyle Hidden -PassThru
Start-Sleep -Milliseconds 300
& $exe --layout 0 | Out-Null
$paperBmp = Join-Path $shot "paper-details.bmp"
$paperList = Join-Path $shot "paper-details.procs.txt"
if (Test-Path $paperList) { Remove-Item $paperList -Force }
& $exe --shot-details $paperBmp | Out-Null
Assert (Test-Path $paperBmp) "paper details bitmap was saved"
Assert (Test-Path $paperList) "paper process list was saved with the bitmap"
$list = @{}
if (Test-Path $paperList) {
    Get-Content $paperList | ForEach-Object {
        $i = $_.IndexOf("=")
        if ($i -gt 0) { $list[$_.Substring(0, $i)] = $_.Substring($i + 1) }
    }
}
$cpus = @()
$names = @()
0..15 | ForEach-Object {
    $k = "proc$_"
    if ($list.ContainsKey($k) -and $list[$k]) {
        $parts = $list[$k].Split("`t")
        if ($parts.Length -ge 2) {
            $names += $parts[0]
            $cpus += [double]$parts[1]
        }
    }
}
$sortedOk = $true
for ($i = 1; $i -lt $cpus.Count; $i++) {
    if ($cpus[$i] -gt ($cpus[$i - 1] + 0.05)) { $sortedOk = $false }
}
$maxCpu = 0.0
if ($cpus.Count) { $maxCpu = ($cpus | Measure-Object -Maximum).Maximum }
$shown = ""
if ($names.Count -gt 0) {
    $shown = (0..($names.Count - 1) | ForEach-Object { "{0} {1:N2}%" -f $names[$_], $cpus[$_] }) -join ", "
}
Assert ($list.layout -eq "0" -and $list.module -eq "0") "paper details shot is layout 0 (layout=$($list.layout) module=$($list.module))"
Assert ([int]$list.windowMs -ge 400) "paper details shot waited for a real CPU window (windowMs=$($list.windowMs))"
Assert ($cpus.Count -ge 3 -and $sortedOk) "paper screenshot list is sorted by CPU descending ($shown)"
Assert ($maxCpu -gt 0) "paper screenshot list is not all zero while a process is busy (max=$maxCpu)"
if ($spinProc -and -not $spinProc.HasExited) { Stop-Process -Id $spinProc.Id -Force -ErrorAction SilentlyContinue }
$s = Status
$sys = Get-Process -Id 4
$regp = @(Get-Process -Name Registry) | Select-Object -First 1
$sysDelta = [math]::Abs([int64]$s.systemWs - [int64]$sys.WorkingSet64)
$regDelta = [math]::Abs([int64]$s.registryWs - [int64]$regp.WorkingSet64)
$regTol = [math]::Max(4MB, [int64]($regp.WorkingSet64 * 0.2))
Assert ($sysDelta -le 1MB) "System working set matches PowerShell (lumen=$($s.systemWs) powershell=$($sys.WorkingSet64))"
Assert ($regDelta -le $regTol) "Registry working set matches PowerShell (lumen=$($s.registryWs) powershell=$($regp.WorkingSet64))"
@(
    "System pid=4 lumen=$($s.systemWs) powershellWorkingSet=$($sys.WorkingSet64) private=$($sys.PrivateMemorySize64) delta=$sysDelta",
    "Registry pid=$($regp.Id) lumen=$($s.registryWs) powershellWorkingSet=$($regp.WorkingSet64) private=$($regp.PrivateMemorySize64) delta=$regDelta"
) | Set-Content -Path (Join-Path $shot "memory-check.txt") -Encoding ascii
& $exe --hide-details | Out-Null

& $exe --layout 2 | Out-Null
Start-Sleep -Milliseconds 300
# A borderless game that never becomes foreground must still raise the bar.
# Click-through must land on the game, not the bar.
$log = Join-Path $shot "d3d-borderless.log"
$proc = Start-Process $game -ArgumentList "--seconds","8","--topmost-after","3","--log",$log -PassThru
Start-Sleep -Seconds 2
$s = Status
Assert ($s.mode -eq "1") "borderless game enters game mode even if it is not foreground"
Assert ($s.barVisible -eq "1") "bar visible over the game"
Assert ($s.widgetVisible -eq "0") "taskbar widget hides while the game covers the screen"
Shot "game-bar-on.png"
$on = [System.Drawing.Bitmap]::FromFile((Join-Path $shot "game-bar-on.png"))
$light = 0
for ($x = 40; $x -lt $on.Width - 40; $x += 12) {
    $p = $on.GetPixel($x, 8)
    if ($p.R -gt 180 -and $p.G -gt 180 -and $p.B -gt 180) { $light = 1; break }
}
$below = $on.GetPixel(8, 36)
$run = 0
$longest = 0
for ($x = 0; $x -lt [int]($on.Width / 2); $x++) {
    $p = $on.GetPixel($x, 12)
    $dark = ($p.R -lt 48 -and $p.G -lt 48 -and $p.B -lt 80)
    if ($dark) { $run++; if ($run -gt $longest) { $longest = $run } }
    else { $run = 0 }
}
$on.Dispose()
Assert ($light -eq 1) "game bar text is visible along the top"
Assert ($below.B -gt 150) "the game is visible immediately under the bar"
Assert ($longest -lt 28) "quiet game bar does not paint an opaque plate on the bright side (longestDark=$longest)"
$hit = [LumenHit]::At(4, 6)
Assert ($hit -eq "LumenTestGame") "clicks on the empty part of the bar reach the game (hit=$hit)"
Start-Sleep -Seconds 2
$s = Status
Assert ($s.barVisible -eq "1") "bar stays above a game that later sets itself topmost"
& $exe --toggle-overlay | Out-Null
Start-Sleep -Milliseconds 600
$s = Status
Assert ($s.barVisible -eq "0" -and $s.mode -eq "2") "overlay can be turned off while the game is running (mode=$($s.mode) bar=$($s.barVisible))"
Shot "game-bar-off.png"
if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
Start-Sleep -Seconds 2
$s = Status
Assert ($s.mode -eq "0") "leaving the game returns to desktop mode"
Assert ($s.widgetVisible -eq "1") "widget returns after the game exits"
Assert-BesideIcons $s "after the game"
& $exe --toggle-overlay | Out-Null

# Exclusive fullscreen is attempted and the result is recorded either way.
$elog = Join-Path $shot "d3d-exclusive.log"
& $game --exclusive --seconds 2 --log $elog | Out-Null
$etext = Get-Content $elog -Raw
Assert ($etext -match "SetFullscreenState") "exclusive fullscreen was attempted"
Set-Content -Path (Join-Path $shot "exclusive-result.txt") -Value $etext -Encoding ascii

# Same counter as Task Manager, with both sampling windows written down.
# Get-Counter takes about a second and shifts the window, so this uses a
# primed PerformanceCounter and only keeps pairs whose windows overlap.
$pc = New-Object System.Diagnostics.PerformanceCounter("Processor Information", "% Processor Utility", "_Total")
[void]$pc.NextValue()
$spin = Start-Job -ScriptBlock { $sw = [Diagnostics.Stopwatch]::StartNew(); while ($sw.Elapsed.TotalSeconds -lt 28) { } }
Start-Sleep -Seconds 1
$pairLines = New-Object System.Collections.Generic.List[string]
$seen = ""
$primed = $false
$prevTick = [datetime]::UtcNow
$worst = 0
$alignedN = 0
$deadline = (Get-Date).AddSeconds(24)
while ($alignedN -lt 5 -and (Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 150
    $s = Status
    if (-not $s.cpuWindowEnd -or $s.cpuWindowEnd -eq "0" -or $s.cpuWindowEnd -eq $seen) { continue }
    $seen = $s.cpuWindowEnd
    $util = [double]$pc.NextValue()
    $ourEnd = [datetime]::UtcNow
    $ourStart = $prevTick
    $prevTick = $ourEnd
    if (-not $primed) { $primed = $true; continue }
    $lStart = [datetime]::FromFileTimeUtc([int64]$s.cpuWindowStart)
    $lEnd = [datetime]::FromFileTimeUtc([int64]$s.cpuWindowEnd)
    $lMs = [int]$s.cpuWindowMs
    $oMs = [int]($ourEnd - $ourStart).TotalMilliseconds
    $ovS = if ($lStart -gt $ourStart) { $lStart } else { $ourStart }
    $ovE = if ($lEnd -lt $ourEnd) { $lEnd } else { $ourEnd }
    $ov = [int]($ovE - $ovS).TotalMilliseconds
    if ($ov -lt 0) { $ov = 0 }
    $du = [math]::Abs([double]$s.cpuUtil - $util)
    $line = ("lumen={0:N2} window={1:HH:mm:ss.fff}-{2:HH:mm:ss.fff} ({3}ms) taskmgr={4:N2} window={5:HH:mm:ss.fff}-{6:HH:mm:ss.fff} ({7}ms) overlap={8}ms delta={9:N2}" -f [double]$s.cpuUtil, $lStart, $lEnd, $lMs, $util, $ourStart, $ourEnd, $oMs, $ov, $du)
    if ($lMs -ge 800 -and $ov -ge 700) {
        if ($du -gt $worst) { $worst = $du }
        $pairLines.Add($line)
        $alignedN++
    } else {
        $pairLines.Add("unaligned $line")
    }
}
Stop-Job $spin -ErrorAction SilentlyContinue
Remove-Job $spin -Force -ErrorAction SilentlyContinue
$aligned = @($pairLines | Where-Object { $_ -notlike "unaligned *" })
$aligned | Set-Content -Path (Join-Path $shot "cpu-pairs.txt") -Encoding ascii
$pairLines | Set-Content -Path (Join-Path $shot "cpu-windows.txt") -Encoding ascii
$sorted = @($aligned | ForEach-Object { [double]($_ -replace '.*delta=','') } | Sort-Object)
$median = if ($sorted.Count) { $sorted[[int]($sorted.Count / 2)] } else { 99 }
$close = @($sorted | Where-Object { $_ -lt 4 }).Count
Assert ($aligned.Count -ge 5 -and $median -lt 3 -and $close -ge 4) "same-second CPU median stays under 3 points and at least 4 pairs are under 4 (median=$([math]::Round($median,2)) close=$close worst=$([math]::Round($worst,2)) aligned=$($aligned.Count))"
$mem = (Get-CimInstance Win32_OperatingSystem)
$memPct = [math]::Round((1 - ($mem.FreePhysicalMemory / $mem.TotalVisibleMemorySize)) * 100, 1)
$s = Status
$dm = [math]::Abs([double]$s.memPct - $memPct)
Assert ($dm -lt 5) "memory percent within 5 points of Win32_OperatingSystem (lumen=$($s.memPct) os=$memPct)"
Set-Content -Path (Join-Path $shot "counter-compare.txt") -Value (($pairLines -join "`r`n") + "`r`nmem lumen=$($s.memPct) os=$memPct") -Encoding ascii

# Own cost while idle, and GDI objects must not climb.
$pidL = (Get-Process Lumen | Select-Object -First 1).Id
$gdi1 = [LumenHit]::Gdi($pidL)
$samples = @()
1..4 | ForEach-Object { Start-Sleep -Seconds 1; $samples += [double](Status).selfCpu }
$avg = ($samples | Measure-Object -Average).Average
Assert ($avg -lt 1.0) "idle self CPU averages under 1 percent (avg=$([math]::Round($avg,3)))"
$s = Status
Assert ([int64]$s.selfPrivate -lt 20MB) "private memory under 20 MB ($($s.selfPrivate))"
$gdi2 = [LumenHit]::Gdi($pidL)
Assert (($gdi2 - $gdi1) -lt 30) "GDI objects do not leak (before=$gdi1 after=$gdi2)"

# Display modes. This virtual display may expose none.
$mlog = Join-Path $shot "display-modes.log"
& $game --modes --log $mlog | Out-Null
$modes = Get-Content $mlog -Raw
Assert ($modes.Length -gt 0) "display mode probe ran"
Set-Content -Path (Join-Path $shot "display-modes.txt") -Value $modes -Encoding ascii

# Resolution change. The widget must stay 2px left of the clock, then come back.
& $game --set 1280 720 --log (Join-Path $shot "set-1280.log") | Out-Null
Start-Sleep -Seconds 2
$s = Status
Assert ((Get-Content (Join-Path $shot "set-1280.log") -Raw) -match "-> 0") "display switched to 1280x720"
Assert-BesideIcons $s "at 1280x720"
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class LumenMetrics { [DllImport("user32.dll")] public static extern int GetSystemMetrics(int i); }
"@
$sw = [LumenMetrics]::GetSystemMetrics(0)
$sh = [LumenMetrics]::GetSystemMetrics(1)
$full = New-Object System.Drawing.Bitmap $sw, $sh
$fg = [System.Drawing.Graphics]::FromImage($full)
$fg.CopyFromScreen(0, 0, 0, 0, (New-Object System.Drawing.Size $sw, $sh))
$fullPath = Join-Path $shot "desktop-1280.png"
$full.Save($fullPath, [System.Drawing.Imaging.ImageFormat]::Png)
$full.Dispose()
$check = [System.Drawing.Bitmap]::FromFile($fullPath)
Assert ($check.Width -eq $sw -and $check.Height -eq $sh) "resolution screenshot is the full desktop ($($check.Width)x$($check.Height), metrics ${sw}x${sh})"
$clockNow = $s.clock.Split(",")
$clockX = [int]$clockNow[0] + 8
$clockY = [int]$clockNow[1] + 8
Assert ($clockX -gt 0 -and $clockY -gt 0 -and $clockX -lt $check.Width -and $clockY -lt $check.Height) "clock pixel is inside the resolution screenshot ($clockX,$clockY)"
$check.Dispose()
& $game --set 1024 768 --log (Join-Path $shot "set-1024.log") | Out-Null
Start-Sleep -Seconds 2
$s = Status
Assert-BesideIcons $s "after returning to 1024x768"

# Auto-hide slides the taskbar. The widget has to move with the clock and return.
Add-Type @"
using System;
using System.Runtime.InteropServices;
public class LumenBarState {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L,T,R,B; }
  [StructLayout(LayoutKind.Sequential)] public struct APPBARDATA {
    public uint cbSize; public IntPtr hWnd; public uint uCallbackMessage; public uint uEdge; public RECT rc; public int lParam;
  }
  [DllImport("shell32.dll")] public static extern IntPtr SHAppBarMessage(uint msg, ref APPBARDATA d);
  public static void Set(int state) {
    APPBARDATA d = new APPBARDATA();
    d.cbSize = (uint)Marshal.SizeOf(typeof(APPBARDATA));
    d.lParam = state;
    SHAppBarMessage(10, ref d);
  }
}
"@
$yBefore = [int]($s.clock.Split(",")[1])
[LumenBarState]::Set(1)
Start-Sleep -Seconds 2
$s = Status
Assert-BesideIcons $s "when the taskbar auto-hides"
[LumenBarState]::Set(2)
Start-Sleep -Seconds 2
$s = Status
$yBack = [int]($s.clock.Split(",")[1])
Assert ([math]::Abs($yBack - $yBefore) -le 4) "taskbar returns to its original height after auto-hide"

# Killing the process must not leave a permanent hole. Startup repairs a wide gap.
$s = Status
$clockBefore = [int]($s.clock.Split(",")[0])
Stop-Process -Id $pidL -Force
Start-Sleep -Milliseconds 500
Start-Process $exe -ArgumentList "--watch" | Out-Null
Start-Sleep -Seconds 2
$s = Status
Assert-BesideIcons $s "after a hard kill"
Assert ([math]::Abs([int]($s.clock.Split(",")[0]) - $clockBefore) -lt 40) "hard kill did not walk the clock across the screen"

Write-Output "FAILED $($fail.Count)"
if ($fail.Count -gt 0) { $fail | ForEach-Object { Write-Output " - $_" }; exit 1 }
exit 0
