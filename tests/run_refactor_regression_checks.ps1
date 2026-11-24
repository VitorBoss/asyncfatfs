param([string]$WorkspaceDirectory = 'tests/build/refactor-regression-20261123/validation', [string[]]$SelectedCases = @())
$ErrorActionPreference = 'Stop'
$workspace = (Resolve-Path $WorkspaceDirectory).Path
Push-Location $workspace
try {
    New-Item -ItemType Directory -Force suites | Out-Null
    $cases = [ordered]@{
        functional = { & ./tests/run_exfat_tests.ps1 -CompileLegacy }
        multiread = { & ./tests/run_multiread_tests.ps1 -OutputDirectory suites/multiread }
        query = { & ./tests/run_multiread_tests.ps1 -ReadSessionQuery -OutputDirectory suites/query }
        layout = { & ./tests/run_layout_tests.ps1 -OutputDirectory suites/layout }
        batching = { & ./tests/run_io_batching_tests.ps1 -OutputDirectory suites/batching }
        stack_parser = { python tests/test_pic24_stack_budget.py; if ($LASTEXITCODE) { throw 'Stack parser tests failed.' } }
        fat_lfn_cuts = { & ./tests/run_fat_lfn_powercut.ps1 -Torn -OutputDirectory suites/fat-lfn-cuts }
        exfat_cuts = { & ./tests/run_exfat_powercut.ps1 -OutputDirectory suites/exfat-cuts }
        exfat_api_cuts = { & ./tests/run_exfat_powercut.ps1 -Api -OutputDirectory suites/exfat-api-cuts }
        interop_x64_mbr = { & ./tests/run_exfat_interop.ps1 -Architecture x64 -PartitionTable mbr }
        interop_x64_gpt = { & ./tests/run_exfat_interop.ps1 -Architecture x64 -PartitionTable gpt }
        interop_x86_mbr = { & ./tests/run_exfat_interop.ps1 -Architecture x86 -PartitionTable mbr }
        interop_x86_gpt = { & ./tests/run_exfat_interop.ps1 -Architecture x86 -PartitionTable gpt }
    }
    $results = [ordered]@{}
    $reportPath = if ($SelectedCases.Count) { 'suites/retry-report.json' } else { 'suites/report.json' }
    foreach ($name in $cases.Keys) {
        if ($SelectedCases.Count -and $name -notin $SelectedCases) { continue }
        $started = [DateTime]::UtcNow
        try {
            & $cases[$name] *> "suites/$name.log"
            $results[$name] = @{ passed = $true; seconds = ([DateTime]::UtcNow - $started).TotalSeconds }
            Write-Output "$name`: passed."
        } catch {
            $results[$name] = @{ passed = $false; error = ($_ | Out-String); seconds = ([DateTime]::UtcNow - $started).TotalSeconds }
            Write-Output "$name`: FAILED; see suites/$name.log."
        }
        $results | ConvertTo-Json -Depth 8 | Set-Content $reportPath
    }
    if (@($results.Values | Where-Object { !$_.passed }).Count) { throw 'Some regression suites failed; see suites/retry-report.json.' }
} finally { Pop-Location }
