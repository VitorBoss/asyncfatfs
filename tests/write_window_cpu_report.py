"""Validate bounded collection distance and publish paired measurements."""
import json
from pathlib import Path
import statistics

from small_write_cpu_validation import validate_final
from small_write_cpu_results import collect
from full_upstream_report import FIELDS
from mirror_profile_fix_report import object_code

root = Path('tests/build/write-window-cpu/final')
report = validate_final(root)
reference = collect(root, ('original',), 21)
for schedule in ('serial', 'interleaved'):
    original = reference[f'{schedule}-original']['io']
    current = report['results'][f'{schedule}-after']['io']
    for key in original:
        for field in (*FIELDS, 'fat1', 'fat2', 'directory', 'fat1_reads', 'fat2_reads',
                      'directory_reads', 'read_sessions', 'read_blocks', 'read_stops'):
            assert original[key][field] == current[key][field], (schedule, key, field)
    for filename in ('asyncfatfs', 'fat_standard'):
        expected = object_code(Path('tests/build/ordered-write-cpu/final') /
                               f'cpu-{schedule}-before/{filename}.obj')
        for kind in ('cpu', 'io'):
            assert object_code(root / f'{kind}-{schedule}-original/{filename}.obj') == expected
report['original_results'] = reference
report['original_paired_delta_percent'] = {}
confirmation = json.loads((root / 'confirmation/report.json').read_text())
assert all(len(values) == 31 for records in confirmation['samples'].values() for values in records.values())
report['confirmation'] = confirmation
lines = ['# CPU de escrita: limite da janela sem divisão', '',
    'A coleção compara a distância ao limite da janela sem divisão inteira. '
    'A janela é limitada a 128 e o passo codificado a 16; o produto cabe em '
    '32 bits. Janelas zero/um encerram imediatamente. A mesma página FAT '
    'limita a distância válida a 127. A equivalência foi conferida em todas '
    'as 264.192 combinações desses limites.', '',
    'A coleção preserva os dois incrementos lógicos da idade da primária e grava '
    'somente a idade final no caminho livre. Entrada ocupada/reservada mantém a '
    'visita única. As consultas intermediárias não observam timestamps nem fazem '
    'I/O. Ordenação, cache oito, reservas e barreiras permanecem iguais.', '',
    '21 pares alternados, MSVC x64 /O2, afinidade fixa, aquecimento e sem '
    'compilações concorrentes. 1 MiB por arquivo, FAT32 8.3, backend RAM. Ciclos '
    'incluem biblioteca/aplicação/backend; não são medidas de SD ou PIC24. '
    'Delta negativo é melhor e usa mediana das razões pareadas.', '']
lines += ['## Confirmação independente', '',
    'A rodada ampla ficou em +0,14% contra a versão anterior à ordenação para '
    'dois escritores/257 bytes/cluster512/intercalado. A confirmação independente '
    'usa os mesmos executáveis, três aquecimentos e 31 pares alternados, sem '
    'compilações concorrentes. Não substitui nem oculta a primeira rodada.', '',
    '| Caso intercalado | Delta contra original | Delta contra recebida |',
    '|---|---:|---:|']
for key, delta in confirmation['paired']['original'].items():
    lines.append(f"| {key} | {delta:+.2f}% | {confirmation['paired']['before'][key]:+.2f}% |")
lines += ['',
    'Dois escritores/257/cluster512: -1,53% contra original e -0,81% contra '
    'recebida na confirmação; a regressão histórica de +1,10% não se sustenta '
    'nessas rodadas. O resultado amplo próximo de zero impede alegar ganho '
    'estável de 1,53%. Pedidos4096 mantêm ganhos frente ao original em ambas '
    'as rodadas. Leituras têm resultados mistos, registrados integralmente.', '',
    'Tentativas não promovidas: somente idade de acesso '
    '(tests/build/write-age-cpu/final) e busca antecipada '
    '(tests/build/write-run-head-cpu/final). A busca antecipada não foi mantida '
    'por perder ganhos de 4096 em parte da medição.', '']
for schedule in ('serial', 'interleaved'):
    before = reference[f'{schedule}-original']['cpu']
    after = report['results'][f'{schedule}-after']['cpu']
    deltas = {key: statistics.median([(right / left - 1) * 100 for left, right in
        zip(before[key]['samples'], after[key]['samples'])]) for key in before}
    report['original_paired_delta_percent'][schedule] = deltas
    lines += [f'## {schedule}: versão anterior à ordenação', '',
        '| Caso | Original ciclos/B | Atual ciclos/B | Delta pareado |',
        '|---|---:|---:|---:|']
    for key, delta in deltas.items():
        lines.append(f"| {key} | {before[key]['median']:.3f} | {after[key]['median']:.3f} | {delta:+.2f}% |")
    lines.append('')
for name, deltas in report['paired_cpu_delta_percent'].items():
    schedule, _, profile = name.partition('_')
    suffix = '_' + profile if profile else ''
    before = report['results'][f'{schedule}-before{suffix}']['cpu']
    after = report['results'][f'{schedule}-after{suffix}']['cpu']
    lines += [f'## {name}: versão recebida', '',
        '| Caso | Recebida ciclos/B | Atual ciclos/B | Delta pareado |',
        '|---|---:|---:|---:|']
    for key, delta in deltas.items():
        lines.append(f"| {key} | {before[key]['median']:.3f} | {after[key]['median']:.3f} | {delta:+.2f}% |")
    lines.append('')
lines += ['## I/O, memória e persistência', '',
    '192 pares auditados preservam I/O, polls, FAT1/FAT2/diretório, sessões '
    'multibloco e tempo virtual. Conteúdo, espelhos e ordem de publicação '
    'aprovados nas duas latências.', '',
    f"PIC24: 48 configurações, RAM estática igual, máximo interno {report['peak_stack_bytes']} bytes "
    '(inclui PCs internos; exclui backend, aplicação e libc).', '',
    '28 testes aprovados: cortes de escrita/recuperação, falhas/retry, fsync imediato, '
    'quase cheio e buffers imutáveis em trânsito.', '']
for abi, record in report['resources'].items():
    lines.append(f'- {abi}: {json.dumps(record)}')
Path('tests/WRITE_WINDOW_CPU.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
Path('tests/WRITE_WINDOW_CPU.md').write_text('\n'.join(lines), encoding='utf-8')
print(json.dumps(report['original_paired_delta_percent'], indent=2))
