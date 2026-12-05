param([string]$OutputDirectory = 'tests/build/arduino-benchmark',
      [string[]]$Profiles = @('native', 'preallocated', 'multi'),
      [int]$FileSizeMegabytes = 1,
      [switch]$DebugDiagnostics,
      [ValidateSet(0, 1)][int]$DataCrc = 0,
      [switch]$UseDma)
$ErrorActionPreference = 'Stop'
Push-Location (Split-Path $PSScriptRoot -Parent)
try {
    New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
    $root = (Resolve-Path $OutputDirectory).Path
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
    $visualStudio = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    $vcvars = Join-Path $visualStudio 'VC/Auxiliary/Build/vcvars64.bat'
    $debugFlags = if ($DebugDiagnostics) { '/DAFATFS_DEBUG' } else { '' }
    $debugFlags += " /DSDCARD_USE_DATA_CRC=$DataCrc /DBENCH_SPI_DMA=$([int]$UseDma.IsPresent)"
    & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /c $debugFlags /Ilib tests/arduino_spi_driver.c examples/SPI/benchmark_card.c /Fo`"$root/`"" *> "$root/driver-c-build.log"
    if ($LASTEXITCODE) { throw 'C sector driver compilation failed.' }
    & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c++14 /EHsc /O2 /W3 /WX $debugFlags /Itests/arduino_shim /Ilib tests/arduino_benchmark_backend.cpp `"$root/arduino_spi_driver.obj`" `"$root/benchmark_card.obj`" /Fo`"$root/backend.obj`" /Fe`"$root/backend.exe`" /link /INCREMENTAL:NO" *> "$root/backend-build.log"
    if ($LASTEXITCODE) { throw 'Sector bridge compilation failed.' }
    & "$root/backend.exe" *> "$root/backend-result.log"
    if ($LASTEXITCODE) { throw 'Sector bridge regression failed.' }
    Write-Output 'Sector bridge: passed.'
    foreach ($profile in $Profiles) {
        $directory = "$root/$profile"
        New-Item -ItemType Directory -Force $directory | Out-Null
        $flags = if ($profile -eq 'preallocated') { '/DASYNCFS_ENABLE_FATFS_API=1 /DBENCH_PRE_ALLOCATE=1' } elseif ($profile -eq 'multi') { '/DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2 /DAFATFS_READ_SESSION_QUERY=1' } else { '' }
        $flags += " $debugFlags"
        & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /c /DTEST_FAT_ONLY /D_CRT_SECURE_NO_WARNINGS $flags /Ilib tests/arduino_benchmark_fixture.c lib/asyncfatfs.c lib/fat_standard.c /Fo`"$directory/`"" *> "$directory/c-build.log"
        if ($LASTEXITCODE) { throw "C compilation failed: $profile" }
        $sizes = if ($profile -eq 'native') { @(1, 2, 257, 2048, 4096) } else { @(2048) }
        foreach ($size in $sizes) {
            $binary = "$directory/benchmark-$size.exe"
            & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c++14 /EHsc /O2 /W3 /WX /D_CRT_SECURE_NO_WARNINGS /DBENCH_FILE_SIZE_MB=$FileSizeMegabytes /DBENCH_BUFFER_SIZE=$size $flags /Itests/arduino_shim /Ilib tests/arduino_benchmark.cpp `"$directory/arduino_benchmark_fixture.obj`" `"$directory/asyncfatfs.obj`" `"$directory/fat_standard.obj`" /Fo`"$directory/benchmark-$size.obj`" /Fe`"$binary`" /link /INCREMENTAL:NO" *> "$directory/cpp-$size.log"
            if ($LASTEXITCODE) { throw "C++ compilation failed: $profile/$size" }
            & $binary *> "$directory/result-$size.log"
            if ($LASTEXITCODE) { throw "Benchmark regression failed: $profile/$size" }
            Write-Output "$profile/$size`: passed."
        }
    }
    foreach ($profile in @('native', 'multi')) {
        if ($profile -notin $Profiles) { continue }
        $directory = "$root/$profile"
        $flags = if ($profile -eq 'multi') { '/DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2 /DAFATFS_READ_SESSION_QUERY=1' } else { '' }
        $flags += " $debugFlags"
        & cmd /c "`"$vcvars`" >nul && cl /nologo /std:c++14 /EHsc /O2 /W3 /WX /DBENCH_FILE_SIZE_MB=$FileSizeMegabytes $flags /Itests/arduino_shim /Ilib tests/arduino_spi_integration.cpp `"$root/arduino_spi_driver.obj`" `"$root/benchmark_card.obj`" `"$directory/asyncfatfs.obj`" `"$directory/fat_standard.obj`" /Fo`"$directory/spi-integration.obj`" /Fe`"$directory/spi-integration.exe`" /link /INCREMENTAL:NO" *> "$directory/spi-integration-build.log"
        if ($LASTEXITCODE) { throw 'SPI integration compilation failed.' }
        & "$directory/spi-integration.exe" *> "$directory/spi-integration-result.log"
        if ($LASTEXITCODE) { throw 'SPI integration regression failed.' }
        Write-Output "SPI integration/$profile`: passed."
    }
} finally { Pop-Location }
