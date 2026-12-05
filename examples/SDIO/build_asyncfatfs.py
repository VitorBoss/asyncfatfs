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
if debug_mode != 'auto':
    from debug_config import configure
    configuration = configure(asyncfatfs / 'lib', example / '.pio/afatfs_config' / env.subst('$PIOENV'), debug_mode == 'on')
    env.Append(CPPDEFINES=['AFATFS_EXTERNAL_CONFIG'], CPPPATH=[str(configuration)])
env.Append(CPPDEFINES=[('AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT', 2), ('AFATFS_READ_SESSION_QUERY', 1),
    ('AFATFS_USE_VECTOR_IO', 1), ('AFATFS_CACHE_ALIGNMENT', 32), ('AFATFS_IO_BATCH_SECTORS', 8)])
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
