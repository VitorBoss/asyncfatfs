"""Compare ARM static storage and sum compiler-reported direct-call stack frames.

Run stm32_spi_resources.ps1 first. Bounds exclude application callbacks, interrupts,
and external functions absent from the compiled translation units; list those leaves.
"""
import json
import argparse
from pathlib import Path
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--directory', type=Path, default=Path('tests/build/cmd18/resources'))
directory = parser.parse_args().directory


def storage(name):
    sections = {}
    for line in (directory / f'{name}.sections').read_text().splitlines():
        match = re.match(r'\s*(\.(?:bss|data)(?:\.\S+)?)\s+(\d+)\s+', line)
        if match:
            sections[match[1]] = int(match[2])
    return sections


def graph(names):
    frames = {}
    edges = {}
    for name in names:
        source = (directory / f'{name}.ci').read_text()
        for node in re.findall(r'node:\s*\{(.*?)\}', source, re.S):
            title = re.search(r'title:\s*"([^"]+)"', node).group(1)
            size = re.search(r'\\n(\d+) bytes \(static\)', node)
            if size:
                frames[title] = int(size[1])
        for edge in re.findall(r'edge:\s*\{(.*?)\}', source, re.S):
            caller = re.search(r'sourcename:\s*"([^"]+)"', edge).group(1)
            callee = re.search(r'targetname:\s*"([^"]+)"', edge).group(1)
            edges.setdefault(caller, set()).add(callee)
    return frames, edges


def bound(frames, edges, root, active=()):
    if root in active:
        raise ValueError(f'Recursive path: {active + (root,)}')
    descendants = [bound(frames, edges, child, active + (root,))
                   for child in edges.get(root, ()) if child in frames]
    size, path = max(descendants, default=(0, []))
    return frames[root] + size, [root] + path


report = {'cache_sectors': 8, 'storage': {}, 'stack': {}}
old = storage('library_before')
new = storage('library_after')
assert old == new, (old, new)
assert new['.bss.afatfs_cache'] == 8 * 512, 'Expected eight 512-byte cache sectors.'
report['storage']['library_after'] = {'bytes': sum(new.values()), 'sections': new, 'unchanged': True}
old_bytes = sum(storage('before').values())
new_sections = {name: storage(name) for name in ('after', 'stm32_port', 'benchmark_card')}
new_bytes = sum(sum(sections.values()) for sections in new_sections.values())
assert new_bytes <= old_bytes, (old_bytes, new_bytes)
report['storage']['driver'] = {'before_bytes': old_bytes, 'after_bytes': new_bytes,
                               'sections': new_sections, 'not_increased': True}
for version in ('before', 'after'):
    port = 'SPI' if version == 'before' else 'stm32_port'
    frames, edges = graph([version, port, 'spi_com', 'wiring_digital', 'wiring_time'])
    roots = [name for name in frames if name.startswith('sdcard_')]
    maximum, path = max(bound(frames, edges, root) for root in roots)
    leaves = sorted({child for caller in frames for child in edges.get(caller, ()) if child not in frames})
    assert maximum < 400, (maximum, path)
    report['stack'][version] = {'known_direct_call_bytes': maximum, 'path': path,
                                'external_leaves': leaves}
assert report['stack']['after']['known_direct_call_bytes'] <= report['stack']['before']['known_direct_call_bytes']
report['stack_scope'] = __doc__
(directory / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
print(json.dumps(report, indent=2))
