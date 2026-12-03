param([string]$OutputDirectory = 'tests/build/read-cache-path/focused')
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force "$OutputDirectory/config" | Out-Null
$configuration = (Resolve-Path "$OutputDirectory/config").Path
$settings = (Get-Content tests/config_common.h -Raw).Replace('AFATFS_NUM_CACHE_SECTORS 4', 'AFATFS_NUM_CACHE_SECTORS 8')
$settings += "`n#define ASYNCFS_ENABLE_EXFAT`n"
Set-Content "$configuration/afatfs_config.h" $settings
$installation = & "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe" -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $installation 'VC/Auxiliary/Build/vcvars64.bat'
foreach ($journal in @('off', 'on')) {
    foreach ($source in @('fat32_reader_cache', 'read_cache_copy')) {
        $directory = "$OutputDirectory/$journal/$source"
        New-Item -ItemType Directory -Force $directory | Out-Null
        $root = (Resolve-Path $directory).Path
        $flags = '/DAFATFS_DEBUG /DAFATFS_EXTERNAL_CONFIG /DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2 /DAFATFS_READ_SESSION_QUERY=1'
        if ($journal -eq 'on') {
            $flags += ' /DAFATFS_ENABLE_JOURNAL'
        }
        if ($source -eq 'fat32_reader_cache') {
            $flags += ' /DTEST_FAT_ONLY'
        }
        & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS $flags /I`"$configuration`" /Ilib tests/$source.c lib/fat_standard.c /Fo`"$root/`" /Fe`"$root/test.exe`" /link /INCREMENTAL:NO" *> "$root/build.log"
        if ($LASTEXITCODE) {
            throw "Compilation failed: $journal/$source"
        }
        & "$root/test.exe" *> "$root/results.log"
        if ($LASTEXITCODE) {
            throw "Regression failed: $journal/$source"
        }
        Write-Output "$journal/$source passed."
    }
}
