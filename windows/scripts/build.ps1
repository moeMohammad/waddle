# Builds MuPDF (first time only), waddle_core.dll and the app into windows\build\app.
. "$PSScriptRoot\common.ps1"

& "$PSScriptRoot\build-mupdf.ps1"

Invoke-MSBuild (Join-Path $WindowsRoot 'core\waddle_core.vcxproj') @('/p:Configuration=Release', '/p:Platform=x64')

& dotnet build (Join-Path $WindowsRoot 'app\Waddle.csproj') -c Release -p:Platform=x64 --nologo
if ($LASTEXITCODE -ne 0) { throw 'Building the app failed' }

# Don't use `dotnet publish` here. It leaves out Waddle.pri and the .xbf files, and the
# app then dies on launch with 0xC000027B. The build output is complete and self-contained.
$output = Join-Path $WindowsRoot 'app\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64'
$app = Join-Path $WindowsRoot 'build\app'
if (Test-Path $app) { Remove-Item -Recurse -Force $app }
New-Item -ItemType Directory -Force $app | Out-Null
Copy-Item -Recurse (Join-Path $output '*') $app

Write-Host "Built: $app\Waddle.exe"
