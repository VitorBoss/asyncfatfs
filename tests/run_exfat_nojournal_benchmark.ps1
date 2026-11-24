param([string]$OutputDirectory = 'tests/build/exfat-nojournal-benchmark')
$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $installation 'VC/Auxiliary/Build/vcvars64.bat'
foreach ($profile in @('journal', 'nojournal')) {
    $directory = "$OutputDirectory/$profile"
    New-Item -ItemType Directory -Force $directory | Out-Null
    $root = (Resolve-Path $directory).Path
    $flags = if ($profile -eq 'journal') { '/DAFATFS_ENABLE_JOURNAL' } else { '' }
    $configuration = if ($profile -eq 'journal') { 'exfat_only' } else { 'exfat_nojournal' }
    & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS /DAFATFS_DEBUG /DAFATFS_EXTERNAL_CONFIG /Itests/config/$configuration /DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2 /DAFATFS_READ_SESSION_QUERY=1 $flags /Ilib tests/exfat_nojournal_benchmark.c lib/asyncfatfs.c lib/fat_standard.c /Fo`"$root/`" /Fe`"$root/test.exe`" /link /INCREMENTAL:NO" *> "$root/build.log"
    if ($LASTEXITCODE) { throw "Compilation failed: $profile" }
    & "$root/test.exe" *> "$root/result.log"
    if ($LASTEXITCODE) { throw "exFAT A/B regression failed: $profile" }
    Get-Content "$root/result.log"
}
