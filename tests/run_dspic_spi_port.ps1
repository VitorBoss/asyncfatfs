param([string]$OutputDirectory = 'tests/build/dspic33e-port/model')
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
$root = (Resolve-Path $OutputDirectory).Path
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $installation 'VC/Auxiliary/Build/vcvars64.bat'
foreach ($profile in @('production', 'debug')) {
    $flags = if ($profile -eq 'debug') { '/DAFATFS_DEBUG' } else { '' }
    & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX $flags /Ilib /Iexamples/sd_benchmark tests/dspic_spi_port.c /Fo`"$root/$profile.obj`" /Fe`"$root/$profile.exe`" /link /INCREMENTAL:NO" *> "$root/$profile-build.log"
    if ($LASTEXITCODE) { Get-Content "$root/$profile-build.log"; throw 'dsPIC SPI model compilation failed' }
    & "$root/$profile.exe" *> "$root/$profile-result.log"
    if ($LASTEXITCODE) { Get-Content "$root/$profile-result.log"; throw 'dsPIC SPI model failed' }
    Get-Content "$root/$profile-result.log"
}
