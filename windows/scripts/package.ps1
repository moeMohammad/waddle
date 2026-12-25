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

# License files, in the same layout as the Linux AppImage (see THIRD_PARTY_NOTICES.md):
# LICENSE.txt, THIRD_PARTY_NOTICES.md and SOURCE.txt next to Waddle.exe, and the full texts in licenses\.
$mupdfVersion = (Get-Content (Join-Path $RepoRoot 'mupdf-version.txt') -Raw).Trim()
$repo = 'https://github.com/moeMohammad/waddle'
Copy-Item (Join-Path $RepoRoot 'LICENSE') (Join-Path $app 'LICENSE.txt')
Copy-Item (Join-Path $RepoRoot 'THIRD_PARTY_NOTICES.md') $app
@(
    "Waddle $version is free software under the GNU Affero General Public License,"
    'version 3 or later (LICENSE.txt). Third-party components: THIRD_PARTY_NOTICES.md.'
    ''
    'Source code of this build:'
    "  $repo/tree/v$version"
    ''
    "MuPDF $mupdfVersion source (linked into waddle_core.dll), attached to the release:"
    "  $repo/releases/download/v$version/mupdf-$mupdfVersion-source.tar.gz"
    "  also at https://mupdf.com/downloads/archive/mupdf-$mupdfVersion-source.tar.gz"
) | Set-Content -Encoding utf8 (Join-Path $app 'SOURCE.txt')

$licenses = Join-Path $app 'licenses'
$mupdf = Join-Path $RepoRoot 'third_party\mupdf-win'
New-Item -ItemType Directory -Force (Join-Path $licenses 'mupdf\thirdparty') | Out-Null
Copy-Item (Join-Path $mupdf 'COPYING') (Join-Path $licenses 'mupdf\COPYING')
foreach ($lib in Get-ChildItem (Join-Path $mupdf 'thirdparty') -Directory) {
    # libjpeg's license is in its README.
    $files = @(Get-ChildItem $lib.FullName -File | Where-Object {
        $_.Name -match '^(leptonica-)?(LICENSE|COPYING|COPYRIGHT|NOTICE)(\.txt)?$' -or ($lib.Name -eq 'libjpeg' -and $_.Name -eq 'README')
    })
    if ($files.Count -eq 0) { throw "No license file found in $($lib.FullName)" }
    $target = New-Item -ItemType Directory -Force (Join-Path $licenses "mupdf\thirdparty\$($lib.Name)")
    $files | Copy-Item -Destination $target
}

# Microsoft's license and notice files, from the NuGet packages the build used. Its restore lists
# their versions: the .NET runtime is a download dependency ("[10.0.1, 10.0.1]"), the rest are libraries.
$restored = Get-Content (Join-Path $WindowsRoot 'app\obj\project.assets.json') -Raw | ConvertFrom-Json
$nuget = $restored.project.restore.packagesPath
$packages = @($restored.libraries.PSObject.Properties.Value.path | Where-Object { $_ -match '^microsoft\.(windowsappsdk|web\.webview2)' })
$packages += @($restored.project.frameworks.PSObject.Properties.Value.downloadDependencies |
    Where-Object { $_.name -eq 'Microsoft.NETCore.App.Runtime.win-x64' } |
    ForEach-Object { "$($_.name)/$($_.version.Trim('[').Split(',')[0])".ToLowerInvariant() })
foreach ($package in $packages) {
    $files = @(Get-ChildItem (Join-Path $nuget $package) -File | Where-Object { $_.Name -match '(license|notice)' -and $_.Extension -match '^\.(txt|md)$' })
    if ($files.Count -eq 0) { continue }
    $target = New-Item -ItemType Directory -Force (Join-Path $licenses "microsoft\$($package.Split('/')[0])")
    $files | Copy-Item -Destination $target
}
foreach ($package in 'microsoft.windowsappsdk', 'microsoft.web.webview2', 'microsoft.netcore.app.runtime.win-x64') {
    if (-not (Test-Path (Join-Path $licenses "microsoft\$package"))) { throw "No license file found for $package" }
}
# Win2D's package ships no license file, only a link to its terms.
$win2d = Join-Path $licenses 'microsoft\microsoft.graphics.win2d'
New-Item -ItemType Directory -Force $win2d | Out-Null
@('Win2D is licensed under the Microsoft Software License Terms for Win2D:'
  'https://www.microsoft.com/web/webpi/eula/eula_win2d_10012014.htm') |
    Set-Content -Encoding utf8 (Join-Path $win2d 'LICENSE.txt')
Write-Host "Wrote license files to $licenses"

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
    # Inno Setup 6 or newer, wherever it was installed.
    $iscc = @("${env:ProgramFiles(x86)}", $env:ProgramFiles, "$env:LOCALAPPDATA\Programs") |
        ForEach-Object { Get-ChildItem (Join-Path $_ 'Inno Setup *\ISCC.exe') -ErrorAction SilentlyContinue } |
        Sort-Object FullName -Descending | Select-Object -First 1 -ExpandProperty FullName
}
if (-not $iscc) { throw 'Inno Setup not found. Install it (winget install JRSoftware.InnoSetup) and run this again.' }
& $iscc /Qp "/DAppVersion=$version" "/O$dist" (Join-Path $WindowsRoot 'installer\waddle.iss')
if ($LASTEXITCODE -ne 0) { throw 'Inno Setup failed' }
Write-Host "Created $(Join-Path $dist "Waddle-$version-windows-x64-setup.exe")"
