# Builds the native core and runs the tests headless. No window opens.
. "$PSScriptRoot\common.ps1"

& "$PSScriptRoot\build-mupdf.ps1"

Invoke-MSBuild (Join-Path $WindowsRoot 'core\waddle_core.vcxproj') @('/p:Configuration=Release', '/p:Platform=x64')

& dotnet test (Join-Path $WindowsRoot 'tests\Waddle.Tests.csproj') -c Release -p:Platform=x64 --nologo
if ($LASTEXITCODE -ne 0) { throw 'Tests failed' }
