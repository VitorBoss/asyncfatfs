# CMD25 contínuo entre lotes

O `blockCount` de `sdcard_beginWriteBlocks()` informa o lote disponível; não
encerra mais a sessão ao chegar a zero. Após a resposta de aceitação e o fim do
busy de cada bloco, o driver permanece em READY, selecionado e com CMD25 aberto.
O próximo bloco contíguo reutiliza a sessão, inclusive quando outro lote começa.
O contador existente satura em zero, sem novo estado ou buffer.

Leitura e escrita não contígua continuam solicitando parada assíncrona. Metadados,
incluindo o caminho direto do journal, aguardam `sdcard_endWriteBlocks()` retornar
sucesso antes da submissão. Sync conserva sua barreira. A parada ainda envia o
token, espera o cartão e valida CMD13. Falhas não liberam como limpa uma página
de metadados que ainda não foi submetida. CRC7/CRC16 e os passos limitados de poll
continuam ativos.

O cache distingue payload de controle no campo de hint já existente:
zero para metadados/escritas sem classificação, um para payload sem hint de
pré-apagamento, e os valores a partir do mínimo de lote para hints de payload.
Somente setores de arquivos normais recebem a classificação de payload;
metadados têm precedência. O tamanho sugerido do lote é consultivo: cada setor
de controle exige parada antes de ser gravado. O driver SPI não envia ACMD23.
Nenhum membro de estrutura ou setor de cache foi acrescentado.

## Verificação

`tests/run_sd_write_trace.ps1` cobre reutilização além do hint, novos lotes,
paradas por leitura/endereço, encerramento explícito, reset, erros e CRC por
comparação exaustiva com a implementação bit a bit. A fixture
`tests/cmd25_metadata.c` usa o cache real: mesmo metadados fisicamente adjacentes
precisam encerrar CMD25, e falha no CMD13 impede sua submissão.

A integração SPI executa o benchmark real, valida conteúdo, leitura e FATs
espelhadas. Contra o executável anterior, nas mesmas operações:

| Contador | Antes | Depois |
| --- | ---: | ---: |
| Setores lidos | 21.518 | 21.518 |
| Setores gravados | 25.427 | 25.427 |
| Comandos SPI | 74.411 | 66.603 |

Na última escrita desse teste, foram 977 CMD25 para 7.812 blocos, com sessões de
4 a 8 blocos. Esses resultados do simulador demonstram redução de comandos;
velocidade e latência no cartão físico ainda precisam ser medidas.

Também passaram os testes de batching (inclusive sem multibloco, falhas/busy e
pré-apagamento destrutivo), regressões FAT32/exFAT, busca no bitmap e persistência
com journal ligado/desligado. Não se declara aprovação da suíte global: os
problemas anteriores de cancelamento de leitura no teste antigo do backend e de
rejeição GPT não fazem parte desta alteração.

## Recursos de produção

Comparação com os fontes capturados antes desta alteração, cache de oito setores:

| Medição | Antes | Depois |
| --- | ---: | ---: |
| RAM da biblioteca ARM | 9.648 bytes | 9.648 bytes |
| RAM do driver ARM | 56 bytes | 56 bytes |
| RAM do driver XC16 | 50 bytes | 50 bytes |
| Pilha interna biblioteca + driver XC16, enums normais | 342 bytes | 342 bytes |
| Pilha interna biblioteca + driver XC16, enums curtos | 338 bytes | 338 bytes |

A análise XC16 inclui chamadas diretas e endereços de retorno; callbacks,
rotinas externas e interrupções são limites explícitos da análise. Nos objetos
ARM, a soma conservadora das chamadas diretas caiu de 552 para 544 bytes; ela
inclui caminhos de estados mutuamente exclusivos e não comprova pico total
abaixo de 400 bytes no STM32. Não houve aumento observado de frames de produção.
O port STM32 mantém 108 bytes de RAM. A auditoria dos objetos confirma que os
diagnósticos e sua RAM adicional permanecem atrás de `AFATFS_DEBUG`.

Os relatórios reproduzíveis desta execução ficam em
`tests/build/cmd25-continuous/`: `spi/io-comparison.json`,
`production/arm/comparison.json`, `xc16-comparison.json` e `guard-audit.json`.
