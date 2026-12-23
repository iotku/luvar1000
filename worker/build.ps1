# Builds the worker, shared.dll and the test fixture for x64 and x86 into worker\build\<platform>.
# Needs Visual Studio 2022 with the Desktop C++ workload.
$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$msbuild = & $vswhere -latest -products * -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw 'MSBuild not found' }
$shared = "$PSScriptRoot\sdk\foobar2000\shared"
foreach ($platform in 'x64', 'Win32') {
  # shared first: its import library is what the others link against.
  foreach ($project in "$shared\shared.vcxproj", "$PSScriptRoot\worker.vcxproj", "$PSScriptRoot\fixture\fixture.vcxproj") {
    & $msbuild $project /nologo /m /v:m /p:Configuration=Release /p:Platform=$platform /p:PlatformToolset=v143
    if ($LASTEXITCODE) { throw "$project ($platform) failed" }
  }
  $dll = if ($platform -eq 'x64') { "$shared\x64\Release\shared.dll" } else { "$shared\Release\shared.dll" }
  Copy-Item $dll "$PSScriptRoot\build\$platform\shared.dll" -Force
}
