# Builds the worker, shared.dll and (optionally) the test fixture into worker\build\<platform>.
# Needs Visual Studio 2022 with the Desktop C++ workload.
param(
  [ValidateSet('All', 'x64', 'Win32')]
  [string]$Platform = 'All',
  [switch]$NoFixture
)

$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$msbuild = & $vswhere -latest -products * -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw 'MSBuild not found' }

$buildFixture = if ($NoFixture) { 'false' } else { 'true' }
& $msbuild "$PSScriptRoot\build.proj" /nologo /m /v:m `
  /p:Configuration=Release `
  /p:PlatformSet=$Platform `
  /p:PlatformToolset=v143 `
  /p:BuildFixture=$buildFixture
if ($LASTEXITCODE) { throw "worker build ($Platform) failed" }
