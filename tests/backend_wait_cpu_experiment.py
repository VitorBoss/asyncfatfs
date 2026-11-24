"""Measure fast no-op allocation waits with both immediate and delayed backends."""
import json
from pathlib import Path
import shutil

from full_upstream_report import digest, fixed_clock

root = Path('tests/build/backend-wait-cpu-20261123')
old = Path('tests/build/small-write-poll-cpu/final-dispatch')
root.mkdir(parents=True, exist_ok=True)
source = Path('lib/asyncfatfs.c').read_text(encoding='utf-8')
needle = '''            if (file->operation.state.appendFreeCluster.phase == AFATFS_APPEND_FREE_CLUSTER_PHASE_COLLECT) {
                // Preserve the original increment and full sealing boundary.
                if (afatfs.cacheFlushInProgress) {
                    continue;
                }
                if (file->operation.state.appendFreeCluster.collectIdle != 63) {'''
replacement = '''            afatfsAppendFreeClusterPhase_e phase = file->operation.state.appendFreeCluster.phase;
            if (afatfs.cacheFlushInProgress) {
                // These phases only wait for the active write in READY/CLOSING,
                // the lifecycle states in which this poller is called.
                switch (phase) {
                    case AFATFS_APPEND_FREE_CLUSTER_PHASE_COLLECT:
                    case AFATFS_APPEND_FREE_CLUSTER_PHASE_BATCH_MARK_DURABLE:
                    case AFATFS_APPEND_FREE_CLUSTER_PHASE_BATCH_LINKS:
                    case AFATFS_APPEND_FREE_CLUSTER_PHASE_NEW_CLUSTER_DURABLE:
                    case AFATFS_APPEND_FREE_CLUSTER_PHASE_FAT_DURABLE:
                        continue;
                    default:
                        break;
                }
            }
            if (phase == AFATFS_APPEND_FREE_CLUSTER_PHASE_COLLECT) {
                // Preserve the original increment and full sealing boundary.
                if (file->operation.state.appendFreeCluster.collectIdle != 63) {'''
assert source.count(needle) == 1
wait = source.replace(needle, replacement)
attributes = '''#if defined(AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT) && !AFATFS_READ_SESSION_QUERY
AFATFS_INLINE
#elif defined(_MSC_VER)
__declspec(noinline)
#else
__attribute__((noinline))
#endif
/**
 * @brief Test whether an active backend write blocks advancement of shared allocation barriers.'''
assert source.count(attributes) == wait.count(attributes) == 1
inline = source.replace(attributes, 'AFATFS_INLINE\n/**\n * @brief Test whether an active backend write blocks advancement of shared allocation barriers.')
both = wait.replace(attributes, 'AFATFS_INLINE\n/**\n * @brief Test whether an active backend write blocks advancement of shared allocation barriers.')
for name, candidate in (('before', source), ('wait', wait), ('inline', inline), ('both', both)):
    shutil.copytree('lib', root / name / 'lib', dirs_exist_ok=True)
    (root / f'{name}-production.c').write_text(candidate, encoding='utf-8')
    (root / name / 'lib/asyncfatfs.c').write_text(fixed_clock(candidate), encoding='utf-8')
shutil.copytree(old / 'upstream', root / 'upstream', dirs_exist_ok=True)
shutil.copyfile(old / 'portability.h', root / 'portability.h')
harness = (old / 'harness.c').read_text()
restriction = '''#ifdef COMPARISON_CPU_ONLY
        if (latencyProfile != 0) {
            break;
        }
#endif'''
assert harness.count(restriction) == 1
harness = harness.replace(restriction, '')
harness = harness.replace('clusterSectors <= 8; clusterSectors *= 8', 'clusterSectors <= 1; clusterSectors *= 8')
(root / 'harness.c').write_text(harness)
runner = Path('tests/run_cache_miss_cpu_experiment.ps1').read_text()
runner = runner.replace('tests/build/cache-miss-cpu-20261123', 'tests/build/backend-wait-cpu-20261123')
runner = runner.replace("@('before', 'fused', 'write', 'mixed', 'upstream')", "@('before', 'wait', 'inline', 'both', 'upstream')")
runner = runner.replace('/DCOMPARISON_CPU_READ_PASSES=16', '/DCOMPARISON_CPU_READ_PASSES=1')
Path('tests/run_backend_wait_cpu_experiment.ps1').write_text(runner)
(root / 'before-source.json').write_text(json.dumps({path.name: digest(path) for path in Path('lib').iterdir() if path.is_file()}, indent=2))
print(root)
