# Adaptação do contrato SPI3 dsPIC33E para STM32

CRC16 dos dados agora é opcional: `SDCARD_USE_DATA_CRC=0` por padrão, como no
original; o modo 1 preserva cálculo e validação descritos nas verificações
anteriores deste documento. Ver `OPTIONAL_DATA_CRC.md` para os dois perfis.

Revisão posterior contra o arquivo original do projeto RM-ECU-Assembly:

| Trecho | Diferença mantida e motivo |
| --- | --- |
| Transações SPI | Registradores SPI3, `spiWait` e configuração de pinos ficam no port. Buffers grandes retornam imediatamente e a conclusão/erro é consultada pelo C; `xchg_spi` permanece síncrono. |
| `sdcard_sendCommand` e inicialização | Continuações substituem as esperas bloqueantes do original. CRC fixo `0x95`, como no original, válido para CMD0(0)/CMD8(0x1AB) com SPI CRC OFF; CMD8/OCR/CSD validam a mídia antes de publicar capacidade. |
| `sdcard_receiveDataBlock` | RX de 512 bytes, normalização STM32 e CRC16 limitado por poll; o buffer só é publicado após a validação. CMD18 termina com CMD12 e seu período ocupado. |
| `sdcard_sendDataBlockBegin/Finish` | Payload assíncrono, buffer imutável e CRC16 real. O original enviava CRC fictício. |
| `sdcardSpi_poll` e conclusão | Callback de escrita após o período ocupado; CMD13 verifica erros e o encerramento de CMD25. Sessões contíguas não terminam a cada lote. |
| Reset/erro/sync | Preservam propriedade dos buffers e encerram sessões antes de liberar o barramento. Restaurar o reset original descartaria essas garantias. |
| API/estado | Faixas válidas, capacidade, contadores e sessões de leitura atendem à biblioteca atual; não há cópia persistente de CID nem vtable adicional. |
| Arbitragem | `spiIsBusy` adia somente novas transações; parâmetros SPI são restaurados na aquisição, sem interromper sessões selecionadas. |
| Diagnósticos | Permanecem nos includes separados e protegidos por `AFATFS_DEBUG`, conforme solicitado anteriormente. |

Foram restaurados os nomes originais dos limites de clocks iniciais, dummy
bytes, atraso de resposta, tamanho de chunk e padrão CMD8. O protocolo usa
`SDCARD_BLOCK_SIZE`, mantendo a verificação de igualdade com o setor do
filesystem. Removidos retorno invariavelmente verdadeiro de seleção, ramo
inalcançável de operação de usuário durante o CSD e comentários/guards redundantes.
Timeouts atuais foram preservados; não se restaurou o limite de inicialização
de 200 ms do original, pois isso alteraria a aceitação de cartões.
As convenções de estilo do projeto continuam aplicadas ao C.

Os artefatos desta revisão ficam em `tests/build/dspic-minimal/`.

O driver agora possui somente o caminho assíncrono, sem `SDCARD_SPI_ASYNC`.
Os resultados abaixo que comparam caminhos síncrono/assíncrono são históricos.
Os estados continuam em `diskio.c`; somente `xchg_spi()` é síncrono.
O CSD usa temporariamente o estado ainda ocioso durante a inicialização,
incluindo o campo de capacidade em ABIs de ponteiros de 16 bits, sem buffer
adicional. A capacidade é publicada após a validação CRC.

Verificação desta simplificação: `tests/build/always-async/`. XC16 C99 passou
com enums normais e curtos; RAM do driver/ponte C caiu de 114 para 52 bytes,
excluindo o workspace e os hooks do port da placa. O limite interno combinado
da biblioteca/driver foi 284/280 bytes, excluindo hooks, libc, callbacks e ISR.
STM32 manteve RAM e a estimativa conservadora de pilha anterior (560 bytes
incluindo IRQ e frame de exceção). A integração preservou os contadores
21.518 leituras, 25.427 escritas e 66.603 comandos, CRC, CMD18/CMD25 e barreiras
de persistência. Não houve validação no dsPIC físico.

Atualização da base: o diskio.c fornecido foi copiado para o exemplo e adaptado
nas posições das rotinas originais. Estados e helpers estão no próprio C.
Os quatro includes de implementação foram removidos; o transporte e a ISR
estão inteiramente em stm32_spi_port.cpp. A referência e o manifesto da cópia
ficam em tests/build/dspic-original-base/original-dspic.c e
source-adaptation.json; as novas verificações usam esse mesmo diretório.

Referências lidas, sem alteração no projeto RM-ECU-Assembly:

- standalone/spi/isr_spi3.s
- standalone/spi/init_spi3.s
- standalone/sdCard/asyncfatfs/diskio.c
- standalone/sdCard/asyncfatfs/sdcard_standard.h

O contrato reproduzido para grandes transferências é submeter o buffer inteiro,
retornar imediatamente, avançar os ponteiros pela ISR e observar a conclusão
depois. Não há cópia intermediária de um setor nem buffer TX temporário.

| dsPIC33E | STM32 |
| --- | --- |
| SPI3_write / SPI3_read | xmit_spi_multi / rcvr_spi_multi; startTransfer fornece também rejeição explícita |
| SPI_BSY da transferência | transferState/transferStatus; só o IRQ publica a conclusão |
| data_size / ptr / rx_ptr | contadores e ponteiros já existentes no handle HAL |
| RX nulo: consumir e descartar | setor TX usa handler de descarte, com um byte final no scratch existente |
| SPI3_set | acquire restaura configuração somente ao obter uma nova transação |
| rcvStat | retorno SUCCESS/WAITING/IN_PROGRESS/ERROR, sem nova variável global |
| máquina central em diskio.c | máquina e helpers STM32 no próprio diskio.c, na organização do original |

## Fluxo

RX e TX de payload usam uma única transferência de 512 bytes. O STM32 mantém
SPI.h/getHandle e HAL_SPI_TransmitReceive_IT. Na escrita, o primeiro TX é
despachado pelo HAL com TXE mascarado; a cada RX intermediário a ISR descarta
o byte e inicia o próximo TX, atualizando os contadores. Há no máximo um
elemento em trânsito. O último RX restaura o handler HAL original, que grava
apenas no scratch de um byte e conclui a operação. Hardware CRC do SPI fica
desabilitado; CRC SD é calculado e validado em software.

Isso corresponde ao fluxo read/drain→next TX da ISR dsPIC, com origem TX
imutável e sem expor dados antes da conclusão. O handle HAL recebe a capacidade
lógica completa, mas seu RX genérico só é instalado para o último byte; todos
os RX intermediários são consumidos pelo handler de descarte. Não se usa DMA.

A leitura conserva o caminho otimizado de 16 bits, dispatcher curto e
normalização/CRC conjuntos. Escrita e leitura processam até 256 bytes de CRC
por poll após o SPI terminar. As rotinas receiveDataBlock e sendDataBlockBegin/
Finish deixam as etapas do protocolo próximas das do arquivo original.

## Melhorias do driver atual preservadas

- xchg_spi síncrono, grandes buffers assíncronos e inicialização por polls.
- CMD18/CMD12 e CMD25 contínuo, com paradas por leitura, metadados, sync e erro.
- CRC fixo válido nos comandos obrigatórios CMD0/CMD8, sem habilitar CMD59;
  CRC16 nos dados, incluindo conferência da leitura.
- Callback de escrita após busy/status e regras de persistência atuais. O
  original avisa após aceitação do payload, antes de terminar a programação;
  esse ponto não foi antecipado nesta adaptação.
- Esperas por token/resposta/busy limitadas por poll e timeout, em vez de
  reproduzir os laços spiWait bloqueantes do original nos controles.
- CSD/capacidade e SDSC/SDHC; metadados CID sem consumidor na API atual não
  adicionam armazenamento persistente ao runtime.
- spiIsBusy permanece o hook externo de arbitragem solicitado anteriormente.
  A ocupação da própria transferência usa transferStatus; não é confundida
  com a ocupação de outro dispositivo nem interrompe uma sessão selecionada.
- Cache de oito setores, diagnóstico atrás de AFATFS_DEBUG e configuração
  clock/modo/ordem apenas por aquisição. Pinos/clock solicitados não mudaram.

O código não é uma reprodução literal dos assemblys: instruções dsPIC, flags
de LCD/barômetro, buffers globais e laços de espera são específicos da placa.
O contrato SD de transferência é reproduzido, preservando as garantias acima.

## Verificação

Artefatos em `tests/build/dspic-spi-contract/`:

- Modelo HAL: wrappers retornam antes da transmissão, RX de 512 bytes mantém
  257 IRQs no modo palavra; TX de 512 bytes usa 513 IRQs (primeiro TX + RXs).
  Confere cada byte TX, origem imutável, descarte, ponteiros finais, IRQs
  atrasadas, overrun, abort, erros e fechamento pelo handler HAL original.
- Modelo do protocolo: um único payload TX de 512 bytes, atraso de conclusão,
  CRC exato em dois polls e callback somente após persistência. Permanecem
  testes de corrupção CRC, CMD18/CMD25, barreiras, timeout, reset e arbitragem.
- Integrações assíncrona e síncrona: 21.518 setores lidos, 25.427 gravados,
  66.603 comandos; 3.908 CMD18/CMD12, 977 CMD25 e 4.884 CMD24, iguais à referência.
- STM32 DEBUG/produção: driver 56 bytes, port/SPIClass 140, biblioteca/cache
  9.648. Limite conservador conhecido de pilha 560 bytes, igual à referência
  (424 foreground + 104 IRQ + 32 frame básico), com exclusões de SPI_RX_WORDS.md.
- XC16 normal/short: RAM 114→114 bytes, usando o snapshot C desta rodada.
  Ele já contém SPI_Buffer[64] no caminho síncrono; não é uma alocação desta
  adaptação. Limites internos de biblioteca + driver permanecem 342/338 bytes.
  Hooks externos, libc, callbacks indiretos e interrupções ficam fora da análise.

O verificador XC16 aceita --baseline-driver para comparar o snapshot C real,
em vez de exigir o layout histórico menor que antecede aquele buffer.
O desempenho e o comportamento elétrico ainda precisam de validação na placa;
os modelos não estimam KB/s nem substituem esse teste.
