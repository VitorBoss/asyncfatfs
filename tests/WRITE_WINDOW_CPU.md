# CPU de escrita: limite da janela sem divisão

A coleção compara a distância ao limite da janela sem divisão inteira. A janela é limitada a 128 e o passo codificado a 16; o produto cabe em 32 bits. Janelas zero/um encerram imediatamente. A mesma página FAT limita a distância válida a 127. A equivalência foi conferida em todas as 264.192 combinações desses limites.

A coleção preserva os dois incrementos lógicos da idade da primária e grava somente a idade final no caminho livre. Entrada ocupada/reservada mantém a visita única. As consultas intermediárias não observam timestamps nem fazem I/O. Ordenação, cache oito, reservas e barreiras permanecem iguais.

21 pares alternados, MSVC x64 /O2, afinidade fixa, aquecimento e sem compilações concorrentes. 1 MiB por arquivo, FAT32 8.3, backend RAM. Ciclos incluem biblioteca/aplicação/backend; não são medidas de SD ou PIC24. Delta negativo é melhor e usa mediana das razões pareadas.

## Confirmação independente

A rodada ampla ficou em +0,14% contra a versão anterior à ordenação para dois escritores/257 bytes/cluster512/intercalado. A confirmação independente usa os mesmos executáveis, três aquecimentos e 31 pares alternados, sem compilações concorrentes. Não substitui nem oculta a primeira rodada.

| Caso intercalado | Delta contra original | Delta contra recebida |
|---|---:|---:|
| write/0/1/257/1 | -0.81% | +0.46% |
| read/0/1/257/1 | +2.12% | +0.76% |
| write/0/1/257/2 | -1.53% | -0.81% |
| read/0/1/257/2 | +1.14% | -0.17% |
| write/0/1/4096/1 | -4.14% | -0.33% |
| read/0/1/4096/1 | +1.05% | +1.69% |
| write/0/1/4096/2 | -2.88% | +0.18% |
| read/0/1/4096/2 | +1.38% | +0.77% |
| write/0/8/257/1 | -2.79% | -1.44% |
| read/0/8/257/1 | +1.84% | -0.36% |
| write/0/8/257/2 | -3.12% | -2.46% |
| read/0/8/257/2 | +2.07% | +0.44% |
| write/0/8/4096/1 | -8.31% | -0.08% |
| read/0/8/4096/1 | -0.05% | +1.31% |
| write/0/8/4096/2 | -8.83% | -1.71% |
| read/0/8/4096/2 | +1.17% | +0.94% |

Dois escritores/257/cluster512: -1,53% contra original e -0,81% contra recebida na confirmação; a regressão histórica de +1,10% não se sustenta nessas rodadas. O resultado amplo próximo de zero impede alegar ganho estável de 1,53%. Pedidos4096 mantêm ganhos frente ao original em ambas as rodadas. Leituras têm resultados mistos, registrados integralmente.

Tentativas não promovidas: somente idade de acesso (tests/build/write-age-cpu/final) e busca antecipada (tests/build/write-run-head-cpu/final). A busca antecipada não foi mantida por perder ganhos de 4096 em parte da medição.

## serial: versão anterior à ordenação

| Caso | Original ciclos/B | Atual ciclos/B | Delta pareado |
|---|---:|---:|---:|
| write/0/1/257/1 | 4.212 | 4.237 | -0.90% |
| read/0/1/257/1 | 4.709 | 4.702 | -0.28% |
| write/0/1/257/2 | 4.384 | 4.357 | -1.55% |
| read/0/1/257/2 | 4.857 | 4.859 | +0.34% |
| write/0/1/4096/1 | 3.859 | 3.783 | -2.03% |
| read/0/1/4096/1 | 4.058 | 3.983 | -1.95% |
| write/0/1/4096/2 | 3.840 | 3.805 | -0.75% |
| read/0/1/4096/2 | 4.191 | 4.147 | -1.26% |
| write/0/8/257/1 | 3.821 | 3.747 | -2.03% |
| read/0/8/257/1 | 4.804 | 4.816 | -0.06% |
| write/0/8/257/2 | 4.424 | 4.411 | -0.37% |
| read/0/8/257/2 | 4.828 | 4.838 | +0.43% |
| write/0/8/4096/1 | 4.164 | 3.928 | -6.05% |
| read/0/8/4096/1 | 4.079 | 4.059 | -0.67% |
| write/0/8/4096/2 | 5.397 | 4.907 | -9.08% |
| read/0/8/4096/2 | 4.075 | 4.048 | -0.65% |

## interleaved: versão anterior à ordenação

| Caso | Original ciclos/B | Atual ciclos/B | Delta pareado |
|---|---:|---:|---:|
| write/0/1/257/1 | 4.414 | 4.268 | -3.55% |
| read/0/1/257/1 | 3.715 | 3.817 | +2.60% |
| write/0/1/257/2 | 4.182 | 4.185 | +0.14% |
| read/0/1/257/2 | 3.869 | 3.974 | +2.53% |
| write/0/1/4096/1 | 3.886 | 3.877 | -1.05% |
| read/0/1/4096/1 | 3.041 | 3.055 | +0.76% |
| write/0/1/4096/2 | 3.904 | 3.870 | -0.67% |
| read/0/1/4096/2 | 3.106 | 3.200 | +2.27% |
| write/0/8/257/1 | 3.853 | 3.802 | -0.53% |
| read/0/8/257/1 | 3.800 | 3.895 | +2.38% |
| write/0/8/257/2 | 4.567 | 4.508 | -1.26% |
| read/0/8/257/2 | 3.854 | 3.921 | +2.12% |
| write/0/8/4096/1 | 4.181 | 3.879 | -6.83% |
| read/0/8/4096/1 | 3.065 | 3.061 | -0.21% |
| write/0/8/4096/2 | 4.975 | 4.625 | -6.98% |
| read/0/8/4096/2 | 3.061 | 3.067 | +0.21% |

## serial: versão recebida

| Caso | Recebida ciclos/B | Atual ciclos/B | Delta pareado |
|---|---:|---:|---:|
| write/0/1/257/1 | 4.391 | 4.237 | -5.10% |
| read/0/1/257/1 | 4.781 | 4.702 | -2.01% |
| write/0/1/257/2 | 4.526 | 4.357 | -3.78% |
| read/0/1/257/2 | 4.944 | 4.859 | -1.61% |
| write/0/1/4096/1 | 3.902 | 3.783 | -3.35% |
| read/0/1/4096/1 | 3.984 | 3.983 | -0.15% |
| write/0/1/4096/2 | 3.892 | 3.805 | -2.11% |
| read/0/1/4096/2 | 4.149 | 4.147 | +0.71% |
| write/0/8/257/1 | 3.838 | 3.747 | -2.95% |
| read/0/8/257/1 | 4.839 | 4.816 | -0.72% |
| write/0/8/257/2 | 4.480 | 4.411 | -0.78% |
| read/0/8/257/2 | 4.906 | 4.838 | -0.77% |
| write/0/8/4096/1 | 3.935 | 3.928 | -0.63% |
| read/0/8/4096/1 | 4.028 | 4.059 | +0.80% |
| write/0/8/4096/2 | 4.911 | 4.907 | -0.59% |
| read/0/8/4096/2 | 4.028 | 4.048 | +0.59% |

## serial_multi: versão recebida

| Caso | Recebida ciclos/B | Atual ciclos/B | Delta pareado |
|---|---:|---:|---:|
| write/0/1/257/1 | 4.374 | 4.289 | -0.88% |
| read/0/1/257/1 | 5.148 | 5.122 | -0.64% |
| write/0/1/257/2 | 4.394 | 4.418 | +0.67% |
| read/0/1/257/2 | 4.798 | 4.791 | +0.17% |
| write/0/1/4096/1 | 3.841 | 3.887 | +0.26% |
| read/0/1/4096/1 | 4.499 | 4.478 | -0.30% |
| write/0/1/4096/2 | 3.843 | 3.891 | +2.13% |
| read/0/1/4096/2 | 4.148 | 4.191 | +0.88% |
| write/0/8/257/1 | 3.822 | 3.864 | +0.80% |
| read/0/8/257/1 | 4.733 | 4.772 | +0.97% |
| write/0/8/257/2 | 4.451 | 4.474 | +0.11% |
| read/0/8/257/2 | 4.777 | 4.799 | +0.42% |
| write/0/8/4096/1 | 3.892 | 3.961 | +1.68% |
| read/0/8/4096/1 | 4.078 | 4.099 | +0.88% |
| write/0/8/4096/2 | 4.878 | 4.975 | +1.45% |
| read/0/8/4096/2 | 4.077 | 4.082 | +0.04% |

## serial_query: versão recebida

| Caso | Recebida ciclos/B | Atual ciclos/B | Delta pareado |
|---|---:|---:|---:|
| write/0/1/257/1 | 4.300 | 4.229 | -1.61% |
| read/0/1/257/1 | 4.686 | 4.670 | -0.28% |
| write/0/1/257/2 | 4.410 | 4.345 | -0.51% |
| read/0/1/257/2 | 4.758 | 4.777 | +0.34% |
| write/0/1/4096/1 | 3.824 | 3.856 | +0.94% |
| read/0/1/4096/1 | 4.073 | 4.050 | -0.65% |
| write/0/1/4096/2 | 3.817 | 3.856 | +0.54% |
| read/0/1/4096/2 | 4.193 | 4.186 | -0.20% |
| write/0/8/257/1 | 3.803 | 3.861 | +0.89% |
| read/0/8/257/1 | 4.720 | 4.695 | -0.42% |
| write/0/8/257/2 | 4.474 | 4.471 | +0.61% |
| read/0/8/257/2 | 4.739 | 4.755 | +0.44% |
| write/0/8/4096/1 | 3.946 | 3.954 | -0.15% |
| read/0/8/4096/1 | 4.088 | 4.073 | -0.61% |
| write/0/8/4096/2 | 4.904 | 4.931 | +0.91% |
| read/0/8/4096/2 | 4.083 | 4.066 | -0.13% |

## interleaved: versão recebida

| Caso | Recebida ciclos/B | Atual ciclos/B | Delta pareado |
|---|---:|---:|---:|
| write/0/1/257/1 | 4.284 | 4.268 | -0.38% |
| read/0/1/257/1 | 3.791 | 3.817 | +1.13% |
| write/0/1/257/2 | 4.202 | 4.185 | -0.48% |
| read/0/1/257/2 | 3.959 | 3.974 | +0.09% |
| write/0/1/4096/1 | 3.871 | 3.877 | +0.59% |
| read/0/1/4096/1 | 3.012 | 3.055 | +1.88% |
| write/0/1/4096/2 | 3.892 | 3.870 | -1.23% |
| read/0/1/4096/2 | 3.199 | 3.200 | -0.48% |
| write/0/8/257/1 | 3.871 | 3.802 | -1.01% |
| read/0/8/257/1 | 3.876 | 3.895 | +0.69% |
| write/0/8/257/2 | 4.571 | 4.508 | -1.73% |
| read/0/8/257/2 | 3.908 | 3.921 | +0.49% |
| write/0/8/4096/1 | 3.906 | 3.879 | -0.68% |
| read/0/8/4096/1 | 3.026 | 3.061 | +1.27% |
| write/0/8/4096/2 | 4.708 | 4.625 | -1.50% |
| read/0/8/4096/2 | 3.050 | 3.067 | +0.68% |

## interleaved_multi: versão recebida

| Caso | Recebida ciclos/B | Atual ciclos/B | Delta pareado |
|---|---:|---:|---:|
| write/0/1/257/1 | 4.792 | 4.419 | -7.72% |
| read/0/1/257/1 | 4.176 | 4.142 | -1.54% |
| write/0/1/257/2 | 4.547 | 4.241 | -6.19% |
| read/0/1/257/2 | 3.850 | 3.819 | -0.70% |
| write/0/1/4096/1 | 4.301 | 3.919 | -7.66% |
| read/0/1/4096/1 | 3.543 | 3.501 | -1.49% |
| write/0/1/4096/2 | 4.254 | 3.888 | -8.63% |
| read/0/1/4096/2 | 3.177 | 3.135 | -0.61% |
| write/0/8/257/1 | 4.325 | 3.850 | -11.13% |
| read/0/8/257/1 | 3.748 | 3.824 | +1.30% |
| write/0/8/257/2 | 4.906 | 4.548 | -6.81% |
| read/0/8/257/2 | 3.802 | 3.812 | +0.40% |
| write/0/8/4096/1 | 4.203 | 4.005 | -4.28% |
| read/0/8/4096/1 | 3.103 | 3.121 | +0.83% |
| write/0/8/4096/2 | 5.042 | 4.825 | -4.40% |
| read/0/8/4096/2 | 3.077 | 3.091 | +0.60% |

## interleaved_query: versão recebida

| Caso | Recebida ciclos/B | Atual ciclos/B | Delta pareado |
|---|---:|---:|---:|
| write/0/1/257/1 | 4.460 | 4.339 | -0.52% |
| read/0/1/257/1 | 3.747 | 3.758 | +0.22% |
| write/0/1/257/2 | 4.227 | 4.239 | +0.89% |
| read/0/1/257/2 | 3.835 | 3.867 | +0.51% |
| write/0/1/4096/1 | 3.862 | 3.898 | +0.36% |
| read/0/1/4096/1 | 3.081 | 3.074 | +0.05% |
| write/0/1/4096/2 | 3.909 | 3.898 | -0.88% |
| read/0/1/4096/2 | 3.174 | 3.201 | +0.34% |
| write/0/8/257/1 | 3.918 | 3.892 | -0.48% |
| read/0/8/257/1 | 3.770 | 3.769 | -0.29% |
| write/0/8/257/2 | 4.567 | 4.534 | -0.57% |
| read/0/8/257/2 | 3.833 | 3.805 | -0.63% |
| write/0/8/4096/1 | 3.986 | 3.989 | +0.06% |
| read/0/8/4096/1 | 3.076 | 3.083 | +0.14% |
| write/0/8/4096/2 | 4.745 | 4.762 | +0.03% |
| read/0/8/4096/2 | 3.063 | 3.075 | +0.11% |

## I/O, memória e persistência

192 pares auditados preservam I/O, polls, FAT1/FAT2/diretório, sessões multibloco e tempo virtual. Conteúdo, espelhos e ordem de publicação aprovados nas duas latências.

PIC24: 48 configurações, RAM estática igual, máximo interno 392 bytes (inclui PCs internos; exclui backend, aplicação e libc).

28 testes aprovados: cortes de escrita/recuperação, falhas/retry, fsync imediato, quase cheio e buffers imutáveis em trânsito.

- x64: {"before": {"static_ram_bytes": 4872, "code_bytes": 46240}, "after": {"static_ram_bytes": 4872, "code_bytes": 46119}}
- x86: {"before": {"static_ram_bytes": 4760, "code_bytes": 34862}, "after": {"static_ram_bytes": 4760, "code_bytes": 34869}}