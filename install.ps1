# Copies Lumen into the user profile and optionally starts it with Windows.
param([switch]$Startup, [switch]$Uninstall)
$ErrorActionPreference = "Stop"
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$src = Join-Path $here "dist\Lumen.exe"
if (-not (Test-Path $src)) { throw "Missing $src. Run build.bat first." }
$destDir = Join-Path $env:LOCALAPPDATA "Lumen"
$dest = Join-Path $destDir "Lumen.exe"
$startup = [Environment]::GetFolderPath("Startup")
$lnk = Join-Path $startup "Lumen.lnk"
if ($Uninstall) {
    Get-Process Lumen -ErrorAction SilentlyContinue | ForEach-Object { & $dest --quit; Start-Sleep -Milliseconds 400; if (-not $_.HasExited) { Stop-Process -Id $_.Id -Force } }
    if (Test-Path $lnk) { Remove-Item $lnk -Force }
    if (Test-Path $dest) { Remove-Item $dest -Force }
    Write-Output "Removed $dest and the Startup shortcut."
    return
}
New-Item -ItemType Directory -Force -Path $destDir | Out-Null
if (Get-Process Lumen -ErrorAction SilentlyContinue) { & $src --quit; Start-Sleep -Milliseconds 500 }
Copy-Item $src $dest -Force
if ($Startup) {
    $sh = New-Object -ComObject WScript.Shell
    $sc = $sh.CreateShortcut($lnk)
    $sc.TargetPath = $dest
    $sc.WorkingDirectory = $destDir
    $sc.Description = "Lumen"
    $sc.Save()
    Write-Output "Startup shortcut: $lnk"
}
Start-Process $dest
Write-Output "Installed and started: $dest"
