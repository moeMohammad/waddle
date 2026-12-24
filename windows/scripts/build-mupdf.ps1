# Downloads MuPDF and builds its static libraries into third_party/mupdf-win.
# This is the same version as packaging/build-mupdf.sh, so the Linux and Windows
# apps share one PDF engine. third_party/ is gitignored.
[CmdletBinding()]
param([string]$Version = '1.26.11')

. "$PSScriptRoot\common.ps1"

$dest = Join-Path $RepoRoot 'third_party\mupdf-win'
$lib = Join-Path $dest 'platform\win32\x64\Release\libmupdf.lib'
if (Test-Path $lib) {
    Write-Host "MuPDF already built in third_party\mupdf-win"
    exit 0
}

$src = Join-Path $RepoRoot 'third_party\src'
New-Item -ItemType Directory -Force $src | Out-Null
$archive = Join-Path $src "mupdf-$Version.tar.gz"
if (-not (Test-Path $archive)) {
    Invoke-WebRequest "https://mupdf.com/downloads/archive/mupdf-$Version-source.tar.gz" -OutFile $archive
}

$extracted = Join-Path $src "mupdf-$Version-source"
if (Test-Path $extracted) { Remove-Item -Recurse -Force $extracted }
$tar = "$env:SystemRoot\System32\tar.exe"
# tar can't create the archive's symlinks without extra privileges and exits with
# an error, so ignore that here and copy their targets into place below.
$ErrorActionPreference = 'Continue'
& $tar -xzf $archive -C $src 2>$null
$ErrorActionPreference = 'Stop'

$links = & $tar -tvzf $archive | ForEach-Object {
    if ($_ -match '^l.*\s(mupdf-\S+) -> (\S+)$') { [pscustomobject]@{ Path = $Matches[1]; Target = $Matches[2] } }
}
# Links can point at other links, so keep going until a pass makes no progress.
do {
    $progress = $false
    foreach ($link in $links) {
        $path = Join-Path $src $link.Path
        if (Test-Path $path) { continue }
        $target = Join-Path (Split-Path $path) $link.Target
        if (Test-Path $target) {
            Copy-Item -Recurse $target $path
            $progress = $true
        }
    }
} while ($progress)
# The zxing-cpp/core/src/libzint links are left: they point at a folder the archive
# doesn't ship, so they dangle on every platform.
if (-not (Test-Path (Join-Path $extracted 'platform\win32\mupdf.sln'))) { throw "Could not unpack $archive" }

if (Test-Path $dest) { Remove-Item -Recurse -Force $dest }
Move-Item $extracted $dest

# MuPDF's projects ask for /GL, which leaves code generation to the linker: every clean link of
# waddle_core.dll then compiles all of MuPDF and Tesseract, which takes over a minute. CI sets
# WADDLE_MUPDF_NO_LTCG to skip that. Never use it for a build people run: pages render about 25% slower.
$options = if ($env:WADDLE_MUPDF_NO_LTCG) { @('/p:WholeProgramOptimization=false') } else { @() }

Invoke-MSBuild (Join-Path $dest 'platform\win32\mupdf.sln') ($options + @(
    '/t:libmupdf'
    '/p:Configuration=Release'
    '/p:Platform=x64'
    "/p:PlatformToolset=$PlatformToolset"
    "/p:WindowsTargetPlatformVersion=$WindowsSdkVersion"
))

if (-not (Test-Path $lib)) { throw "MuPDF built, but $lib is missing" }
Write-Host "MuPDF $Version built."
