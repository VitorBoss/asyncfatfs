"""Report rejected CPU candidates without changing the production baseline."""
import hashlib
import json
from pathlib import Path
import statistics


def paired(baseline, candidate, key):
    return statistics.median([
        (right / left - 1) * 100
        for left, right in zip(baseline['cpu'][key]['samples'], candidate['cpu'][key]['samples'])
    ])


root = Path('tests/build/cache-miss-cpu-20261123')
groups = [
    (root / 'allocation-experiment.json', {
        'fused': 'Busca e seleção de vítima em uma passagem',
        'write': 'Evitar busca separada em escrita sem READ/META',
        'mixed': 'Aplicar também a leituras após falha do caminho rápido',
    }),
    (root / 'experiment.json', {
        'ordered': 'Ordenação local dos setores para descobrir sequência de escrita',
        'ticks': 'Eliminar armazenamento intermediário de timestamp',
        'combined': 'Ordenação e timestamp combinados',
    }),
    (Path('tests/build/backend-wait-cpu-20261123/experiment.json'), {
        'wait': 'Retorno antecipado nas fases bloqueadas pelo backend',
        'inline': 'Expandir em linha a consulta de gravação em andamento',
        'both': 'Espera e expansão em linha combinadas',
    }),
]
production = Path('lib/asyncfatfs.c').read_bytes()
baseline_library = Path('tests/build/small-write-poll-cpu/final-dispatch/normal/lib')
for source in Path('lib').iterdir():
    if source.is_file():
        assert source.read_bytes() == (baseline_library / source.name).read_bytes(), source
assert hashlib.sha256(production).hexdigest() == '9c321484f79c190b372135916133b68d2fade647dc9ef8c6621ed4d910baf9a7'

lines = [
    '# Investigação adicional de CPU — 23/11/2026', '',
    'Nenhum candidato foi incorporado: os ganhos isolados vieram acompanhados de regressões. '
    'Todos os arquivos de `lib` continuam idênticos à versão validada na seção 30 do CHECKPOINT. '
    'Cache de oito setores, duas FATs, reserva única e persistência não foram alterados.', '',
    'Ensaios exploratórios MSVC x64 /O2, afinidade fixa, aquecimento e 11 repetições em ordem '
    'alternada, sem compilações durante a medição. Um/dois arquivos de 1 MiB, pedidos de '
    '257/4096 bytes, ritmo intercalado. Valores são deltas pareados de ciclos por byte '
    '(negativo é melhor); incluem biblioteca, backend simulado e aplicação. '
    'Não são medidas de PIC24 ou cartão físico.', '',
    'As primeiras duas rodadas medem CPU com backend imediato e clusters de 512/4096 bytes; '
    'a auditoria de I/O cobre duas latências. A terceira mede CPU e I/O nas duas latências '
    'com clusters de 512 bytes. Leituras usam respectivamente 16 e uma passagem. '
    'Cada candidato é comparado com o baseline da própria rodada; não comparar tempos absolutos entre rodadas.', '',
    '## Escrita com backend imediato e clusters de 512 bytes', '',
    '| Candidato rejeitado | 1/257 | 2/257 | 1/4096 | 2/4096 |',
    '|---|---:|---:|---:|---:|',
]
evidence = []
audited = 0
for path, candidates in groups:
    results = json.loads(path.read_text())
    before = results['interleaved-before']
    for variant, description in candidates.items():
        candidate = results[f'interleaved-{variant}']
        assert before['io'].keys() == candidate['io'].keys()
        for key, record in before['io'].items():
            fields = set(record) - {'host_seconds'}
            assert fields == set(candidate['io'][key]) - {'host_seconds'}
            assert all(record[field] == candidate['io'][key][field] for field in fields), (variant, key)
            audited += 1
        deltas = [paired(before, candidate, f'write/0/1/{chunk}/{writers}')
                  for chunk in (257, 4096) for writers in (1, 2)]
        lines.append('| ' + description + ' | ' + ' | '.join(f'{delta:+.2f}%' for delta in deltas) + ' |')
    evidence.append(dict(source=str(path), candidates=candidates, results=results))

delayed = evidence[-1]['results']
before = delayed['interleaved-before']
lines += ['', '## Escrita com latência simulada e clusters de 512 bytes', '',
          '| Candidato rejeitado | 1/257 | 2/257 | 1/4096 | 2/4096 |',
          '|---|---:|---:|---:|---:|']
for variant, description in groups[-1][1].items():
    candidate = delayed[f'interleaved-{variant}']
    deltas = [paired(before, candidate, f'write/1/1/{chunk}/{writers}')
              for chunk in (257, 4096) for writers in (1, 2)]
    lines.append('| ' + description + ' | ' + ' | '.join(f'{delta:+.2f}%' for delta in deltas) + ' |')
lines += ['', '## Referência atual contra upstream/master', '',
          'Mesma terceira rodada, medianas de ciclos por byte. Upstream local '
          '`60c5f3580152410cb08342942cbbe3a30a449c24`. O upstream não grava FAT2 neste '
          'workload; a comparação não implica garantias equivalentes de persistência.', '',
          '| Latência | Escritores/pedido | Atual | Upstream | Diferença das medianas |',
          '|---|---|---:|---:|---:|']
for latency in (0, 1):
    for chunk in (257, 4096):
        for writers in (1, 2):
            key = f'write/{latency}/1/{chunk}/{writers}'
            current = before['cpu'][key]['median']
            upstream = delayed['interleaved-upstream']['cpu'][key]['median']
            lines.append(f'| {latency} | {writers}/{chunk} | {current:.3f} | {upstream:.3f} | {(current/upstream-1)*100:+.2f}% |')
lines += ['', '## I/O, memória e decisão', '',
          f'Os {audited} pares de fases auditadas preservaram todas as contagens: setores de '
          'dados/metadados, FAT1/FAT2/diretório, leituras, polls, tempo virtual e sessões/blocos '
          'multibloco. O throughput virtual permaneceu igual. A auditoria também verifica '
          'conteúdo, igualdade das FATs e ordem de publicação das alocações.', '',
          'A ordenação local usa uma pequena lista automática, mas não foi adotada; não há '
          'afirmação de orçamento de pilha ou recuperação validado para os protótipos. '
          'Como a biblioteca de produção não mudou, continuam aplicáveis as medições da '
          'seção 30: RAM estática x64 4872 B, x86 4760 B, PIC24 4614/4586 B; pilha interna '
          'máxima 378 B na matriz de 48 configurações. Essa matriz não foi repetida nesta rodada.', '',
          'A busca combinada aumenta o trabalho dos acertos comuns; encurtar o caminho de '
          'espera adiciona classificação antes das continuações já curtas; expandir a consulta '
          'favorece alguns pedidos pequenos e prejudica pedidos grandes. Esses são candidatos '
          'a custo de instruções/layout, não uma demonstração causal de microarquitetura. '
          'A ordenação de sequências reduziu 2/4096 em uma rodada, mas o efeito não foi '
          'confirmado e veio com regressões em outros caminhos. Nenhuma dessas alternativas '
          'justificou substituir a implementação atual.', '',
          'Os resultados completos, inclusive leituras, quartis, throughput medido no host e '
          'amostras individuais, estão no JSON. Os scripts de preparação e execução ficam '
          'em `cache_miss_cpu_experiment.py`, `write_run_cpu_experiment.py`, '
          '`backend_wait_cpu_experiment.py` e seus respectivos runners PowerShell. '
          'As três rodadas são sequenciais: a segunda reaproveita o diretório de trabalho '
          'da primeira; seu resumo anterior fica em `allocation-experiment.json`.', '']
Path('tests/CPU_FOLLOWUP.md').write_text('\n'.join(lines), encoding='utf-8')
Path('tests/CPU_FOLLOWUP.json').write_text(json.dumps(dict(
    adopted=False, production_sha256=hashlib.sha256(production).hexdigest(),
    audited_phase_pairs=audited, evidence=evidence), indent=2), encoding='utf-8')
print(f'CPU_FOLLOWUP: {audited} unchanged I/O phase pairs; production unchanged.')
