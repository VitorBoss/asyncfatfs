# Ordenação local da sequência de escrita

Aplicada por solicitação do usuário. `afatfs_cachedWriteRunLength()` ordena de forma estável os índices elegíveis do cache de até oito setores e percorre a sequência uma vez, preservando a prioridade por timestamp e por posição em caso de empate. Timestamps iguais aos já selecionados são ignorados como antes; descontinuidade física encerra a sequência. A dica de pré-apagamento e o limite de LBA permanecem iguais. Caches maiores mantêm a busca anterior. Nenhuma fase de persistência ou regra de seleção do primeiro setor foi alterada.

## CPU

21 repetições alternadas, aquecimento, afinidade fixa, MSVC x64 /O2; nenhuma compilação concorrente. Um/dois arquivos de 1 MiB, cache oito, FAT32 8.3, clusters 512/4096, pedidos 257/4096, ritmos serial/intercalado e três perfis de leitura. CPU usa backend imediato e 16 passagens de leitura. I/O é auditado com backend imediato e com latência simulada. Ciclos incluem biblioteca, backend e aplicação; não representam PIC24 ou cartão físico. Negativo no delta pareado é melhor. O delta pareado usa a mediana das razões por rodada; a razão das medianas é outra métrica e pode divergir até no sinal quando há dispersão. Todas as leituras e escritas, inclusive regressões, constam nas tabelas abaixo.

A confirmação não reproduziu melhora em todos os outros cenários da rodada exploratória. Padrão intercalado/cluster512: 1/257 −0,85%, 2/257 +1,10%, 1/4096 −1,41% e 2/4096 −1,14% pareados. Padrão serial/cluster512: +0,89%, +1,09%, +0,30% e +0,98%, respectivamente. Com clusters4096 e pedidos4096, o padrão melhorou 5,33–8,19% no ritmo serial e 5,83–7,17% no intercalado. As leituras também têm resultados mistos. A alteração foi mantida conforme solicitado, sem alegar ganho universal.

### serial

| Operação/latência/cluster em setores/pedido/arquivos | Antes ciclos/B | Atual ciclos/B | Delta pareado | Upstream ciclos/B | Atual/upstream |
|---|---:|---:|---:|---:|---:|
| write/0/1/257/1 | 4.302 | 4.264 | +0.89% | 4.102 | +3.94% |
| read/0/1/257/1 | 4.711 | 4.696 | -0.53% | 3.747 | +25.32% |
| write/0/1/257/2 | 4.429 | 4.505 | +1.09% | 3.925 | +14.78% |
| read/0/1/257/2 | 4.851 | 4.910 | +1.16% | 3.835 | +28.03% |
| write/0/1/4096/1 | 3.841 | 3.838 | +0.30% | 3.608 | +6.38% |
| read/0/1/4096/1 | 4.057 | 3.995 | -1.34% | 3.038 | +31.50% |
| write/0/1/4096/2 | 3.841 | 3.852 | +0.98% | 3.545 | +8.67% |
| read/0/1/4096/2 | 4.283 | 4.199 | -1.26% | 3.028 | +38.67% |
| write/0/8/257/1 | 3.856 | 3.815 | +0.43% | 3.174 | +20.19% |
| read/0/8/257/1 | 4.820 | 4.810 | +0.01% | 3.649 | +31.83% |
| write/0/8/257/2 | 4.404 | 4.434 | +0.77% | 3.444 | +28.75% |
| read/0/8/257/2 | 4.843 | 4.874 | +0.26% | 3.774 | +29.15% |
| write/0/8/4096/1 | 4.179 | 3.945 | -5.33% | 2.965 | +33.07% |
| read/0/8/4096/1 | 4.081 | 4.036 | -1.04% | 2.929 | +37.80% |
| write/0/8/4096/2 | 5.378 | 4.915 | -8.19% | 3.099 | +58.62% |
| read/0/8/4096/2 | 4.093 | 4.039 | -1.22% | 2.921 | +38.30% |

### serial_multi

| Operação/latência/cluster em setores/pedido/arquivos | Antes ciclos/B | Atual ciclos/B | Delta pareado | Upstream ciclos/B | Atual/upstream |
|---|---:|---:|---:|---:|---:|
| write/0/1/257/1 | 4.269 | 4.268 | -0.64% | 4.102 | +4.04% |
| read/0/1/257/1 | 5.169 | 5.145 | -0.16% | 3.747 | +37.31% |
| write/0/1/257/2 | 4.406 | 4.396 | +0.40% | 3.925 | +12.00% |
| read/0/1/257/2 | 4.783 | 4.828 | +0.21% | 3.835 | +25.90% |
| write/0/1/4096/1 | 3.812 | 3.834 | +0.74% | 3.608 | +6.27% |
| read/0/1/4096/1 | 4.521 | 4.495 | -0.69% | 3.038 | +47.95% |
| write/0/1/4096/2 | 3.817 | 3.801 | +0.07% | 3.545 | +7.23% |
| read/0/1/4096/2 | 4.192 | 4.143 | -0.84% | 3.028 | +36.84% |
| write/0/8/257/1 | 3.786 | 3.824 | +1.18% | 3.174 | +20.47% |
| read/0/8/257/1 | 4.740 | 4.744 | -0.16% | 3.649 | +30.03% |
| write/0/8/257/2 | 4.400 | 4.463 | +2.01% | 3.444 | +29.60% |
| read/0/8/257/2 | 4.793 | 4.791 | +0.28% | 3.774 | +26.95% |
| write/0/8/4096/1 | 4.101 | 3.912 | -4.76% | 2.965 | +31.95% |
| read/0/8/4096/1 | 4.065 | 4.069 | +0.05% | 2.929 | +38.94% |
| write/0/8/4096/2 | 5.419 | 4.926 | -9.47% | 3.099 | +58.96% |
| read/0/8/4096/2 | 4.074 | 4.081 | +0.10% | 2.921 | +39.73% |

### serial_query

| Operação/latência/cluster em setores/pedido/arquivos | Antes ciclos/B | Atual ciclos/B | Delta pareado | Upstream ciclos/B | Atual/upstream |
|---|---:|---:|---:|---:|---:|
| write/0/1/257/1 | 4.263 | 4.208 | -0.42% | 4.102 | +2.60% |
| read/0/1/257/1 | 4.749 | 4.693 | -1.65% | 3.747 | +25.25% |
| write/0/1/257/2 | 4.401 | 4.360 | -0.64% | 3.925 | +11.08% |
| read/0/1/257/2 | 4.868 | 4.826 | -1.02% | 3.835 | +25.83% |
| write/0/1/4096/1 | 3.853 | 3.797 | -0.71% | 3.608 | +5.26% |
| read/0/1/4096/1 | 4.096 | 4.081 | -0.59% | 3.038 | +34.33% |
| write/0/1/4096/2 | 3.808 | 3.806 | +0.37% | 3.545 | +7.36% |
| read/0/1/4096/2 | 4.228 | 4.194 | +0.14% | 3.028 | +38.52% |
| write/0/8/257/1 | 3.771 | 3.823 | +1.27% | 3.174 | +20.44% |
| read/0/8/257/1 | 4.746 | 4.734 | -0.49% | 3.649 | +29.75% |
| write/0/8/257/2 | 4.372 | 4.415 | +1.07% | 3.444 | +28.19% |
| read/0/8/257/2 | 4.825 | 4.751 | -1.09% | 3.774 | +25.88% |
| write/0/8/4096/1 | 4.130 | 3.928 | -4.06% | 2.965 | +32.50% |
| read/0/8/4096/1 | 4.095 | 4.093 | -0.25% | 2.929 | +39.74% |
| write/0/8/4096/2 | 5.361 | 4.930 | -8.02% | 3.099 | +59.09% |
| read/0/8/4096/2 | 4.068 | 4.089 | +0.39% | 2.921 | +40.01% |

### interleaved

| Operação/latência/cluster em setores/pedido/arquivos | Antes ciclos/B | Atual ciclos/B | Delta pareado | Upstream ciclos/B | Atual/upstream |
|---|---:|---:|---:|---:|---:|
| write/0/1/257/1 | 4.268 | 4.283 | -0.85% | 4.808 | -10.92% |
| read/0/1/257/1 | 3.731 | 3.791 | +1.83% | 4.031 | -5.95% |
| write/0/1/257/2 | 4.178 | 4.187 | +1.10% | 4.680 | -10.53% |
| read/0/1/257/2 | 3.905 | 3.948 | +2.57% | 4.044 | -2.37% |
| write/0/1/4096/1 | 3.909 | 3.851 | -1.41% | 4.070 | -5.39% |
| read/0/1/4096/1 | 3.034 | 2.998 | -1.15% | 3.153 | -4.91% |
| write/0/1/4096/2 | 3.918 | 3.864 | -1.14% | 4.960 | -22.10% |
| read/0/1/4096/2 | 3.142 | 3.163 | -2.13% | 3.165 | -0.07% |
| write/0/8/257/1 | 3.896 | 3.871 | -0.92% | 3.566 | +8.55% |
| read/0/8/257/1 | 3.793 | 3.875 | +2.12% | 3.936 | -1.54% |
| write/0/8/257/2 | 4.563 | 4.584 | +0.59% | 3.363 | +36.33% |
| read/0/8/257/2 | 3.855 | 3.910 | +1.22% | 3.958 | -1.20% |
| write/0/8/4096/1 | 4.182 | 3.928 | -7.17% | 3.086 | +27.32% |
| read/0/8/4096/1 | 3.081 | 3.026 | -1.87% | 2.969 | +1.95% |
| write/0/8/4096/2 | 4.974 | 4.716 | -5.83% | 3.348 | +40.84% |
| read/0/8/4096/2 | 3.071 | 3.041 | -1.07% | 2.975 | +2.20% |

### interleaved_multi

| Operação/latência/cluster em setores/pedido/arquivos | Antes ciclos/B | Atual ciclos/B | Delta pareado | Upstream ciclos/B | Atual/upstream |
|---|---:|---:|---:|---:|---:|
| write/0/1/257/1 | 4.232 | 4.409 | +2.73% | 4.808 | -8.29% |
| read/0/1/257/1 | 4.161 | 4.147 | -0.08% | 4.031 | +2.89% |
| write/0/1/257/2 | 4.130 | 4.320 | +2.61% | 4.680 | -7.69% |
| read/0/1/257/2 | 3.806 | 3.832 | +0.98% | 4.044 | -5.23% |
| write/0/1/4096/1 | 3.829 | 4.004 | +4.97% | 4.070 | -1.61% |
| read/0/1/4096/1 | 3.500 | 3.537 | +1.32% | 3.153 | +12.17% |
| write/0/1/4096/2 | 3.810 | 3.985 | +4.30% | 4.960 | -19.66% |
| read/0/1/4096/2 | 3.108 | 3.182 | +2.02% | 3.165 | +0.53% |
| write/0/8/257/1 | 3.841 | 3.941 | +2.48% | 3.566 | +10.53% |
| read/0/8/257/1 | 3.726 | 3.755 | +0.96% | 3.936 | -4.59% |
| write/0/8/257/2 | 4.492 | 4.634 | +3.00% | 3.363 | +37.80% |
| read/0/8/257/2 | 3.776 | 3.815 | +0.49% | 3.958 | -3.62% |
| write/0/8/4096/1 | 4.158 | 3.962 | -3.94% | 3.086 | +28.39% |
| read/0/8/4096/1 | 3.061 | 3.097 | +1.24% | 2.969 | +4.32% |
| write/0/8/4096/2 | 4.974 | 4.793 | -2.58% | 3.348 | +43.15% |
| read/0/8/4096/2 | 3.057 | 3.100 | +1.54% | 2.975 | +4.19% |

### interleaved_query

| Operação/latência/cluster em setores/pedido/arquivos | Antes ciclos/B | Atual ciclos/B | Delta pareado | Upstream ciclos/B | Atual/upstream |
|---|---:|---:|---:|---:|---:|
| write/0/1/257/1 | 4.372 | 4.459 | +0.29% | 4.808 | -7.27% |
| read/0/1/257/1 | 3.860 | 3.779 | -2.13% | 4.031 | -6.25% |
| write/0/1/257/2 | 4.196 | 4.278 | +1.54% | 4.680 | -8.57% |
| read/0/1/257/2 | 3.990 | 3.887 | -2.48% | 4.044 | -3.89% |
| write/0/1/4096/1 | 3.919 | 3.941 | +0.31% | 4.070 | -3.16% |
| read/0/1/4096/1 | 3.128 | 3.084 | -1.79% | 3.153 | -2.19% |
| write/0/1/4096/2 | 3.923 | 3.950 | -0.01% | 4.960 | -20.37% |
| read/0/1/4096/2 | 3.225 | 3.282 | +1.25% | 3.165 | +3.69% |
| write/0/8/257/1 | 3.930 | 3.962 | +0.55% | 3.566 | +11.11% |
| read/0/8/257/1 | 3.855 | 3.767 | -2.16% | 3.936 | -4.30% |
| write/0/8/257/2 | 4.582 | 4.632 | +0.54% | 3.363 | +37.74% |
| read/0/8/257/2 | 3.911 | 3.821 | -1.93% | 3.958 | -3.46% |
| write/0/8/4096/1 | 4.278 | 4.019 | -6.02% | 3.086 | +30.26% |
| read/0/8/4096/1 | 3.124 | 3.084 | -1.17% | 2.969 | +3.90% |
| write/0/8/4096/2 | 5.047 | 4.807 | -4.74% | 3.348 | +43.55% |
| read/0/8/4096/2 | 3.117 | 3.071 | -1.76% | 2.975 | +3.22% |

## I/O, memória e persistência

Os 192 pares de fases auditadas preservaram exatamente leituras, escritas, metadados FAT1/FAT2/diretório, polls, tempo virtual e sessões/blocos multibloco. Throughput virtual inalterado. Conteúdo, igualdade das FATs e ordem de publicação também foram auditados. Upstream local `60c5f3580152410cb08342942cbbe3a30a449c24` não escreve FAT2 neste workload; as garantias não são equivalentes.

- x64: {"before": {"static_ram_bytes": 4872, "code_bytes": 45923}, "after": {"static_ram_bytes": 4872, "code_bytes": 46240}}
- x86: {"before": {"static_ram_bytes": 4760, "code_bytes": 34800}, "after": {"static_ram_bytes": 4760, "code_bytes": 34862}}

Matriz PIC24: 48 configurações aprovadas, RAM estática igual em cada par, máximo interno em cascata **396 bytes** (inclui PCs internos; exclui backend, aplicação e libc). A lista de índices é automática, sem novas variáveis estáticas. Os detalhes por configuração estão no JSON.

Passaram os 28 testes de alocação/cache, incluindo campanhas de cortes e recuperação nos três perfis, falhas/retry, reserva única, quase cheio, fsync imediato e imutabilidade dos buffers em andamento. O teste de cache compara a nova seleção com o algoritmo anterior em 4096 configurações determinísticas e todos os oito índices: sequências crescentes/decrescentes, empates, lacunas, bloqueios, estados não sujos, dica de pré-apagamento e limites de timestamp/LBA. Também verifica ausência de mutação e I/O.

Evidências congeladas em `tests/build/ordered-write-cpu/final`. Fontes de produção, fontes do benchmark, harness e upstream conferidos por hash; objetos de biblioteca idênticos entre auditoria e CPU para cada perfil. A data FAT é normalizada apenas no benchmark. Scripts: `ordered_write_cpu_confirm.py`, `run_ordered_write_cpu_confirmation.ps1` e `ordered_write_cpu_report.py`. Resultados completos, quartis, amostras e throughput do host estão em `ORDERED_WRITE_CPU.json`.
