# Investigação adicional de CPU — 23/11/2026

Nenhum candidato foi incorporado: os ganhos isolados vieram acompanhados de regressões. Todos os arquivos de `lib` continuam idênticos à versão validada na seção 30 do CHECKPOINT. Cache de oito setores, duas FATs, reserva única e persistência não foram alterados.

Ensaios exploratórios MSVC x64 /O2, afinidade fixa, aquecimento e 11 repetições em ordem alternada, sem compilações durante a medição. Um/dois arquivos de 1 MiB, pedidos de 257/4096 bytes, ritmo intercalado. Valores são deltas pareados de ciclos por byte (negativo é melhor); incluem biblioteca, backend simulado e aplicação. Não são medidas de PIC24 ou cartão físico.

As primeiras duas rodadas medem CPU com backend imediato e clusters de 512/4096 bytes; a auditoria de I/O cobre duas latências. A terceira mede CPU e I/O nas duas latências com clusters de 512 bytes. Leituras usam respectivamente 16 e uma passagem. Cada candidato é comparado com o baseline da própria rodada; não comparar tempos absolutos entre rodadas.

## Escrita com backend imediato e clusters de 512 bytes

| Candidato rejeitado | 1/257 | 2/257 | 1/4096 | 2/4096 |
|---|---:|---:|---:|---:|
| Busca e seleção de vítima em uma passagem | +14.92% | +4.18% | +10.40% | +6.94% |
| Evitar busca separada em escrita sem READ/META | +6.22% | +1.05% | -0.97% | -1.67% |
| Aplicar também a leituras após falha do caminho rápido | +0.42% | +0.19% | -0.01% | -0.56% |
| Ordenação local dos setores para descobrir sequência de escrita | +0.34% | -0.55% | -0.91% | -2.32% |
| Eliminar armazenamento intermediário de timestamp | +0.76% | -1.03% | +0.05% | -0.14% |
| Ordenação e timestamp combinados | +1.69% | -1.19% | -0.14% | -2.04% |
| Retorno antecipado nas fases bloqueadas pelo backend | +2.73% | +2.14% | +0.46% | +1.34% |
| Expandir em linha a consulta de gravação em andamento | +1.89% | +1.10% | +0.73% | +0.66% |
| Espera e expansão em linha combinadas | +2.11% | +2.63% | +0.29% | +0.85% |

## Escrita com latência simulada e clusters de 512 bytes

| Candidato rejeitado | 1/257 | 2/257 | 1/4096 | 2/4096 |
|---|---:|---:|---:|---:|
| Retorno antecipado nas fases bloqueadas pelo backend | +6.35% | +3.67% | +2.71% | +3.25% |
| Expandir em linha a consulta de gravação em andamento | -2.12% | -4.40% | +6.02% | +1.57% |
| Espera e expansão em linha combinadas | +0.58% | -0.74% | +7.68% | +6.39% |

## Referência atual contra upstream/master

Mesma terceira rodada, medianas de ciclos por byte. Upstream local `60c5f3580152410cb08342942cbbe3a30a449c24`. O upstream não grava FAT2 neste workload; a comparação não implica garantias equivalentes de persistência.

| Latência | Escritores/pedido | Atual | Upstream | Diferença das medianas |
|---|---|---:|---:|---:|
| 0 | 1/257 | 4.159 | 4.211 | -1.23% |
| 0 | 2/257 | 4.116 | 4.140 | -0.59% |
| 0 | 1/4096 | 3.853 | 3.817 | +0.93% |
| 0 | 2/4096 | 3.862 | 4.697 | -17.78% |
| 1 | 1/257 | 29.518 | 29.194 | +1.11% |
| 1 | 2/257 | 43.776 | 27.803 | +57.45% |
| 1 | 1/4096 | 23.774 | 30.468 | -21.97% |
| 1 | 2/4096 | 36.899 | 26.609 | +38.67% |

## I/O, memória e decisão

Os 240 pares de fases auditadas preservaram todas as contagens: setores de dados/metadados, FAT1/FAT2/diretório, leituras, polls, tempo virtual e sessões/blocos multibloco. O throughput virtual permaneceu igual. A auditoria também verifica conteúdo, igualdade das FATs e ordem de publicação das alocações.

A ordenação local usa uma pequena lista automática, mas não foi adotada; não há afirmação de orçamento de pilha ou recuperação validado para os protótipos. Como a biblioteca de produção não mudou, continuam aplicáveis as medições da seção 30: RAM estática x64 4872 B, x86 4760 B, PIC24 4614/4586 B; pilha interna máxima 378 B na matriz de 48 configurações. Essa matriz não foi repetida nesta rodada.

A busca combinada aumenta o trabalho dos acertos comuns; encurtar o caminho de espera adiciona classificação antes das continuações já curtas; expandir a consulta favorece alguns pedidos pequenos e prejudica pedidos grandes. Esses são candidatos a custo de instruções/layout, não uma demonstração causal de microarquitetura. A ordenação de sequências reduziu 2/4096 em uma rodada, mas o efeito não foi confirmado e veio com regressões em outros caminhos. Nenhuma dessas alternativas justificou substituir a implementação atual.

Os resultados completos, inclusive leituras, quartis, throughput medido no host e amostras individuais, estão no JSON. Os scripts de preparação e execução ficam em `cache_miss_cpu_experiment.py`, `write_run_cpu_experiment.py`, `backend_wait_cpu_experiment.py` e seus respectivos runners PowerShell. As três rodadas são sequenciais: a segunda reaproveita o diretório de trabalho da primeira; seu resumo anterior fica em `allocation-experiment.json`.
