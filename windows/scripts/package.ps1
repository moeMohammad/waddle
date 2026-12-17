# Builds the release downloads into dist\:
#   Waddle-<version>-windows-x64.zip         portable folder, unzip and run Waddle.exe
#   Waddle-<version>-windows-x64-setup.exe   per-user installer (no admin rights), made with Inno Setup
# The release workflow (.github/workflows/release.yml) runs this on a GitHub runner.
. "$PSScriptRoot\common.ps1"

& "$PSScriptRoot\build.ps1"

$version = ([xml](Get-Content (Join-Path $WindowsRoot 'Directory.Build.props'))).Project.PropertyGroup.Version |
    Where-Object { $_ } | Select-Object -First 1
if (-not $version) { throw 'No <Version> in windows\Directory.Build.props' }
$app = Join-Path $WindowsRoot 'build\app'
$dist = Join-Path $RepoRoot 'dist'
New-Item -ItemType Directory -Force $dist | Out-Null

# waddle_core.dll links the Visual C++ runtime dynamically (/MD), and a clean PC may not
# have it. Ship it next to the app ("app-local" deployment, which Microsoft allows).
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
    Select-Object -First 1
$crt = Get-ChildItem (Join-Path $vs 'VC\Redist\MSVC') -Directory |
    Sort-Object { try { [version]$_.Name } catch { [version]'0.0' } } -Descending |
    ForEach-Object { Get-ChildItem (Join-Path $_.FullName 'x64') -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue } |
    Select-Object -First 1
if (-not $crt) { throw "No Visual C++ runtime found under $vs\VC\Redist\MSVC" }
foreach ($dll in Get-ChildItem $crt.FullName -Filter '*.dll') {
    $target = Join-Path $app $dll.Name
    if (-not (Test-Path $target)) { Copy-Item $dll.FullName $target }
}
Write-Host "Bundled the Visual C++ runtime from $($crt.FullName)"

# Portable zip, with a Waddle folder inside
$stage = Join-Path $WindowsRoot 'build\zip'
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force $stage | Out-Null
Copy-Item -Recurse $app (Join-Path $stage 'Waddle')
$zip = Join-Path $dist "Waddle-$version-windows-x64.zip"
if (Test-Path $zip) { Remove-Item -Force $zip }
Compress-Archive -Path (Join-Path $stage 'Waddle') -DestinationPath $zip -CompressionLevel Optimal
Write-Host "Created $zip"

# Installer
$iscc = (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
if (-not $iscc) {
    $iscc = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
              "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $iscc) { throw 'Inno Setup 6 not found. Install it (winget install JRSoftware.InnoSetup) and run this again.' }
& $iscc /Qp "/DAppVersion=$version" "/O$dist" (Join-Path $WindowsRoot 'installer\waddle.iss')
if ($LASTEXITCODE -ne 0) { throw 'Inno Setup failed' }
Write-Host "Created $(Join-Path $dist "Waddle-$version-windows-x64-setup.exe")"
