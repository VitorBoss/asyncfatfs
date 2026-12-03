"""Audit compiled debug/release objects: no study code or writable storage in release."""
import argparse
import json
from pathlib import Path
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, default=Path('tests/build/write-phases'))
    parser.add_argument('--spi-class', action='store_true')
    args = parser.parse_args()
    compiler = Path.home() / '.platformio/packages/toolchain-gccarmnoneeabi/bin'
    expected = {'benchmark': 2058, 'library_after': 9648, 'after': 56, 'stm32_port': 108, 'benchmark_card': 0}
    if args.spi_class:
        expected['stm32_port'] = 20
        expected['SPI'] = 120
    study_symbols = {'afatfs_metadataOperationPending', 'afatfs_writeDiagnosticPhase',
                     'sdcard_isWaitingForCard', 'benchmarkWaitingForCard',
                     'afatfs_findTraceBegin', 'afatfs_findTraceCapture', 'afatfs_findTraceGet',
                     'sdcard_writeTraceBegin', 'sdcard_writeTraceEnd', 'sdcard_writeTraceGet',
                     'sdcard_readTraceBegin', 'sdcard_readTraceEnd', 'sdcard_readTraceGet',
                     'benchmarkWriteTraceBegin', 'benchmarkWriteTraceEnd', 'benchmarkWriteTraceGet',
                     'benchmarkReadTraceBegin', 'benchmarkReadTraceEnd', 'benchmarkReadTraceGet',
                     'sdcardSpi_micros', 'sdcardSpi_interruptCount', 'sdcardSpi_finishTrace'}
    report = {'ram': {}, 'study_symbols_absent_in_production': True}
    for profile in ('debug', 'production'):
        symbols = set()
        report['ram'][profile] = {}
        for name, baseline in expected.items():
            path = args.directory / profile / 'arm' / f'{name}.o'
            sizes = subprocess.run([str(compiler / 'arm-none-eabi-size.exe'), '-A', str(path)],
                                   capture_output=True, text=True, check=True).stdout
            total = sum(int(match[1]) for match in re.finditer(
                r'^\s*\.(?:bss|data)(?:\.\S+)?\s+(\d+)\s+', sizes, re.M))
            if profile == 'debug' and name in ('library_after', 'after'):
                sized = subprocess.run([str(compiler / 'arm-none-eabi-nm.exe'), '-S', str(path)],
                                       capture_output=True, text=True, check=True).stdout
                state = 'afatfsFindStudy' if name == 'library_after' else 'sdcardWriteStudy'
                trace = re.search(r'^\S+\s+([0-9a-fA-F]+)\s+[bB]\s+' + state + '$', sized, re.M)
                assert trace, 'Expected bounded debug-only trace storage.'
                baseline += int(trace[1], 16)
                if name == 'after':
                    read = re.search(r'^\S+\s+([0-9a-fA-F]+)\s+[bB]\s+sdcardReadStudy$', sized, re.M)
                    assert read, 'Missing bounded read-pass counters.'
                    baseline += int(read[1], 16)
            if profile == 'debug' and name == 'stm32_port':
                # Optional HAL interrupt timing stamps are also debug-only.
                sized = subprocess.run([str(compiler / 'arm-none-eabi-nm.exe'), '-S', str(path)],
                                       capture_output=True, text=True, check=True).stdout
                for timing in ('spiTraceStarted', 'spiTraceElapsed', 'spiIrqCount', 'spiFailure', 'spiFinishStudy'):
                    trace = re.search(r'^\S+\s+([0-9a-fA-F]+)\s+[bB]\s+(?:_ZL\d+)?' + timing + '$', sized, re.M)
                    if trace:
                        baseline += int(trace[1], 16)
            assert total == baseline, (profile, name, total, baseline)
            report['ram'][profile][name] = total
            names = subprocess.run([str(compiler / 'arm-none-eabi-nm.exe'), str(path)],
                                   capture_output=True, text=True, check=True).stdout
            symbols.update(line.split()[-1] for line in names.splitlines() if line.split())
        if profile == 'debug':
            assert study_symbols <= symbols, study_symbols - symbols
        else:
            assert not study_symbols & symbols, study_symbols & symbols
            assert not any('findFreeDiagnosticPhase' in name or 'findTrace' in name or 'afatfsFindStudy' in name
                           or 'writeTrace' in name or 'sdcardWriteStudy' in name or 'sdcardReadStudy' in name or 'sdcard_trace' in name
                           for name in symbols)
        benchmark = (args.directory / profile / 'arm/benchmark.o').read_bytes()
        for marker in (b'Write diagnostic:', b'Write phase: ', b'Dominant metadata phase:', b'Max write latency:',
                       b'Find-free detail total:', b'allocation.find_free.bitmap_scan',
                       b'allocation.find_free.cache_pressure', b'allocation.find_free.cache_flush',
                       b'allocation.find_free.bitmap_read', b'allocation.find_free.bitmap_chain',
                       b'Find-free bitmap pass:', b'Find-free event:', b'Find-free dropped events:',
                       b'Bitmap eviction detail:', b'Bitmap eviction preference:',
                       b'Find-free search window:', b'Find-free cluster range:',
                       b'Find-free unrecorded cluster checks:', b'Write SPI commands:', b'Write SPI blocks:',
                       b'Write SPI time:', b'Write CMD25 session:', b'Write card wait:', b'Write CMD25 totals:',
                       b'Write CMD25 distribution:', b'SPI failure: state=', b'Read SPI time:',
                       b'Max read latency:', b'Read SPI commands:', b'Read SPI blocks:', b'Read card wait:',
                       b'Read CMD18 session:', b'Read CMD18 totals:', b'Read CMD18 distribution:'):
            assert (marker in benchmark) == (profile == 'debug'), (profile, marker)
    (args.directory / 'guard-audit.json').write_text(json.dumps(report, indent=2) + '\n')
    print('Debug/release: study guarded; only named debug state adds RAM; production matches the selected port budget.')


if __name__ == '__main__':
    main()
