# Builds the app, installs it for this user, and adds a Start menu entry. Needs no admin rights.
. "$PSScriptRoot\common.ps1"

$target = Join-Path $env:LOCALAPPDATA 'Programs\Waddle'

# Windows won't replace a running .exe, unlike Linux. Never kill it: it may hold unsaved work.
$running = Get-Process -Name 'Waddle' -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -and $_.Path.StartsWith($target, [StringComparison]::OrdinalIgnoreCase) }
if ($running) { throw 'Waddle is running. Quit it (Ctrl+Q) and run this again.' }

& "$PSScriptRoot\build.ps1"

if (Test-Path $target) { Remove-Item -Recurse -Force $target }
New-Item -ItemType Directory -Force $target | Out-Null
Copy-Item -Recurse (Join-Path $WindowsRoot 'build\app\*') $target

$startMenu = [Environment]::GetFolderPath('Programs')
$shell = New-Object -ComObject WScript.Shell
$shortcut = $shell.CreateShortcut((Join-Path $startMenu 'Waddle.lnk'))
$shortcut.TargetPath = Join-Path $target 'Waddle.exe'
$shortcut.WorkingDirectory = $target
$shortcut.Description = 'Waddle PDF reader'
$shortcut.Save()

Write-Host "Installed to $target"
