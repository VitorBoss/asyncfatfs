"""Freeze post-refactor regression sources and benchmark references."""
import json
import shutil
from pathlib import Path
from full_upstream_report import digest, fixed_clock

root = Path('tests/build/refactor-regression-20261123')
old = Path('tests/build/write-window-cpu/final')
root.mkdir(parents=True, exist_ok=True)
assert not (root / 'manifest.json').exists(), 'Use a new destination for a new campaign.'
for source, name in ((old / 'normal/lib', 'before'), (Path('lib'), 'normal'),
                     (old / 'original/lib', 'original'), (old / 'upstream/lib', 'upstream')):
    target = root / name / 'lib'
    shutil.copytree(source, target)
for name in ('before', 'after', 'original'):
    source = root / ('normal' if name == 'after' else name) / 'lib'
    target = root / f'{name}-bench/lib'
    shutil.copytree(source, target)
    path = target / 'asyncfatfs.c'
    path.write_text(fixed_clock(path.read_text(encoding='utf-8')), encoding='utf-8')
for filename in ('harness.c', 'portability.h'):
    shutil.copyfile(old / filename, root / filename)
workspace = root / 'validation'
shutil.copytree(root / 'normal/lib', workspace / 'lib')
shutil.copytree(root / 'before/lib', workspace / 'before/lib')
(workspace / 'tests').mkdir(parents=True)
for path in Path('tests').iterdir():
    if path.is_file():
        shutil.copyfile(path, workspace / 'tests' / path.name)
shutil.copytree('tests/config', workspace / 'tests/config')
path = workspace / 'tests/config_common.h'
path.write_text(path.read_text().replace('#define AFATFS_NUM_CACHE_SECTORS 4', '#define AFATFS_NUM_CACHE_SECTORS 8'))
for directory in ('vendor', 'external-tools'):
    shutil.copytree(Path('tests/build') / directory, workspace / 'tests/build' / directory)
runner = Path('tests/run_write_window_cpu_confirmation.ps1').read_text()
runner = runner.replace('tests/build/write-window-cpu/final', root.as_posix())
Path('tests/run_refactor_regression_cpu.ps1').write_text(runner)
manifest = dict(upstream=json.loads((old / 'manifest.json').read_text())['upstream'],
    production={path.name: digest(path) for path in Path('lib').iterdir() if path.is_file()},
    sources={name: {path.name: digest(path) for path in (root / name / 'lib').iterdir() if path.is_file()}
             for name in ('before', 'normal', 'before-bench', 'after-bench', 'original', 'original-bench', 'upstream')},
    harness=digest(root / 'harness.c'))
(root / 'manifest.json').write_text(json.dumps(manifest, indent=2))
print(root)
