param([string]$OutputDirectory = 'tests/build/exfat-cursor',
      [string]$Baseline = 'tests/build/exfat-cursor/before/lib',
      [ValidateRange(1, 100)][int]$IoDelay = 2,
      [switch]$RequireAllocationImprovement,
      [switch]$UpdateHandle)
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
    $flags = '/DAFATFS_DEBUG /DAFATFS_EXTERNAL_CONFIG /DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2 /DAFATFS_READ_SESSION_QUERY=1'
    if ($UpdateHandle) { $flags += ' /DAFATFS_CURSOR_BENCH_UPDATE_MODE' }
    if ($profile -eq 'on') { $flags += ' /DAFATFS_ENABLE_JOURNAL' }
    foreach ($version in @('before', 'after')) {
        $library = if ($version -eq 'before') { (Resolve-Path $Baseline).Path } else { (Resolve-Path lib).Path }
        $directory = "$OutputDirectory/$profile/$version"
        New-Item -ItemType Directory -Force $directory | Out-Null
        $root = (Resolve-Path $directory).Path
        & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS $flags /I`"$configuration`" /I`"$library`" tests/exfat_cursor_benchmark.c `"$library/asyncfatfs.c`" `"$library/fat_standard.c`" /Fo`"$root/`" /Fe`"$root/test.exe`" /link /INCREMENTAL:NO" *> "$root/build.log"
        if ($LASTEXITCODE) { throw "Cursor benchmark compilation failed: $profile/$version" }
        & "$root/test.exe" $IoDelay *> "$root/result.log"
        if ($LASTEXITCODE) { throw "Cursor benchmark failed: $profile/$version" }
        Get-Content "$root/result.log"
    }
    if ($RequireAllocationImprovement) {
        $measurements = @{}
        foreach ($version in @('before', 'after')) {
            $log = Get-Content "$OutputDirectory/$profile/$version/result.log" -Raw
            $metrics = @{}
            foreach ($line in ($log -split "`r?`n")) {
                $fields = $line -split ','
                if ($fields[0] -eq 'WRITE_IO') {
                    $metrics['reads'] = [int]$fields[1]
                    $metrics['writes'] = [int]$fields[2]
                    $metrics['target'] = [int]$fields[4]
                } elseif ($fields[0] -eq 'TOTAL_POLLS') {
                    $metrics['total'] = [int]$fields[1]
                    $metrics['maximum'] = [int]$fields[3]
                    $metrics['window'] = [int]$fields[5]
                } elseif ($fields[0] -eq 'SYNC_POLLS') {
                    $metrics['durable'] = [int]$fields[3]
                }
            }
            $measurements[$version] = $metrics
        }
        $previous = $measurements['before']
        $current = $measurements['after']
        foreach ($metric in @('reads', 'total', 'maximum', 'window', 'target', 'durable')) {
            if (!$current.ContainsKey($metric) -or !$previous.ContainsKey($metric) -or
                $current[$metric] -ge $previous[$metric]) {
                throw "Expected reduction of $metric for $profile"
            }
        }
        if ($current['writes'] -ne $previous['writes']) {
            throw "Write count changed for $profile"
        }
        Write-Output "$profile`: lower target, worst request, window and durable-pass waits; fewer reads and unchanged writes."
    }
    $directory = "$OutputDirectory/$profile/focused"
    New-Item -ItemType Directory -Force $directory | Out-Null
    $root = (Resolve-Path $directory).Path
    & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS $flags /I`"$configuration`" /Ilib tests/exfat_cursor_tail.c lib/fat_standard.c /Fo`"$root/`" /Fe`"$root/test.exe`" /link /INCREMENTAL:NO" *> "$root/build.log"
    if ($LASTEXITCODE) { throw "Cursor correctness compilation failed: $profile" }
    & "$root/test.exe" *> "$root/result.log"
    if ($LASTEXITCODE) { throw "Cursor correctness failed: $profile" }
    Get-Content "$root/result.log"
}
