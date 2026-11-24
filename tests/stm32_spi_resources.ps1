param([string]$Before = 'tests/build/spi-cpu-optimization/cmd18-before.cpp',
      [string]$OutputDirectory = 'tests/build/cmd18/resources',
      [switch]$DebugDiagnostics,
      [switch]$Production)
$ErrorActionPreference = 'Stop'
$metadata = Get-Content examples/sd_benchmark/.pio/build/STM32F446RE/idedata.json -Raw | ConvertFrom-Json
New-Item -ItemType Directory -Force $OutputDirectory | Out-Null
$compilerDirectory = Split-Path $metadata.cc_path
$framework = Join-Path $env:USERPROFILE '.platformio/packages/framework-arduinoststm32'
$common = @('-mcpu=cortex-m4', '-mthumb', '-mfpu=fpv4-sp-d16', '-mfloat-abi=hard', '-O3',
            '-ffunction-sections', '-fdata-sections', '-fstack-usage', '-fcallgraph-info=su', '-c')
$common += "-I$framework/libraries/SPI/src/utility"
if ($DebugDiagnostics) {
    $common += '-DAFATFS_DEBUG'
}
foreach ($include in $metadata.includes.build) {
    $common += "-I$include"
}
foreach ($definition in $metadata.defines) {
    $common += "-D$definition"
}
if ($Production) {
    $common += '-UAFATFS_DEBUG'
}
$sources = [ordered]@{
    before = $Before
    after = 'examples/sd_benchmark/diskio.c'
    stm32_port = 'examples/sd_benchmark/stm32_spi_port.c'
    benchmark_card = 'examples/sd_benchmark/benchmark_card.c'
    benchmark = 'examples/sd_benchmark/benchmark.cpp'
    SPI = "$framework/libraries/SPI/src/SPI.cpp"
    spi_com = "$framework/libraries/SPI/src/utility/spi_com.c"
    wiring_digital = "$framework/cores/arduino/wiring_digital.c"
    wiring_time = "$framework/cores/arduino/wiring_time.c"
    library_before = 'lib/asyncfatfs.c'
    library_after = 'lib/asyncfatfs.c'
}
foreach ($entry in $sources.GetEnumerator()) {
    $cpp = [IO.Path]::GetExtension($entry.Value) -eq '.cpp'
    $compiler = if ($cpp) { $metadata.cxx_path } else { $metadata.cc_path }
    $language = @(if ($cpp) { '-std=gnu++17'; '-fno-exceptions'; '-fno-rtti' } else { '-std=gnu17' })
    $features = if ($entry.Key -ne 'library_before') {
        @('-DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2', '-DAFATFS_READ_SESSION_QUERY=1')
    } else { @() }
    & $compiler @common @language @features $entry.Value -o "$OutputDirectory/$($entry.Key).o" 2> "$OutputDirectory/$($entry.Key).log"
    if ($LASTEXITCODE) { throw "ARM compilation failed: $($entry.Key)" }
}
foreach ($name in @('before', 'after', 'stm32_port', 'benchmark_card', 'benchmark', 'library_before', 'library_after')) {
    & "$compilerDirectory/arm-none-eabi-size.exe" -A "$OutputDirectory/$name.o" > "$OutputDirectory/$name.sections"
}
Write-Output "ARM objects, stack usage and call graphs saved in $OutputDirectory"
