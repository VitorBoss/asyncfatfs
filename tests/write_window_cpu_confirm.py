"""Freeze bounded window-distance optimization against both validated baselines."""
import json
from pathlib import Path
import shutil

from full_upstream_report import digest, fixed_clock

old = Path('tests/build/ordered-write-cpu/final')
root = Path('tests/build/write-window-cpu/final')
root.mkdir(parents=True, exist_ok=True)
for source, name in ((old / 'normal/lib', 'before'), (Path('lib'), 'normal')):
    shutil.copytree(source, root / name / 'lib', dirs_exist_ok=True)
for name, source in (('before', root / 'before/lib'), ('after', root / 'normal/lib')):
    target = root / f'{name}-bench/lib'
    shutil.copytree(source, target, dirs_exist_ok=True)
    path = target / 'asyncfatfs.c'
    path.write_text(fixed_clock(path.read_text(encoding='utf-8')), encoding='utf-8')
shutil.copytree(old / 'upstream', root / 'upstream', dirs_exist_ok=True)
shutil.copytree(old / 'before/lib', root / 'original/lib', dirs_exist_ok=True)
shutil.copytree(old / 'before-bench/lib', root / 'original-bench/lib', dirs_exist_ok=True)
for filename in ('harness.c', 'portability.h'):
    shutil.copyfile(old / filename, root / filename)
for schedule in ('serial', 'interleaved'):
    for kind in ('cpu', 'io'):
        for source, target in (('after', 'before'), ('after_multi', 'before_multi'),
                               ('after_query', 'before_query'), ('upstream', 'upstream')):
            shutil.copytree(old / f'{kind}-{schedule}-{source}',
                            root / f'{kind}-{schedule}-{target}', dirs_exist_ok=True)
for schedule in ('serial', 'interleaved'):
    for kind in ('cpu', 'io'):
        shutil.copytree(old / f'{kind}-{schedule}-before',
                        root / f'{kind}-{schedule}-original', dirs_exist_ok=True)
runner = Path('tests/run_ordered_write_cpu_confirmation.ps1').read_text()
runner = runner.replace('tests/build/ordered-write-cpu/final', str(root).replace('\\', '/'))
runner = runner.replace("'after_query', 'upstream'", "'after_query', 'original', 'upstream'")
runner = runner.replace("if ($variant -eq 'upstream')", "if ($variant -eq 'original') { 'original-bench' } elseif ($variant -eq 'upstream')")
Path('tests/run_write_window_cpu_confirmation.ps1').write_text(runner)
workspace = root / 'validation'
shutil.copytree(root / 'normal/lib', workspace / 'lib', dirs_exist_ok=True)
shutil.copytree(root / 'before/lib', workspace / 'before/lib', dirs_exist_ok=True)
(workspace / 'tests').mkdir(parents=True, exist_ok=True)
for path in Path('tests').iterdir():
    if path.is_file():
        shutil.copyfile(path, workspace / 'tests' / path.name)
shutil.copytree('tests/config', workspace / 'tests/config', dirs_exist_ok=True)
path = workspace / 'tests/config_common.h'
path.write_text(path.read_text().replace('#define AFATFS_NUM_CACHE_SECTORS 4', '#define AFATFS_NUM_CACHE_SECTORS 8'))
manifest = dict(upstream=json.loads((old / 'manifest.json').read_text())['upstream'],
    production={path.name: digest(path) for path in Path('lib').iterdir() if path.is_file()},
    sources={name: {path.name: digest(path) for path in (root / name / 'lib').iterdir() if path.is_file()}
             for name in ('before', 'normal', 'before-bench', 'after-bench', 'upstream', 'original', 'original-bench')},
    harness=digest(root / 'harness.c'))
(root / 'manifest.json').write_text(json.dumps(manifest, indent=2))
print(root)
