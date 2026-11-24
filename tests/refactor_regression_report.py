"""Require fresh regression, resource and paired benchmark evidence after refactoring."""
import hashlib
import json
from pathlib import Path
import statistics

from full_upstream_report import FIELDS, digest
from mirror_profile_fix_report import object_code
from small_write_cpu_results import collect
from small_write_cpu_validation import validate_final
from upstream_comparison_report import coff_sections

root = Path('tests/build/refactor-regression-20261123')
workspace = root / 'validation'
report = validate_final(root)


def read_json(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


initial = read_json(workspace / 'suites/report.json')
first_retry = read_json(workspace / 'suites/retry-first-report.json')
external_retry = read_json(workspace / 'suites/retry-report.json')
stack_retry = read_json(workspace / 'suites/stack_parser.retry.json')
suites = {**initial, **first_retry, **external_retry, 'stack_parser': stack_retry}
assert len(suites) == 13 and all(record['passed'] for record in suites.values()), suites
assert 'Assertion failed: !afatfs_deferBackgroundFlush()' in (
    workspace / 'suites/batching-baseline/results/cache-default/test.log').read_text()
assert len(list((workspace / 'suites/batching-baseline/results-fixed').glob('*/test.log'))) == 4
report['suites'] = suites
report['initial_attempts'] = initial
report['first_retries'] = first_retry
report['cache_batching_test_sha256'] = digest(Path('tests/cache_batching.c'))
assert digest(workspace / 'tests/cache_batching.c') == report['cache_batching_test_sha256']

native = {}
for path in (workspace / 'tests/build').glob('windows*/run-refactor*/report.json'):
    record = read_json(path)
    assert record['status'] == 'passed' and len(record['cases']) == 3
    assert not record['cleanupErrors']
    assert digest(path.parent / 'workload.exe').upper() == record['binarySha256'].upper()
    for filename, expected in record['sourceSha256'].items():
        assert digest(workspace / Path(filename.replace('\\', '/'))).upper() == expected.upper()
    native[path.parent.name] = record
assert len(native) == 3
report['native'] = native

layout = read_json(workspace / 'suites/layout/report.json')
assert layout['status'] == 'passed'
report['layout'] = layout
for directory in ('lib', 'before/lib'):
    source = 'normal' if directory == 'lib' else 'before'
    for filename, expected in report['manifest']['sources'][source].items():
        assert digest(workspace / directory / filename) == expected
assert '#define AFATFS_NUM_CACHE_SECTORS 8' in (workspace / 'tests/config_common.h').read_text()
for configuration in (workspace / 'tests/config').glob('*/afatfs_config.h'):
    assert '#define AFATFS_NUM_CACHE_SECTORS' not in configuration.read_text()

reference = collect(root, ('original',), 21)
report['original_results'] = reference
report['original_paired_delta_percent'] = {}
for schedule in ('serial', 'interleaved'):
    original = reference[f'{schedule}-original']
    current = report['results'][f'{schedule}-after']
    for key in original['io']:
        for field in (*FIELDS, 'fat1', 'fat2', 'directory', 'fat1_reads', 'fat2_reads',
                      'directory_reads', 'read_sessions', 'read_blocks', 'read_stops'):
            assert original['io'][key][field] == current['io'][key][field], (schedule, key, field)
    report['original_paired_delta_percent'][schedule] = {
        key: statistics.median([(right / left - 1) * 100 for left, right in
            zip(original['cpu'][key]['samples'], current['cpu'][key]['samples'])])
        for key in original['cpu']}


def data_sections(path):
    data, sections = coff_sections(path)
    return [(section['name'], section['size'], hashlib.sha256(
        data[section['offset']:section['offset'] + section['size']]
        if section['offset'] else bytes(section['size'])).hexdigest())
        for section in sections if section['flags'] & 0xC0 and not section['name'].startswith('.debug')]


for profile in ('', '_multi', '_query'):
    for filename in ('asyncfatfs', 'fat_standard'):
        before = root / f'cpu-serial-before{profile}/{filename}.obj'
        after = root / f'cpu-serial-after{profile}/{filename}.obj'
        assert object_code(before) == object_code(after), (profile, filename)
        assert data_sections(before) == data_sections(after), (profile, filename, 'data/unwind')
for filename in ('asyncfatfs', 'fat_standard'):
    before = root / f'resources-32-before/{filename}.obj'
    after = root / f'resources-32-normal/{filename}.obj'
    assert object_code(before) == object_code(after)
    assert data_sections(before) == data_sections(after)
report['production_code_and_data_identical_to_validated_baseline'] = True

fat_cuts = read_json(workspace / 'suites/fat-lfn-cuts/report.json')
assert fat_cuts['status'] == 'passed'
report['fat_lfn_cuts'] = dict(status='passed', cases=len(fat_cuts['cases']),
    cuts=len(fat_cuts['cuts']), report_sha256=digest(workspace / 'suites/fat-lfn-cuts/report.json'))
report['external_reports'] = {}
for folder in ('suites/exfat-cuts', 'suites/exfat-cuts/replay', 'suites/exfat-api-cuts',
               'tests/build/external-x64', 'tests/build/external-x64-gpt',
               'tests/build/external-x86', 'tests/build/external-x86-gpt'):
    path = workspace / folder / 'report.json'
    record = read_json(path)
    if folder == 'suites/exfat-cuts':
        assert len(record['cases']) == 14
        for key in ('unmarked_errors', 'dirty_mounts_wrote', 'keep_failures', 'close_failures',
                    'sync_failures', 'premature_flush', 'repair_failures', 'recovery_failures',
                    'recovery_fsck_errors', 'recovery_target_prefix_lost'):
            assert record['summary'][key] == 0, (folder, key)
    elif folder.endswith('/replay'):
        assert record['cuts'] and record['guards']
        assert all(item['passed'] for item in (*record['cuts'], *record['guards']))
    elif folder.startswith('tests/build/external'):
        assert len(record['cases']) == 7 and all(item['status'] == 'passed' for item in record['cases'])
        assert all(item['returncode'] == 0 for item in record['commands'])
    else:
        assert record.get('status') == 'passed', (path, record.get('status'))
    cut_count = record.get('cuts', record.get('summary', {}).get('cuts', []))
    cut_count = len(cut_count) if isinstance(cut_count, list) else cut_count
    report['external_reports'][folder] = dict(report_sha256=digest(path),
        status='passed', cases=len(record.get('cases', [])), cuts=cut_count,
        replay_cuts=record.get('replay_cuts', 0), guards=len(record.get('guards', [])),
        summary=record.get('summary', {}))

lines = ['# Regressão após centralização de constantes', '',
    'Fontes atuais congeladas e recompiladas; referência validada anterior às '
    'refatorações em write-window-cpu/final/normal/lib. A referência original '
    'anterior à ordenação é medida novamente para verificar os ganhos de 4096 bytes.', '',
    '## Resultado funcional e persistência', '',
    '- 7 suítes funcionais FAT/exFAT, 28 testes de alocação/cache e 22 suítes '
    'multibloco/consulta aprovados; os programas legados também foram compilados.',
    '- Layouts x64/x86/PIC24, agrupamento de I/O e analisador de pilha aprovados.',
    '- Cortes FAT32/LFN, exFAT com journal, interrupção da recuperação e API exFAT '
    'aprovados; verificações externas exigem saída limpa e código zero do fsck.',
    '- 9 casos nativos Windows: FAT32/LFN e exFAT MBR/GPT, três configurações por '
    'campanha, com remontagem, dados conferidos e limpeza dos VHDs concluída.',
    '- Interoperabilidade externa exFAT x64/x86 em MBR/GPT aprovada.', '',
    'O teste antigo de cache pressupunha quatro setores. A falha foi reproduzida '
    'na referência com oito; o teste agora cria explicitamente uma única página '
    'reutilizável e verifica também o caso com espaço. A referência e a versão '
    'atual passam com esse ajuste; nenhum código da biblioteca foi alterado nesta '
    'campanha. As falhas iniciais de acesso à pasta temporária e do verificador '
    'externo foram resolvidas repetindo os mesmos testes com acesso autorizado. '
    'Tentativas iniciais e repetições constam no JSON.', '',
    '## RAM, pilha e I/O', '',
    f"Cache oito em todas as 48 configurações PIC24. RAM estática igual em cada "
    f"par; pilha interna máxima **{report['peak_stack_bytes']} bytes**, incluindo "
    'PCs internos e excluindo backend, aplicação e libc.', '',
    'A matriz usa oito setores também nos perfis opcionais, cujo fixture comum '
    'original usava quatro. A referência foi recompilada com os mesmos oito '
    'setores; o máximo de 396 bytes é igual antes/depois. As datas FAT foram '
    'normalizadas somente nas cópias de benchmark/objetos, inclusive x86.', '',
    'Código, dados e informações de desenrolamento de pilha idênticos à referência '
    'validada: três perfis x64 e padrão x86. Portanto os algoritmos que produziram '
    'os ganhos anteriores permanecem iguais.', '',
    '192 pares de fases de I/O contra a referência validada e 64 contra a original '
    'mantêm exatamente leituras, escritas, metadados por FAT/diretório, polls, '
    'sessões/blocos multibloco e tempo virtual nas duas latências. Conteúdo, '
    'espelhos FAT e ordem de publicação auditados.', '']
for abi, values in report['resources'].items():
    lines.append(f'- {abi}: {json.dumps(values)}')
lines += ['', '## CPU: pedidos de 4096 bytes', '',
    '21 repetições alternadas, aquecimento e afinidade fixa, MSVC x64 /O2, '
    'sem compilações ou outras suítes concorrentes. 1 MiB por arquivo; CPU inclui '
    'aplicação, biblioteca e backend RAM. Não mede cartão SD físico ou PIC24. '
    'Delta negativo é redução de CPU; mediana das razões pareadas. As colunas '
    'Antes/Atual mostram medianas independentes: a razão delas pode divergir '
    'do delta pareado quando há dispersão.', '',
    '| Ritmo | Cluster | Escritores | Antes ciclos/B | Atual ciclos/B | Delta vs validada | Delta vs original |',
    '|---|---:|---:|---:|---:|---:|---:|']
for schedule in ('serial', 'interleaved'):
    for cluster in (1, 8):
        for writers in (1, 2):
            key = f'write/0/{cluster}/4096/{writers}'
            before = report['results'][f'{schedule}-before']['cpu'][key]['median']
            after = report['results'][f'{schedule}-after']['cpu'][key]['median']
            delta = report['paired_cpu_delta_percent'][schedule][key]
            original = report['original_paired_delta_percent'][schedule][key]
            lines.append(f'| {schedule} | {cluster * 512} | {writers} | {before:.3f} | {after:.3f} | {delta:+.2f}% | {original:+.2f}% |')
lines += ['', 'Todos os perfis, leituras, blocos de 257 bytes, amostras e quartis '
    'estão no JSON. Variações de CPU entre executáveis com código idêntico são '
    'variação de medição; não significam uma otimização adicional.', '',
    'Evidências: tests/build/refactor-regression-20261123. Fontes e executáveis '
    'conferidos por hash. VHDs são imagens novas de teste; não foram usados '
    'volumes pessoais ou dispositivos físicos.', '']
Path('tests/REFACTOR_REGRESSION.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
Path('tests/REFACTOR_REGRESSION.md').write_text('\n'.join(lines), encoding='utf-8')
print(f"Validated: {len(suites)} suite groups, nine native cases, peak stack {report['peak_stack_bytes']} bytes.")
