"""Compile the portable C driver with XC16 and audit storage/internal stack.

SPI-board hooks, libc/compiler routines, indirect callbacks and interrupts are
outside the stack bound. The layout baseline is a C transcription of the old
C++ driver's runtime fields; XC16 cannot compile that C++ translation unit.
Use --baseline-driver to compare a captured C driver's actual storage instead.
Run optional_stack_budget.py --profile query into output/library-pic24 first.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess

from optional_stack_budget import static_storage
from pic24_stack_budget import analyze


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', default='C:/Program Files/Microchip/xc16/v2.10/bin/xc16-gcc.exe')
    parser.add_argument('--before', type=Path, default=Path('tests/build/spi-simplify/before.cpp'))
    parser.add_argument('--baseline-driver', type=Path, help='Compare RAM with this captured C driver instead of the historical C++ layout.')
    parser.add_argument('--output', type=Path, default=Path('tests/build/c-driver-regression'))
    parser.add_argument('--debug-diagnostics', action='store_true')
    parser.add_argument('--journal', action='store_true')
    parser.add_argument('--data-crc', type=int, choices=(0, 1), default=0)
    args = parser.parse_args()
    output = args.output / 'xc16'
    output.mkdir(parents=True, exist_ok=True)
    baseline = args.baseline_driver
    if baseline is None:
        previous = args.before.read_text(encoding='utf-8')
        fields = re.search(r'static struct \{(.*?)\} backend;', previous, re.S).group(1)
        fields = fields.replace('TransferState state;', 'uint8_t state;')
        baseline = output / 'previous-layout.c'
        baseline.write_text('#include "sdcard.h"\n#include "asyncfatfs_config.h"\n'
                            '#if AFATFS_NUM_CACHE_SECTORS != 8\n#error "Expected eight cache sectors"\n#endif\n'
                            'struct {\n' + fields + '\n} previousDriver;\n', encoding='utf-8')
    report = {'scope': __doc__, 'cache_sectors': 8, 'budget_exclusive': 400, 'results': []}
    if args.baseline_driver:
        report['baseline_driver'] = str(args.baseline_driver)
    for mode in ('normal', 'short'):
        flags = ['-mcpu=24FJ256GA702', '-std=c99', '-Os', '-Ilib', '-Iexamples/sd_benchmark',
                 '-DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2', '-DAFATFS_READ_SESSION_QUERY=1']
        if mode == 'short':
            flags.append('-fshort-enums')
        flags.append(f'-DSDCARD_USE_DATA_CRC={args.data_crc}')
        if args.debug_diagnostics:
            flags.append('-DAFATFS_DEBUG')
        if args.journal:
            flags.append('-DAFATFS_ENABLE_JOURNAL')
        assemblies = {}
        for name, source in [('driver', Path('examples/sd_benchmark/diskio.c')),
                             ('benchmark_card', Path('examples/sd_benchmark/benchmark_card.c')),
                             ('previous-layout', baseline)]:
            assembly = output / f'{name}-{mode}.s'
            for kind, destination in [('-S', assembly), ('-c', assembly.with_suffix('.o'))]:
                result = subprocess.run([args.compiler, *flags, kind, str(source), '-o', str(destination)],
                                        capture_output=True, text=True)
                destination.with_suffix(destination.suffix + '.log').write_text(result.stdout + result.stderr)
                if result.returncode:
                    raise RuntimeError(f'XC16 compilation failed: {destination}')
            assemblies[name] = assembly
        old_ram = sum(static_storage(assemblies['previous-layout']).values())
        new_ram = sum(static_storage(assemblies['driver']).values())
        new_ram += sum(static_storage(assemblies['benchmark_card']).values())
        assert old_ram > 0 and new_ram > 0, 'Driver state reservations were not counted.'
        library = args.output / 'library-pic24'
        combined = analyze([assemblies['driver'], assemblies['benchmark_card'],
                            library / f'after-default-query-{mode}-asyncfatfs.s',
                            library / f'after-default-query-{mode}-fat_standard.s'], 399)
        passed = new_ram <= old_ram and combined['conservative_internal_bytes'] < 400
        report['results'].append({'enums': mode, 'previous_layout_bytes': old_ram,
                                  'driver_and_bridge_bytes': new_ram, 'combined_stack': combined,
                                  'passed': passed})
        print(f'{mode}: RAM {old_ram} -> {new_ram}; internal library+driver stack '
              f'{combined["conservative_internal_bytes"]}; {"passed" if passed else "FAILED"}', flush=True)
    report['passed'] = all(item['passed'] for item in report['results'])
    (output / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    raise SystemExit(0 if report['passed'] else 1)


if __name__ == '__main__':
    main()
