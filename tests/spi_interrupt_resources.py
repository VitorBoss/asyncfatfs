"""Compare production ARM storage and conservative internal stack, including SPI IRQ.

Compile with stm32_spi_resources.ps1 -Production -CompileHalSpi -BeforePort ... .
Uncompiled external leaves, other interrupts, application callbacks and extended
floating-point exception frames remain outside this analysis. The IRQ bound
includes HAL's indirect 8-bit ISR paths and the basic 32-byte exception frame.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess


def storage(directory, name):
    source = (directory / f'{name}.sections').read_text()
    return sum(int(match[1]) for match in re.finditer(
        r'^\s*\.(?:bss|data)(?:\.\S+)?\s+(\d+)\s+', source, re.M))


def graph(directory, names):
    frames = {}
    edges = {}
    for name in names:
        source = (directory / f'{name}.ci').read_text()
        for node in re.findall(r'node:\s*\{(.*?)\}', source, re.S):
            title = re.search(r'title:\s*"([^"]+)"', node)[1]
            size = re.search(r'\\n(\d+) bytes \(static\)', node)
            if size:
                frames[title] = int(size[1])
        for edge in re.findall(r'edge:\s*\{(.*?)\}', source, re.S):
            caller = re.search(r'sourcename:\s*"([^"]+)"', edge)[1]
            callee = re.search(r'targetname:\s*"([^"]+)"', edge)[1]
            edges.setdefault(caller, set()).add(callee)
    return frames, edges


def bound(frames, edges, root, active=()):
    assert root not in active, active + (root,)
    descendants = [bound(frames, edges, child, active + (root,))
                   for child in edges.get(root, ()) if child in frames]
    size, path = max(descendants, default=(0, []))
    return frames[root] + size, [root] + path


def hal_word_tail_calls(directory, frames, edges, dispatch):
    """Verify the F4 word handlers restore their leaf frame before HAL close."""
    compiler = Path.home() / '.platformio/packages/toolchain-gccarmnoneeabi/bin'
    assembly = subprocess.run([str(compiler / 'arm-none-eabi-objdump.exe'), '-dr',
                               str(directory / 'hal_spi.o')], capture_output=True, text=True, check=True).stdout
    (directory / 'hal_spi.dis').write_text(assembly)
    proven = []
    for direction in ('Rx', 'Tx'):
        symbol = f'SPI_2lines{direction}ISR_16BIT'
        names = [name for name in frames if name.endswith(':' + symbol)]
        assert len(names) == 1, names
        name = names[0]
        body = re.search(r'<' + symbol + r'>:\n(.*?)(?=\nDisassembly of section|\Z)', assembly, re.S)[1]
        assert frames[name] == 4 and re.findall(r'push\s+\{([^}]+)\}', body) == ['r4']
        assert 'R_ARM_THM_CALL' not in body
        assert re.search(r'ldr\.w\s+r4, \[sp\], #4\n[^\n]*\bb\.w\b[^\n]*\n'
                         r'[^\n]*R_ARM_THM_JUMP24\s+SPI_CloseRxTx_ISR', body)
        targets = [child for child in edges.get(name, ()) if child.endswith(':SPI_CloseRxTx_ISR')]
        assert len(targets) == 1, targets
        # HAL dispatch frame remains live, but the ISR's four-byte leaf frame
        # is gone before its tail branch to close. Bound both alternatives.
        edges[name].remove(targets[0])
        edges.setdefault(dispatch, set()).add(targets[0])
        proven.append(symbol + ' -> SPI_CloseRxTx_ISR (4-byte frame restored)')
    return proven


def verify_rx_fast_dispatch(directory, frames):
    """Keep the production IRQ fast path inline and stackless in this SDK."""
    compiler = Path.home() / '.platformio/packages/toolchain-gccarmnoneeabi/bin'
    assembly = subprocess.run([str(compiler / 'arm-none-eabi-objdump.exe'), '-dr',
                               str(directory / 'stm32_port.o')], capture_output=True, text=True, check=True).stdout
    body = re.search(r'<SPI2_IRQHandler>:\n(.*?)(?=\nDisassembly of section|\Z)', assembly, re.S)[1]
    (directory / 'rx-dispatch.dis').write_text(body)
    if 'sdcardSpi_receiveWords' not in body:
        return None
    assert 'R_ARM_THM_JUMP24\tHAL_SPI_IRQHandler' in body
    assert not re.search(r'\b(?:push|pop|bl|blx)\b|R_ARM_THM_CALL', body)
    assert frames['SPI2_IRQHandler'] == 0
    finishers = [name for name in frames if 'sdcardSpi_finishDummyRead' in name]
    if finishers:
        assert len(finishers) == 1 and frames[finishers[0]] == 0
        assert re.search(r'R_ARM_THM_JUMP24\s+\S*sdcardSpi_finishDummyRead', body)
        leaf = re.search(r'<[^>]*sdcardSpi_finishDummyRead[^>]*>:\n(.*?)(?=\nDisassembly of section|\Z)', assembly, re.S)[1]
        assert not re.search(r'\b(?:push|pop|bl|blx)\b|R_ARM_THM_CALL', leaf)
    return 'inline RX; no calls/frame; fallback tail branch to HAL'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--directory', type=Path, default=Path('tests/build/spi-interrupt/production/arm'))
    parser.add_argument('--spi-class', action='store_true', help='Account for SPIClass and its 32-byte port increase.')
    parser.add_argument('--baseline-spi-class', action='store_true', help='The before port also uses SPIClass.')
    args = parser.parse_args()
    if args.baseline_spi_class and not args.spi_class:
        parser.error('--baseline-spi-class requires --spi-class')
    directory = args.directory
    report = {'cache_sectors': 8, 'ram': {}, 'stack': {}, 'scope': __doc__}
    report['hal_writable_bytes'] = storage(directory, 'hal_spi')
    assert report['hal_writable_bytes'] == 0
    for label, previous, current in [('driver', 'before', 'after'),
                                     ('port', 'port_before', 'stm32_port'),
                                     ('library', 'library_before', 'library_after')]:
        old = storage(directory, previous)
        new = storage(directory, current)
        if label == 'port' and args.spi_class:
            new += storage(directory, 'SPI')
            if args.baseline_spi_class:
                old += storage(directory, 'SPI')
        expected_delta = 32 if label == 'port' and args.spi_class and not args.baseline_spi_class else 0
        assert new - old == expected_delta, (label, old, new)
        report['ram'][label] = {'before': old, 'after': new, 'delta': new - old}
    library = (directory / 'library_after.sections').read_text()
    assert re.search(r'^\s*\.bss\.afatfs_cache\s+4096\s', library, re.M)
    common = ['spi_com', 'wiring_digital', 'wiring_time', 'hal_spi']
    for label, names in [('before', ['library_before', 'before', 'port_before']),
                         ('after', ['library_after', 'after', 'stm32_port'])]:
        frames, edges = graph(directory, names + common + (['SPI'] if args.spi_class else []))
        roots = [name for name in frames if name.startswith(('afatfs_', 'sdcard'))]
        maximum, path = max(bound(frames, edges, root) for root in roots)
        report['stack'][label] = {'foreground_bytes': maximum, 'path': path}
        if 'SPI2_IRQHandler' in frames:
            # HAL dispatches 8-bit control and 8/16-bit full-duplex handlers.
            handlers = [name for name in frames if any(handler in name for handler in (
                'SPI_TxISR_8BIT', 'SPI_2linesTxISR_8BIT', 'SPI_2linesRxISR_8BIT',
                'SPI_2linesTxISR_16BIT', 'SPI_2linesRxISR_16BIT')) and not name.endswith('CRC')]
            assert handlers
            edges.setdefault('HAL_SPI_IRQHandler', set()).update(handlers)
            report['stack'][label]['verified_tail_calls'] = hal_word_tail_calls(
                directory, frames, edges, 'HAL_SPI_IRQHandler')
            for paced in [name for name in frames if 'sdcardSpi_pacedTransmit' in name]:
                edges.setdefault('HAL_SPI_IRQHandler', set()).add(paced)
                edges.setdefault(paced, set()).update(name for name in handlers if 'TxISR' in name)
                edges[paced].update(name for name in frames if 'sdcardSpi_transmitDummyWord' in name or
                                    'sdcardSpi_transmitWord' in name)
            for words in [name for name in frames if 'sdcardSpi_receiveWords' in name]:
                # Nonfinal dummy-word handler performs only MMIO and handle
                # bookkeeping. The last RX is restored to HAL before dispatch.
                for child in edges.get(words, ()):
                    assert 'sdcardSpi_finishDummyRead' in child and frames[child] == 0
                    assert not edges.get(child), edges.get(child)
                edges.setdefault('HAL_SPI_IRQHandler', set()).add(words)
            for joined in [name for name in frames if 'sdcardSpi_receiveAndTransmit' in name]:
                # The joined handler is installed only for RX count > 1 and
                # restores HAL's original RxISR before the final byte. Its RX
                # call cannot close. Its TX call follows draining RX, so that
                # RX count is still > 0 and this TX cannot close either.
                # Model these two nonfinal contexts separately; otherwise a
                # call graph invents a final HAL close under the joined frame.
                edges.setdefault('HAL_SPI_IRQHandler', set()).add(joined)
                for bits in (8, 16):
                    for direction in ('Rx', 'Tx'):
                        matching = [name for name in handlers if name.endswith(f'SPI_2lines{direction}ISR_{bits}BIT')]
                        assert len(matching) == 1, matching
                        original = matching[0]
                        assert all('SPI_CloseRxTx_ISR' in child for child in edges.get(original, ()))
                        context = joined + f':nonfinal_{direction}_{bits}'
                        frames[context] = frames[original]
                        if direction == 'Tx':
                            wrappers = [name for name in frames if 'sdcardSpi_pacedTransmit' in name]
                            frames[context] += max((frames[name] for name in wrappers), default=0)
                        edges.setdefault(joined, set()).add(context)
            irq, irq_path = bound(frames, edges, 'SPI2_IRQHandler')
            if label == 'after' and (directory / 'stm32_port.o').exists():
                verified_dispatch = verify_rx_fast_dispatch(directory, frames)
                if verified_dispatch:
                    report['stack'][label]['rx_fast_dispatch'] = verified_dispatch
            report['stack'][label].update(irq_bytes=irq, irq_path=irq_path,
                                         exception_frame_bytes=32, with_spi_irq_bytes=maximum + irq + 32)
        if label == 'after':
            report['external_leaves'] = sorted({child for caller in frames
                for child in edges.get(caller, ()) if child not in frames})
    previous_bound = report['stack']['before'].get('with_spi_irq_bytes', report['stack']['before']['foreground_bytes'])
    assert report['stack']['after']['with_spi_irq_bytes'] <= previous_bound
    (directory / 'interrupt-comparison.json').write_text(json.dumps(report, indent=2) + '\n')
    print(f'ARM: port RAM delta {report["ram"]["port"]["delta"]}; foreground + SPI IRQ + exception frame '
          f'{report["stack"]["after"]["with_spi_irq_bytes"]} <= '
          f'{previous_bound} bytes before.')


if __name__ == '__main__':
    main()
