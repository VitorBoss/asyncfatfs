# Port SD SPI para dsPIC33E

Adaptador C99 para o motor SPI3 assembly fornecido no projeto RM-ECU-Assembly.
Usa `SPI3_set()`, `SPI3_read()`, `SPI3_write()` e a ISR existente. Não há uma
segunda ISR, tabela de funções ou cópia do protocolo: os estados assíncronos,
CRC opcional, persistência e sessões CMD18/CMD25 continuam no `diskio.c` atual.

## Arquivos no projeto XC16

Compile como C:

- `ports/dspic33e/sdcard_spi_port.c`, em lugar de `stm32_spi_port.cpp`;
- `examples/sd_benchmark/diskio.c`;
- `lib/asyncfatfs.c` e `lib/fat_standard.c`.

Adicione `ports/dspic33e`, `examples/sd_benchmark` e `lib` aos includes. Mantenha
os headers e os includes de trace do exemplo acessíveis. A interface Arduino
do benchmark não é necessária. Preserve o motor assembly e suas variáveis
existentes; não crie outra definição para `_SPI3Interrupt`.

Flags para o perfil atual:

```text
-mcpu=33EP512MU814 -std=c99
-DAFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2
-DAFATFS_READ_SESSION_QUERY=1
```

O cache permanece em oito setores. `SDCARD_USE_DATA_CRC=0` é o padrão; use
`-DSDCARD_USE_DATA_CRC=1` para calcular/validar CRC16. Journal continua seguindo
a configuração da biblioteca, desativado por padrão. `AFATFS_DEBUG` habilita
somente os diagnósticos opcionais; o port não imprime durante a operação.

## Placa e inicialização

`sdcard_dspic33e_board.h` assume a placa de referência: dsPIC33EP512MU814,
FCY=60 MHz, MOSI RE0, MISO RE1, SCK RE2 e CS do cartão RJ4. O `init_spi3_B()`
original deve configurar GPIO/PPS, modo standard e interrupção SPI3 uma vez,
antes de iniciar o cartão. O port configura somente o CS próprio em portInit;
não reinicializa o motor compartilhado a cada aquisição.

Exemplo de sequência na aplicação:

```c
init_spi3_B();             /* Ou a inicialização SPI3 já feita pelo firmware. */
sdcardSpi_init();          /* Apenas inicia; não bloqueia esperando o cartão. */
```

Chame `sdcard_poll()` periodicamente até `sdcard_isInitialized()`, depois inicie
a montagem com `afatfs_init()` e continue chamando `afatfs_poll()`. O port usa
`millis_cnt` e `micros()` do firmware original; a leitura de millis é estável
em CPU de 16 bits. Outra placa pode definir
`SDCARD_DSPIC_BOARD_HEADER="minha_placa.h"`, implementando os mesmos macros,
declarações do motor e acessos a SPI3 usados pelo header padrão.

Toda alteração de SPI3CON1 passa por `SPI3_set(valor)`, incluindo aquisição,
8/16 bits e retorno aos bytes de controle. A função original evita reescrever
uma configuração idêntica. O port escolhe o divisor mais rápido que não exceda
o pedido; com FCY=60 MHz, 400 kHz solicitado resulta em 312,5 kHz (`0x0134`),
e 20 MHz em 20 MHz (`0x0137`). São as combinações PPRE/SPRE do
[manual SPI da Microchip](https://ww1.microchip.com/downloads/en/DeviceDoc/S18.pdf).
Clock/modo são restaurados somente ao adquirir uma transação; mudar 8/16 bits
durante uma sessão preserva clock, modo e CS.

## Contrato assíncrono e compartilhamento

Buffers grandes são submetidos uma vez, sem `spiWait`. O poll observa
`SPI3_flags.SPI_BSY`; a ISR mantém um elemento em trânsito. TX usa 8 bits:
o TX de 16 bits original envia palavras nativas e inverteria cada par de um
buffer de bytes. Assim, a ordem no fio e a fonte imutável ficam preservadas.
RX par/alinhado usa 16 bits; setores deixam a normalização limitada por poll
no protocolo. CSD e clocks iniciais são finalizados pelo port. RX ímpar ou
desalinhado usa bytes. Controles com `xchg_spi()` continuam síncronos, com a
IRQ mascarada apenas durante essa troca e limite finito de espera de SPIRBF.

O port preenche somente o próprio buffer RX com `0xFF` e nunca passa TX nulo
ao `SPI3_read()` original. O fallback nulo usa SPI3_Buffer de 64 bytes e não
serve para um setor de 512. Não foi adicionado outro buffer de setor.

`spiIsBusy()` considera posse lógica, transferência ativa, flag do motor e
flags de buffer. `SDCARD_DSPIC_OTHER_BUSY()` permite incluir CS/reservas dos
demais clientes. Todos os clientes devem respeitar essa arbitragem antes de
reconfigurar SPI3: somente SPI_BSY não representa os intervalos de uma sessão
CMD18/CMD25 ainda selecionada. O port nunca altera CS para finalizar um bloco;
o protocolo mantém CS ativo até o término real da sessão/barreira.

O port usa ponteiros de dados nativos de 16 bits, como a API atual. Não amplia
a API para ponteiros EDS/far; coloque os buffers em RAM acessível ao motor
original e preserve sua configuração de páginas. A ISR fornecida continua
responsável pelo salvamento/restauração de contexto do projeto.

## Overrun: patch necessário na ISR original

O arquivo original apaga SPIROV sem registrar o erro. Para reportá-lo mesmo
com CRC desligado, aplique `spi3_overrun.patch` ao repositório RM-ECU-Assembly:

```text
git apply /caminho/asyncfatfs/ports/dspic33e/spi3_overrun.patch
```

O patch usa o bit 1 livre de SPI3_flags como erro latched, drena a palavra
inválida, para de lançar sucessores e libera SPI_BSY. O port detecta esse bit,
retorna falha e o protocolo cancela/encerra a operação. Não acrescenta RAM,
buffer nem salvamento de registradores. O contador restante é preservado
para diagnóstico e cancelado pelo abort. Sem esse patch o port continua
funcionando, mas não pode detectar um SPIROV já apagado pela ISR.

Na última leitura do projeto externo, esse tratamento já estava presente na
ISR (`SPI3_no_overrun`, erro no bit 1). Nesse caso, não reaplique o patch.

## Verificação realizada

`tests/run_dspic_spi_port.ps1` executa o modelo do motor original em produção
e debug: clocks/SPI3_set, submissão sem espera, tamanhos 1..18/512, alinhamentos,
ordem RX/TX, fonte imutável, busy, posse, erro latched, SPIROV, abort e controle
síncrono com timeout. `git apply --check` confirmou o patch contra a versão
inicial fornecida; a versão externa posteriormente consultada já continha
esse tratamento. Não foi modificado o repositório externo.

`tests/dspic_spi_resources.py` compilou o C real com XC16 2.10 para
dsPIC33EP512MU814, CRC 0/1 e enums normais/curtos, também com diagnóstico no port.
RAM do port: **20 bytes**, o workspace comum, sem buffers novos. Driver C:
52 bytes. O limite interno de chamadas C da biblioteca/driver/port foi
276/280 bytes (enums normais/curtos), **excluindo** assembly SPI3, temporizador,
libc, callbacks da aplicação e contexto de interrupção. Isso não estabelece
uma garantia para a pilha total da ECU.

Artefatos: `tests/build/dspic33e-port/`. Não houve link/gravação da ECU nem teste
no cartão físico. A tentativa de montar o assembly original com o XC16 local
parou nas instruções `movpag` da macro `pushh` de common.inc; o port C compila,
mas o assembly deve usar o ambiente original da ECU ou ter essa compatibilidade
de assembler ajustada separadamente. Nenhum arquivo externo foi alterado.
