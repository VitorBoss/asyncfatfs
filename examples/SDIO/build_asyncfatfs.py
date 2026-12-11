"""Build the local asyncfatfs checkout and repository SDIO, without SPI diskio.c."""
import os
import sys
from pathlib import Path
Import('env')

example = Path(env['PROJECT_DIR']).resolve()
repository = example.parents[1]
asyncfatfs = Path(os.environ.get('ASYNCFATFS_ROOT', str(repository))).resolve()
if not (asyncfatfs / 'lib/asyncfatfs.c').is_file():
    raise RuntimeError('Set ASYNCFATFS_ROOT to the asyncfatfs checkout')
env.Append(CPPPATH=[str(asyncfatfs / 'lib'), str(example / 'native'),
                   str(example / 'backend')])
sys.path.insert(0, str(example))
debug_mode = env.GetProjectOption('custom_afatfs_debug', 'auto').strip().lower()
if debug_mode not in ('auto', 'on', 'off'):
    raise RuntimeError('custom_afatfs_debug must be auto, on or off')
# Optional cache size (sectors). The DMA batch follows it, so one command can carry the whole cache.
cache_option = env.GetProjectOption('custom_afatfs_cache_sectors', '').strip()
cache_sectors = int(cache_option) if cache_option else None
if cache_sectors is not None and not 1 <= cache_sectors <= 511:
    raise RuntimeError('custom_afatfs_cache_sectors must be between 1 and 511')
if debug_mode != 'auto' or cache_sectors is not None:
    from debug_config import configure
    configuration = configure(asyncfatfs / 'lib', example / '.pio/afatfs_config' / env.subst('$PIOENV'), debug_mode == 'on',
                              cache_sectors)
    env.Append(CPPDEFINES=['AFATFS_EXTERNAL_CONFIG'], CPPPATH=[str(configuration)])
# Optional DMA batch (sectors); defaults to the cache size, or 8. A batch smaller
# than the cache lets the application refill the cache while a batch transfers.
batch_option = env.GetProjectOption('custom_afatfs_batch_sectors', '').strip()
if batch_option:
    batch_sectors = int(batch_option)
else:
    batch_sectors = cache_sectors if cache_sectors is not None else 8
# Optional per-direction batches (sectors); each defaults to the batch above.
direction_defines = []
for direction in ('read', 'write'):
    option = env.GetProjectOption('custom_afatfs_%s_batch_sectors' % direction, '').strip()
    if option:
        sectors = int(option)
        if not 1 <= sectors <= 511:
            raise RuntimeError('custom_afatfs_%s_batch_sectors must be between 1 and 511' % direction)
        batch_sectors = max(batch_sectors, sectors) if not batch_option else batch_sectors
        direction_defines.append(('AFATFS_%s_BATCH_SECTORS' % direction.upper(), sectors))
if not 1 <= batch_sectors <= 511:
    raise RuntimeError('custom_afatfs_batch_sectors must be between 1 and 511')
env.Append(CPPDEFINES=[('AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT', 2), ('AFATFS_READ_SESSION_QUERY', 1),
    ('AFATFS_USE_VECTOR_IO', 1), ('AFATFS_CACHE_ALIGNMENT', 32), ('AFATFS_IO_BATCH_SECTORS', batch_sectors),
    'ASYNCFS_ENABLE_EXFAT'] + direction_defines)
# PRE scripts run before the platform initializes CC/CXX and framework flags.
# Keep the live environment so BuildLibrary sees those later updates. Force
# the same configuration globally, including native SDIO IRQ observer sources.
env.Append(CCFLAGS=['-include', str(asyncfatfs / 'lib/asyncfatfs_config.h')])
for name, directory, sources in [
    ('asyncfatfs', asyncfatfs / 'lib', ['+<asyncfatfs.c>']),
    ('fat_standard', asyncfatfs / 'lib', ['+<fat_standard.c>']),
    ('sdio', example / 'native', ['+<SDIO.cpp>', '+<utility/sdio_com.c>']),
    ('asyncfatfs_sdio', example / 'backend', ['+<*.cpp>']),
]:
    objects = env.BuildLibrary('$BUILD_DIR/' + name, str(directory), src_filter=sources)
    env.Append(LIBS=[objects])
