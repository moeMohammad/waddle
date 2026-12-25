# Builds the app, installs it for this user, adds a Start menu entry, and lists Waddle under
# "Open with" for the file types it reads. Needs no admin rights, and leaves the default PDF app alone.
. "$PSScriptRoot\common.ps1"

$target = Join-Path $env:LOCALAPPDATA 'Programs\Waddle'
$progId = 'Waddle.Document'
$fileTypes = '.pdf', '.epub', '.xps', '.cbz', '.fb2'

function Set-RegistryDefault([string]$Path, [string]$Value) {
    New-Item -Path $Path -Force | Out-Null
    Set-ItemProperty -Path $Path -Name '(default)' -Value $Value
}

# Windows won't replace a running .exe, unlike Linux. Never kill it: it may hold unsaved work.
function Assert-NotRunning {
    $running = Get-Process -Name 'Waddle' -ErrorAction SilentlyContinue |
        Where-Object { $_.Path -and $_.Path.StartsWith($target, [StringComparison]::OrdinalIgnoreCase) }
    if ($running) { throw 'Waddle is running. Quit it (Ctrl+Q) and run this again.' }
}

Assert-NotRunning
& "$PSScriptRoot\build.ps1"
Assert-NotRunning   # it may have been opened during the build

# Left by the setup program. Without it, Waddle's entry in Settings > Apps would no longer work.
$uninstaller = Join-Path $target 'unins000.exe'
$shortcuts = @(Join-Path ([Environment]::GetFolderPath('Programs')) 'Waddle.lnk')
$desktop = Join-Path ([Environment]::GetFolderPath('Desktop')) 'Waddle.lnk'
if (Test-Path $desktop) { $shortcuts += $desktop }   # the uninstaller removes it
if (Test-Path $uninstaller) {
    Start-Process $uninstaller '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART' -Wait
    if (Test-Path $uninstaller) { throw 'Could not uninstall the copy from the setup program. Uninstall it in Settings > Apps and run this again.' }
}
if (Test-Path $target) { Remove-Item -Recurse -Force $target }
New-Item -ItemType Directory -Force $target | Out-Null
Copy-Item -Recurse (Join-Path $WindowsRoot 'build\app\*') $target
$exe = Join-Path $target 'Waddle.exe'

$shell = New-Object -ComObject WScript.Shell
foreach ($path in $shortcuts) {
    $shortcut = $shell.CreateShortcut($path)
    $shortcut.TargetPath = $exe
    $shortcut.WorkingDirectory = $target
    $shortcut.Description = 'Waddle PDF reader'
    $shortcut.Save()
}

# "Open with" only. A file type's default is the value of its key, which this never sets.
$classes = 'HKCU:\Software\Classes'
Set-RegistryDefault "$classes\$progId" 'Waddle document'
Set-RegistryDefault "$classes\$progId\DefaultIcon" "`"$exe`",0"
Set-RegistryDefault "$classes\$progId\shell\open\command" "`"$exe`" `"%1`""
$application = "$classes\Applications\Waddle.exe"
Set-RegistryDefault "$application\shell\open\command" "`"$exe`" `"%1`""
Set-ItemProperty -Path $application -Name 'FriendlyAppName' -Value 'Waddle'
New-Item -Path "$application\SupportedTypes" -Force | Out-Null
foreach ($type in $fileTypes) {
    $openWith = "$classes\$type\OpenWithProgids"
    # -Force empties a key that exists, and this one holds other apps' entries too.
    if (-not (Test-Path $openWith)) { New-Item -Path $openWith -Force | Out-Null }
    Set-ItemProperty -Path $openWith -Name $progId -Value ([byte[]]@()) -Type None
    Set-ItemProperty -Path "$application\SupportedTypes" -Name $type -Value ''
}

Add-Type -Namespace Waddle -Name Shell -MemberDefinition @'
[System.Runtime.InteropServices.DllImport("shell32.dll")]
public static extern void SHChangeNotify(int eventId, uint flags, System.IntPtr item1, System.IntPtr item2);
'@
$associationsChanged = 0x08000000
[Waddle.Shell]::SHChangeNotify($associationsChanged, 0, [IntPtr]::Zero, [IntPtr]::Zero)

Write-Host "Installed to $target"
