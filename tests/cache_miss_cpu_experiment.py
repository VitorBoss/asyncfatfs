"""Prepare single-pass cache-miss selection candidates with identical replacement policy."""
import json
from pathlib import Path
import shutil

from full_upstream_report import digest, fixed_clock

root = Path('tests/build/cache-miss-cpu-20261123')
old = Path('tests/build/small-write-poll-cpu/final-dispatch')
root.mkdir(parents=True, exist_ok=True)
assert all(digest(path) == digest(old / 'normal/lib' / path.name) for path in Path('lib').iterdir() if path.is_file())
source = Path('lib/asyncfatfs.c').read_text(encoding='utf-8')
hit = '''    // Most reads hit an existing page, especially the shared FAT page. Avoid
    // evaluating eviction candidates until a miss actually requires one.
    for (int index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        if (afatfs.cacheDescriptor[index].sectorIndex == sectorIndex) {
            if (afatfs.cacheDescriptor[index].state == AFATFS_CACHE_STATE_EMPTY) {
                break;
            }
            afatfs.cacheDescriptor[index].accessTimestamp = ++afatfs.cacheTimer;
            return index;
        }
    }

'''
match = '''        if (afatfs.cacheDescriptor[i].sectorIndex == sectorIndex) {
            // Preserve the original empty matching slot's allocation priority.
            emptyIndex = i;
            break;
        }'''
replacement = '''        if (afatfs.cacheDescriptor[i].sectorIndex == sectorIndex) {
            if (afatfs.cacheDescriptor[i].state != AFATFS_CACHE_STATE_EMPTY) {
                afatfs.cacheDescriptor[i].accessTimestamp = ++afatfs.cacheTimer;
                return i;
            }
            // Preserve the original empty matching slot's allocation priority.
            emptyIndex = i;
            break;
        }'''
assert source.count(hit) == source.count(match) == 1
fused = source.replace(hit, '').replace(match, replacement)
conditional_hit = '    if (lookupFirst) {\n' + ''.join('    ' + line + '\n' for line in hit.rstrip().splitlines()) + '    }\n\n'
base = source.replace(hit, conditional_hit).replace(match, replacement)
base = base.replace('static AFATFS_INLINE int afatfs_allocateCacheSector(LBA_t sectorIndex, uint8_t **mirrorBuffer)',
    'static AFATFS_INLINE int afatfs_allocateCacheSector(LBA_t sectorIndex, uint8_t **mirrorBuffer, bool lookupFirst)')
base = base.replace(' * @return Descriptor index, or -1 when no cache page is eligible.',
    ' * @param lookupFirst True to optimize a likely hit with a separate lookup-only pass.\n'
    ' * @return Descriptor index, or -1 when no cache page is eligible.')
call = '    int cacheSectorIndex = afatfs_allocateCacheSector(physicalSectorIndex, mirrorBuffer);'
assert base.count(call) == 1
predicate = '(sectorFlags & (AFATFS_CACHE_READ | AFATFS_CACHE_WRITE | AFATFS_CACHE_LOCK | AFATFS_CACHE_METADATA)) !=\n        (AFATFS_CACHE_WRITE | AFATFS_CACHE_LOCK)'
write = base.replace(call, '    bool lookupFirst = ' + predicate + ';\n'
    '    int cacheSectorIndex = afatfs_allocateCacheSector(physicalSectorIndex, mirrorBuffer, lookupFirst);')
mixed = base.replace(call, '    bool lookupFirst = sectorFlags != AFATFS_CACHE_READ &&\n        ' + predicate + ';\n'
    '    int cacheSectorIndex = afatfs_allocateCacheSector(physicalSectorIndex, mirrorBuffer, lookupFirst);')
for name, candidate in (('before', source), ('fused', fused), ('write', write), ('mixed', mixed)):
    shutil.copytree('lib', root / name / 'lib', dirs_exist_ok=True)
    (root / f'{name}-production.c').write_text(candidate, encoding='utf-8')
    (root / name / 'lib/asyncfatfs.c').write_text(fixed_clock(candidate), encoding='utf-8')
shutil.copytree(old / 'upstream', root / 'upstream', dirs_exist_ok=True)
for filename in ('harness.c', 'portability.h'):
    shutil.copyfile(old / filename, root / filename)
for kind in ('cpu', 'io'):
    for source_name, name in (('after', 'before'), ('upstream', 'upstream')):
        shutil.copytree(old / f'{kind}-interleaved-{source_name}', root / f'{kind}-interleaved-{name}', dirs_exist_ok=True)
runner = Path('tests/run_small_write_dispatch_experiment.ps1').read_text()
runner = runner.replace('tests/build/small-write-poll-cpu', 'tests/build/cache-miss-cpu-20261123')
runner = runner.replace("@('before', 'dispatch', 'byte_dispatch', 'upstream')", "@('before', 'fused', 'write', 'mixed', 'upstream')")
Path('tests/run_cache_miss_cpu_experiment.ps1').write_text(runner)
(root / 'before-source.json').write_text(json.dumps({path.name: digest(path) for path in Path('lib').iterdir() if path.is_file()}, indent=2))
print(root)
