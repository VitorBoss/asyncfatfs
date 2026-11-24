"""Prepare stable write-run ordering and transient timestamp-store experiments."""
from pathlib import Path
import shutil

from full_upstream_report import fixed_clock

root = Path('tests/build/cache-miss-cpu-20261123')
source = Path('lib/asyncfatfs.c').read_text(encoding='utf-8')
start = source.index('    // Discover a consecutive run in the existing write order.')
end = source.index('    if (blockCount >= AFATFS_MIN_MULTIPLE_BLOCK_WRITE_COUNT)', start)
old = source[start:end]
scan = old[old.index('    uint32_t blockCount = 1;'):]
scan = scan[:scan.index('    blockCount = MAX(')]
helper = '''#ifdef AFATFS_MIN_MULTIPLE_BLOCK_WRITE_COUNT
/**
 * @brief Describe the same timestamp-ordered write run without repeated eligibility scans.
 * @param cacheIndex Index of the first page selected for submission.
 * @return Cached consecutive run length, extended by the existing erase hint when larger.
 */
static uint32_t afatfs_cachedWriteRunLength(int cacheIndex)
{
    const afatfsCacheBlockDescriptor_t *cacheDescriptor = &afatfs.cacheDescriptor[cacheIndex];
#if AFATFS_NUM_CACHE_SECTORS <= 8
    uint8_t ordered[AFATFS_NUM_CACHE_SECTORS];
    uint8_t readyCount = 0;
    uint32_t blockCount = 1;
    uint32_t previousTime = cacheDescriptor->writeTimestamp;
    for (int index = 0; index < AFATFS_NUM_CACHE_SECTORS; index++) {
        const afatfsCacheBlockDescriptor_t *candidate = &afatfs.cacheDescriptor[index];
        if (candidate->state != AFATFS_CACHE_STATE_DIRTY || candidate->locked ||
            candidate->writeTimestamp <= previousTime) {
            continue;
        }
        uint8_t position = readyCount;
        while (position > 0 &&
            afatfs.cacheDescriptor[ordered[position - 1]].writeTimestamp > candidate->writeTimestamp) {
            ordered[position] = ordered[position - 1];
            position--;
        }
        ordered[position] = (uint8_t)index;
        readyCount++;
    }
    for (uint8_t position = 0; position < readyCount && blockCount < AFATFS_NUM_CACHE_SECTORS &&
             blockCount <= UINT32_MAX - cacheDescriptor->sectorIndex; position++) {
        const afatfsCacheBlockDescriptor_t *candidate = &afatfs.cacheDescriptor[ordered[position]];
        // The legacy traversal skips every remaining entry with the selected timestamp.
        if (candidate->writeTimestamp <= previousTime) {
            continue;
        }
        if (candidate->sectorIndex != cacheDescriptor->sectorIndex + blockCount) {
            break;
        }
        previousTime = candidate->writeTimestamp;
        blockCount++;
    }
#else
''' + scan + '''#endif
    return MAX(blockCount, cacheDescriptor->consecutiveEraseBlockCount);
}
#endif

'''
insert = source.rfind('/**', 0, source.index('static void afatfs_cacheFlushSector(int cacheIndex)'))
ordered = source[:insert] + helper + source[insert:]
assert ordered.count(old) == 1
ordered = ordered.replace(old, '    uint32_t blockCount = afatfs_cachedWriteRunLength(cacheIndex);\n')
old_tick = '''        afatfs.cacheDescriptor[primaryIndex].accessTimestamp = ++afatfs.cacheTimer;
        if (!fat_isFreeSpace(sector.fat32[offset] & 0x0FFFFFFFU) || afatfs_clusterIsReserved(candidate)) {
            afatfs_sealCollections();
            return false;
        }
        afatfs.cacheDescriptor[primaryIndex].accessTimestamp = ++afatfs.cacheTimer;'''
new_tick = '''        if (!fat_isFreeSpace(sector.fat32[offset] & 0x0FFFFFFFU) || afatfs_clusterIsReserved(candidate)) {
            afatfs.cacheDescriptor[primaryIndex].accessTimestamp = ++afatfs.cacheTimer;
            afatfs_sealCollections();
            return false;
        }
        // The pure occupancy/reservation checks cannot observe the intermediate
        // read timestamp. Preserve its logical tick and the final acquisition age.
        afatfs.cacheTimer += 2;
        afatfs.cacheDescriptor[primaryIndex].accessTimestamp = afatfs.cacheTimer;'''
assert source.count(old_tick) == ordered.count(old_tick) == 1
ticks = source.replace(old_tick, new_tick)
combined = ordered.replace(old_tick, new_tick)
for name, candidate in (('ordered', ordered), ('ticks', ticks), ('combined', combined)):
    shutil.copytree('lib', root / name / 'lib', dirs_exist_ok=True)
    (root / f'{name}-production.c').write_text(candidate, encoding='utf-8')
    (root / name / 'lib/asyncfatfs.c').write_text(fixed_clock(candidate), encoding='utf-8')
shutil.copyfile(root / 'experiment.json', root / 'allocation-experiment.json')
for name in ('before', 'upstream'):
    shutil.copytree(root / f'cpu-interleaved-{name}', root / f'allocation-cpu-interleaved-{name}', dirs_exist_ok=True)
runner = Path('tests/run_cache_miss_cpu_experiment.ps1').read_text()
runner = runner.replace("@('before', 'fused', 'write', 'mixed', 'upstream')",
    "@('before', 'ordered', 'ticks', 'combined', 'upstream')")
Path('tests/run_write_run_cpu_experiment.ps1').write_text(runner)
