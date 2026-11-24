"""Independent AB/BA confirmation using the already validated standard binaries."""
from pathlib import Path
import subprocess
import json
import statistics
from full_upstream_report import log_data

root = Path('tests/build/write-window-cpu/final')
out = root / 'confirmation'
out.mkdir(exist_ok=True)
variants = ('original', 'before', 'after')
for warmup in range(3):
    for name in variants:
        subprocess.run([str(root / f'cpu-interleaved-{name}/benchmark.exe'), '1'],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
samples = {name: {} for name in variants}
for trial in range(31):
    order = variants if trial % 2 == 0 else variants[::-1]
    for name in order:
        with (out / f'{trial}-{name}.csv').open('w') as stdout, (out / f'{trial}-{name}.log').open('w') as stderr:
            subprocess.run([str(root / f'cpu-interleaved-{name}/benchmark.exe'), '1'],
                           stdout=stdout, stderr=stderr, check=True)
        records, _ = log_data(out / f'{trial}-{name}.log', True)
        for key, record in records.items():
            samples[name].setdefault(key, []).append(record['cycles'] / record['bytes'])
    print(f'Confirmation {trial + 1}/31 passed.', flush=True)
report = {'samples': samples, 'paired': {}}
for name in ('original', 'before'):
    report['paired'][name] = {key: statistics.median([(right / left - 1) * 100 for left, right in
        zip(samples[name][key], samples['after'][key])]) for key in samples[name]}
(out / 'report.json').write_text(json.dumps(report, indent=2))
print(json.dumps(report['paired'], indent=2))
