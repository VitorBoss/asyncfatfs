"""Derive debug/release configurations without editing the dependency."""
from pathlib import Path
import re


def configure(library, destination, debug):
    source = (Path(library) / 'asyncfatfs_config.h').read_text()
    start = source.index('#ifndef AFATFS_EXTERNAL_CONFIG\n') + len('#ifndef AFATFS_EXTERNAL_CONFIG\n')
    end = source.index('\n#else\n#include "afatfs_config.h"', start)
    settings = source[start:end]
    settings = re.sub(r'^[ \t]*#define AFATFS_DEBUG(?:[ \t]+[^\n]*)?$', '', settings, flags=re.M)
    if not debug:
        settings = re.sub(r'^[ \t]*#define AFATFS_DEBUG_VERBOSE(?:[ \t]+[^\n]*)?$', '', settings, flags=re.M)
    destination = Path(destination)
    destination.mkdir(parents=True, exist_ok=True)
    target = destination / 'afatfs_config.h'
    content = '#pragma once\n' + ('#define AFATFS_DEBUG\n' if debug else '') + settings
    if not target.exists() or target.read_text() != content:
        target.write_text(content)
    return destination
