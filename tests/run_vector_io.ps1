param([string]$OutputDirectory = 'tests/build/vector-io')

$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$installation) { throw 'Visual Studio C/C++ build tools were not found.' }
$vcvars = Join-Path $installation 'VC/Auxiliary/Build/vcvars64.bat'
New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
$outputRoot = (Resolve-Path $OutputDirectory).Path
& cmd /c "`"$vcvars`" >nul && cl /nologo /std:c++17 /EHsc /W4 /WX /MT /Ilib tests/cache_vector_io.cpp /Fo`"$outputRoot/`" /Fe`"$outputRoot/cache.exe`" /link /INCREMENTAL:NO" *> "$outputRoot/build.log"
if ($LASTEXITCODE) { Get-Content "$outputRoot/build.log"; throw 'Vector cache policy compilation failed.' }
& "$outputRoot/cache.exe"
if ($LASTEXITCODE) { throw 'Vector cache policy regression failed.' }
