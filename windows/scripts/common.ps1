# Shared by the other scripts: paths, tool versions, and how to find MSBuild.
$ErrorActionPreference = 'Stop'

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$WindowsRoot = Join-Path $RepoRoot 'windows'
$PlatformToolset = 'v145'
$WindowsSdkVersion = '10.0.26100.0'

# The MSBuild that has the C++ tools. It also builds the C# app.
function Find-MSBuild {
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw 'vswhere not found. Install Visual Studio or its Build Tools.' }
    $path = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
        -find 'MSBuild\Current\Bin\amd64\MSBuild.exe' | Select-Object -First 1
    if (-not $path) { throw 'No Visual Studio install with the C++ x64 tools was found.' }
    return $path
}

function Invoke-MSBuild([string]$Project, [string[]]$Arguments) {
    $msbuild = Find-MSBuild
    & $msbuild $Project /m /nologo /v:minimal @Arguments
    if ($LASTEXITCODE -ne 0) { throw "MSBuild failed for $Project" }
}
