"""Publish validated local write-run ordering, including regressions."""
import json
from pathlib import Path

from small_write_cpu_validation import validate_final

root = Path('tests/build/ordered-write-cpu/final')
report = validate_final(root)
results = report['results']
lines = [
    '# Ordenação local da sequência de escrita', '',
    'Aplicada por solicitação do usuário. `afatfs_cachedWriteRunLength()` ordena de forma '
    'estável os índices elegíveis do cache de até oito setores e percorre a sequência uma '
    'vez, preservando a prioridade por timestamp e por posição em caso de empate. '
    'Timestamps iguais aos já selecionados são ignorados como antes; descontinuidade '
    'física encerra a sequência. A dica de pré-apagamento e o limite de LBA permanecem '
    'iguais. Caches maiores mantêm a busca anterior. Nenhuma fase de persistência ou '
    'regra de seleção do primeiro setor foi alterada.', '',
    '## CPU', '',
    '21 repetições alternadas, aquecimento, afinidade fixa, MSVC x64 /O2; nenhuma '
    'compilação concorrente. Um/dois arquivos de 1 MiB, cache oito, FAT32 8.3, clusters '
    '512/4096, pedidos 257/4096, ritmos serial/intercalado e três perfis de leitura. '
    'CPU usa backend imediato e 16 passagens de leitura. I/O é auditado com backend '
    'imediato e com latência simulada. Ciclos incluem biblioteca, backend e aplicação; '
    'não representam PIC24 ou cartão físico. Negativo no delta pareado é melhor. '
    'O delta pareado usa a mediana das razões por rodada; a razão das medianas é outra '
    'métrica e pode divergir até no sinal quando há dispersão. '
    'Todas as leituras e escritas, inclusive regressões, constam nas tabelas abaixo.', '',
    'A confirmação não reproduziu melhora em todos os outros cenários da rodada '
    'exploratória. Padrão intercalado/cluster512: 1/257 −0,85%, 2/257 +1,10%, '
    '1/4096 −1,41% e 2/4096 −1,14% pareados. Padrão serial/cluster512: '
    '+0,89%, +1,09%, +0,30% e +0,98%, respectivamente. Com clusters4096 e '
    'pedidos4096, o padrão melhorou 5,33–8,19% no ritmo serial e 5,83–7,17% '
    'no intercalado. As leituras também têm resultados mistos. A alteração '
    'foi mantida conforme solicitado, sem alegar ganho universal.', '',
]
for schedule in ('serial', 'interleaved'):
    for profile in ('', '_multi', '_query'):
        name = f'{schedule}{profile}'
        before = results[f'{schedule}-before{profile}']['cpu']
        after = results[f'{schedule}-after{profile}']['cpu']
        upstream = results[f'{schedule}-upstream']['cpu']
        lines += [f'### {name}', '',
                  '| Operação/latência/cluster em setores/pedido/arquivos | Antes ciclos/B | Atual ciclos/B | Delta pareado | Upstream ciclos/B | Atual/upstream |',
                  '|---|---:|---:|---:|---:|---:|']
        for key in before:
            delta = report['paired_cpu_delta_percent'][name][key]
            current = after[key]['median']
            reference = upstream[key]['median']
            lines.append(f"| {key} | {before[key]['median']:.3f} | {current:.3f} | {delta:+.2f}% | {reference:.3f} | {(current/reference-1)*100:+.2f}% |")
        lines.append('')
lines += [
    '## I/O, memória e persistência', '',
    'Os 192 pares de fases auditadas preservaram exatamente leituras, escritas, '
    'metadados FAT1/FAT2/diretório, polls, tempo virtual e sessões/blocos multibloco. '
    'Throughput virtual inalterado. Conteúdo, igualdade das FATs e ordem de publicação '
    'também foram auditados. Upstream local '
    f"`{report['manifest']['upstream']}` não escreve FAT2 neste workload; as garantias "
    'não são equivalentes.', '',
]
for abi, record in report['resources'].items():
    lines.append(f"- {abi}: {json.dumps(record, ensure_ascii=False)}")
lines += ['', f"Matriz PIC24: 48 configurações aprovadas, RAM estática igual em cada par, "
          f"máximo interno em cascata **{report['peak_stack_bytes']} bytes** (inclui PCs "
          'internos; exclui backend, aplicação e libc). A lista de índices é automática, '
          'sem novas variáveis estáticas. Os detalhes por configuração estão no JSON.', '',
          'Passaram os 28 testes de alocação/cache, incluindo campanhas de cortes e '
          'recuperação nos três perfis, falhas/retry, reserva única, quase cheio, '
          'fsync imediato e imutabilidade dos buffers em andamento. O teste de cache '
          'compara a nova seleção com o algoritmo anterior em 4096 configurações '
          'determinísticas e todos os oito índices: sequências crescentes/decrescentes, '
          'empates, lacunas, bloqueios, estados não sujos, dica de pré-apagamento e '
          'limites de timestamp/LBA. Também verifica ausência de mutação e I/O.', '',
          'Evidências congeladas em `tests/build/ordered-write-cpu/final`. Fontes de '
          'produção, fontes do benchmark, harness e upstream conferidos por hash; '
          'objetos de biblioteca idênticos entre auditoria e CPU para cada perfil. '
          'A data FAT é normalizada apenas no benchmark. Scripts: '
          '`ordered_write_cpu_confirm.py`, `run_ordered_write_cpu_confirmation.ps1` '
          'e `ordered_write_cpu_report.py`. Resultados completos, quartis, amostras e '
          'throughput do host estão em `ORDERED_WRITE_CPU.json`.', '']
Path('tests/ORDERED_WRITE_CPU.md').write_text('\n'.join(lines), encoding='utf-8')
Path('tests/ORDERED_WRITE_CPU.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
print(f"Validated; peak stack {report['peak_stack_bytes']} bytes.")
