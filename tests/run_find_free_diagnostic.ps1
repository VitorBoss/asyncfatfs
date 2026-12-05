param([string]$OutputDirectory = 'tests/build/find-free')
$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $installation 'VC/Auxiliary/Build/vcvars64.bat'
New-Item -ItemType Directory -Force "$OutputDirectory/config" | Out-Null
$configuration = (Resolve-Path "$OutputDirectory/config").Path
$settings = (Get-Content tests/config_common.h -Raw).Replace('AFATFS_NUM_CACHE_SECTORS 4', 'AFATFS_NUM_CACHE_SECTORS 8')
$settings += "`n#define ASYNCFS_ENABLE_EXFAT`n"
Set-Content "$configuration/afatfs_config.h" $settings
foreach ($profile in @('off', 'on')) {
    $directory = "$OutputDirectory/classifier-$profile"
    New-Item -ItemType Directory -Force $directory | Out-Null
    $root = (Resolve-Path $directory).Path
    $flags = '/DAFATFS_DEBUG /DAFATFS_EXTERNAL_CONFIG /DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2 /DAFATFS_READ_SESSION_QUERY=1'
    if ($profile -eq 'on') { $flags += ' /DAFATFS_ENABLE_JOURNAL' }
    & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS $flags /I`"$configuration`" /Ilib tests/find_free_diagnostic.c lib/fat_standard.c /Fo`"$root/`" /Fe`"$root/test.exe`" /link /INCREMENTAL:NO" *> "$root/build.log"
    if ($LASTEXITCODE) { throw "Diagnostic compilation failed: $profile" }
    & "$root/test.exe"
    if ($LASTEXITCODE) { throw "Diagnostic purity/classification failed: $profile" }
    Write-Output "$profile`: bitmap scan/read/chain, pressure and flush classified without state/cache changes."
    & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS $flags /I`"$configuration`" /Ilib tests/exfat_bitmap_scan.c lib/fat_standard.c /Fo`"$root/`" /Fe`"$root/scan.exe`" /link /INCREMENTAL:NO" *> "$root/scan-build.log"
    if ($LASTEXITCODE) { throw "Bitmap scan compilation failed: $profile" }
    & "$root/scan.exe"
    if ($LASTEXITCODE) { throw "Bitmap scan regression failed: $profile" }
    & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS $flags /I`"$configuration`" /Ilib tests/exfat_cache_preference.c lib/fat_standard.c /Fo`"$root/`" /Fe`"$root/cache.exe`" /link /INCREMENTAL:NO" *> "$root/cache-build.log"
    if ($LASTEXITCODE) { throw "Cache preference compilation failed: $profile" }
    & "$root/cache.exe"
    if ($LASTEXITCODE) { throw "Cache preference regression failed: $profile" }
}
