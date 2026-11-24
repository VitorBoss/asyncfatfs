"""Audit compiled debug/release objects: no study code or writable storage in release."""
import argparse
import json
from pathlib import Path
import re
import subprocess


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, default=Path('tests/build/write-phases'))
    args = parser.parse_args()
    compiler = Path.home() / '.platformio/packages/toolchain-gccarmnoneeabi/bin'
    expected = {'benchmark': 2058, 'library_after': 9648, 'after': 56, 'stm32_port': 108, 'benchmark_card': 0}
    study_symbols = {'afatfs_metadataOperationPending', 'afatfs_writeDiagnosticPhase',
                     'sdcard_isWaitingForCard', 'benchmarkWaitingForCard'}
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
            assert total == baseline, (profile, name, total, baseline)
            report['ram'][profile][name] = total
            names = subprocess.run([str(compiler / 'arm-none-eabi-nm.exe'), str(path)],
                                   capture_output=True, text=True, check=True).stdout
            symbols.update(line.split()[-1] for line in names.splitlines() if line.split())
        if profile == 'debug':
            assert study_symbols <= symbols, study_symbols - symbols
        else:
            assert not study_symbols & symbols, study_symbols & symbols
            assert not any('findFreeDiagnosticPhase' in name for name in symbols)
        benchmark = (args.directory / profile / 'arm/benchmark.o').read_bytes()
        for marker in (b'Write diagnostic:', b'Write phase: ', b'Dominant metadata phase:', b'Max write latency:',
                       b'Find-free detail total:', b'allocation.find_free.bitmap_scan',
                       b'allocation.find_free.cache_pressure', b'allocation.find_free.cache_flush',
                       b'allocation.find_free.bitmap_read', b'allocation.find_free.bitmap_chain'):
            assert (marker in benchmark) == (profile == 'debug'), (profile, marker)
    (args.directory / 'guard-audit.json').write_text(json.dumps(report, indent=2) + '\n')
    print('Debug/release: study symbols and strings guarded; writable storage unchanged in every compiled unit.')


if __name__ == '__main__':
    main()
