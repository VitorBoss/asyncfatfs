"""Compile the repository's C library with the same flags as the benchmark."""
from pathlib import Path

Import('env')

library = Path(env['PROJECT_DIR']).resolve().parents[1] / 'lib'
env.Append(CPPPATH=[str(library)])
# The C++ port includes SPI.h. PlatformIO builds the framework SPI library once;
# compiling SPI.cpp/spi_com.c manually as well would duplicate their symbols.
objects = env.BuildLibrary('$BUILD_DIR/asyncfatfs', str(library),
                           src_filter=['+<asyncfatfs.c>', '+<fat_standard.c>'])
env.Append(LIBS=[objects])
