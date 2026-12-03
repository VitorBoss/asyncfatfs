"""Compile the dsPIC33EP512MU814 port plus current library/protocol with XC16.

The direct-call bound excludes original assembly SPI engine, timer, libc,
application callbacks and interrupt context. This is not whole-firmware stack.
"""
import json
from pathlib import Path
import subprocess
from optional_stack_budget import static_storage
from pic24_stack_budget import analyze

root = Path('tests/build/dspic33e-port/xc16')
root.mkdir(parents=True, exist_ok=True)
compiler = 'C:/Program Files/Microchip/xc16/v2.10/bin/xc16-gcc.exe'
sources = {
    'port': 'ports/dspic33e/sdcard_spi_port.c',
    'driver': 'examples/sd_benchmark/diskio.c',
    'library': 'lib/asyncfatfs.c',
    'fat': 'lib/fat_standard.c',
}
report = {'device': 'dsPIC33EP512MU814', 'scope': __doc__, 'profiles': []}
for short in (False, True):
    for crc in (0, 1):
        profile = root / f'{"short" if short else "normal"}-crc{crc}'
        profile.mkdir(exist_ok=True)
        flags = ['-mcpu=33EP512MU814', '-std=c99', '-Os', '-Ilib', '-Iexamples/sd_benchmark',
                 '-Iports/dspic33e', '-DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2',
                 '-DAFATFS_READ_SESSION_QUERY=1', f'-DSDCARD_USE_DATA_CRC={crc}']
        if short:
            flags.append('-fshort-enums')
        assemblies = []
        ram = {}
        for name, source in sources.items():
            assembly = profile / f'{name}.s'
            for kind, target in (('-S', assembly), ('-c', assembly.with_suffix('.o'))):
                result = subprocess.run([compiler, *flags, kind, source, '-o', str(target)], capture_output=True, text=True)
                target.with_suffix(target.suffix + '.log').write_text(result.stdout + result.stderr)
                if result.returncode:
                    raise RuntimeError(f'XC16 failed: {target}')
            assemblies.append(assembly)
            ram[name] = sum(static_storage(assembly).values())
        stack = analyze(assemblies, 399)
        assert ram['port'] == 20, ram
        assert stack['conservative_internal_bytes'] < 400, stack
        # Configuration must go through the supplied assembly function.
        port = assemblies[0].read_text()
        import re
        assert not re.search(r'\bmov(?:\.[a-z])?\s+\w+,\s*_SPI3CON1\b', port)
        assert '_SPI3_set' in port
        report['profiles'].append({'profile': profile.name, 'ram': ram, 'stack': stack})
        print(f'{profile.name}: port RAM {ram["port"]}; scoped C stack {stack["conservative_internal_bytes"]}', flush=True)
        result = subprocess.run([compiler, *flags, '-DAFATFS_DEBUG', '-c', sources['port'],
                                 '-o', str(profile / 'port-debug.o')], capture_output=True, text=True)
        (profile / 'port-debug.log').write_text(result.stdout + result.stderr)
        if result.returncode:
            raise RuntimeError(f'XC16 debug failed: {profile}')
(root / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
