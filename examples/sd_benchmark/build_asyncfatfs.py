"""Compile the repository's C library with the same flags as the benchmark."""
from pathlib import Path

Import('env')

library = Path(env['PROJECT_DIR']).resolve().parents[1] / 'lib'
framework = Path(env.PioPlatform().get_package_dir('framework-arduinoststm32'))
env.Append(CPPPATH=[str(library), str(framework / 'libraries/SPI/src'),
                   str(framework / 'libraries/SPI/src/utility')])
# Compile STM32duino's C SPI API directly, without the SPIClass C++ object.
env.BuildSources('$BUILD_DIR/sdcard-spi', str(framework / 'libraries/SPI/src/utility'),
                 src_filter=['+<spi_com.c>'])
objects = env.BuildLibrary('$BUILD_DIR/asyncfatfs', str(library),
                           src_filter=['+<asyncfatfs.c>', '+<fat_standard.c>'])
env.Append(LIBS=[objects])
