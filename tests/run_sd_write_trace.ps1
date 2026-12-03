param([string]$OutputDirectory = 'tests/build/write-sessions',
      [string]$BaselineIntegration = '',
      [switch]$InterruptTransfers,
      [ValidateSet(0, 1)][int]$DataCrc = 0)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
$root = (Resolve-Path $OutputDirectory).Path
if ($BaselineIntegration) {
    $baseline = (Resolve-Path $BaselineIntegration).Path
    if ($baseline -eq (Join-Path $root 'integration.exe')) { throw 'Baseline must be outside the output directory.' }
    & $baseline *> "$root/baseline-integration-result.log"
    if ($LASTEXITCODE) { throw 'Baseline SPI integration failed' }
}
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$vcvars = Join-Path $installation 'VC/Auxiliary/Build/vcvars64.bat'
$flags = '/DAFATFS_DEBUG /DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2 /DAFATFS_READ_SESSION_QUERY=1'
$flags += " /DSDCARD_USE_DATA_CRC=$DataCrc"
# Retained for older invocations; the driver and harness are always async.
$traceSource = if ($DataCrc) { 'tests/sd_spi_interrupt.cpp' } else { 'tests/sd_spi_no_crc.cpp' }
& {
    # The port stores one 32-bit HAL ISR pointer in existing command scratch.
    $vcvarsPort = Join-Path $installation 'VC/Auxiliary/Build/vcvars32.bat'
    & cmd /c "`"$vcvarsPort`" >nul && cl /nologo /std:c++14 /EHsc /O2 /W3 /WX $flags /Ilib tests/stm32_hal_spi_port.cpp /Fo`"$root/hal-port.obj`" /Fe`"$root/hal-port.exe`" /link /INCREMENTAL:NO" *> "$root/hal-port-build.log"
    if ($LASTEXITCODE) { throw 'HAL interrupt port test compilation failed' }
    & "$root/hal-port.exe" *> "$root/hal-port-result.log"
    if ($LASTEXITCODE) { throw 'HAL interrupt port test failed' }
}
& cmd /c "`"$vcvars`" >nul && cl /nologo /std:c11 /O2 /W3 /WX /c $flags /Ilib tests/arduino_spi_driver.c examples/sd_benchmark/benchmark_card.c lib/asyncfatfs.c lib/fat_standard.c tests/cmd25_metadata.c /Fo`"$root/`"" *> "$root/c-build.log"
if ($LASTEXITCODE) { throw 'Write trace C compilation failed' }
& cmd /c "`"$vcvars`" >nul && cl /nologo /std:c++14 /EHsc /O2 /W3 /WX $flags /Itests/arduino_shim /Ilib $traceSource `"$root/arduino_spi_driver.obj`" `"$root/benchmark_card.obj`" `"$root/cmd25_metadata.obj`" `"$root/fat_standard.obj`" /Fo`"$root/trace.obj`" /Fe`"$root/trace.exe`" /link /INCREMENTAL:NO" *> "$root/trace-build.log"
if ($LASTEXITCODE) { throw 'Write trace test compilation failed' }
& "$root/trace.exe" *> "$root/trace-result.log"
if ($LASTEXITCODE) { Get-Content "$root/trace-result.log"; throw 'Write trace test failed' }
Get-Content "$root/trace-result.log"
& cmd /c "`"$vcvars`" >nul && cl /nologo /std:c++14 /EHsc /O2 /W3 /WX $flags /DBENCH_FILE_SIZE_MB=4 /Itests/arduino_shim /Ilib tests/arduino_spi_integration.cpp `"$root/arduino_spi_driver.obj`" `"$root/benchmark_card.obj`" `"$root/asyncfatfs.obj`" `"$root/fat_standard.obj`" /Fo`"$root/integration.obj`" /Fe`"$root/integration.exe`" /link /INCREMENTAL:NO" *> "$root/integration-build.log"
if ($LASTEXITCODE) { throw 'Write trace integration compilation failed' }
& "$root/integration.exe" *> "$root/integration-result.log"
if ($LASTEXITCODE) { Get-Content "$root/integration-result.log" -Tail 30; throw 'Write trace integration failed' }
Get-Content "$root/integration-result.log"
if ($BaselineIntegration) {
    $old = [regex]::Match((Get-Content "$root/baseline-integration-result.log" -Raw), '(?m)^IO,(\d+),(\d+),(\d+)')
    $new = [regex]::Match((Get-Content "$root/integration-result.log" -Raw), '(?m)^IO,(\d+),(\d+),(\d+)')
    if (!$old.Success -or !$new.Success) { throw 'Missing SPI I/O counters' }
    if ($old.Groups[1].Value -ne $new.Groups[1].Value -or $old.Groups[2].Value -ne $new.Groups[2].Value) {
        throw 'SPI sector I/O changed'
    }
    if ($new.Groups[3].Value -ne $old.Groups[3].Value) { throw 'Interrupt refactor changed SPI command count' }
    [ordered]@{
        reads = [uint32]$new.Groups[1].Value
        writes = [uint32]$new.Groups[2].Value
        commands_before = [uint32]$old.Groups[3].Value
        commands_after = [uint32]$new.Groups[3].Value
    } | ConvertTo-Json | Set-Content "$root/io-comparison.json"
    Write-Output "SPI sectors unchanged; commands $($old.Groups[3].Value) -> $($new.Groups[3].Value)."
}
