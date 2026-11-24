# Benchmark Arduino / STM32

Adaptação do `loop()` de `_sdBenchmark/src/bench.ino` para AsyncFatFS.
O projeto começa em `sd_benchmark.ino`; o benchmark está em `benchmark.cpp`.
O driver é C99 em `diskio.c`, com `sdcard_t`, `pendingOperation`, helpers
`sdcard_*`, implementações `sdcardSpi_*`, wrappers públicos e um único
`switch` de estados em `sdcardSpi_poll()`, seguindo o `diskio.cpp` fornecido.
`sdcard_impl.h` adapta as definições fornecidas; `sdcard_standard.h` reúne
os comandos do protocolo. O aviso original está em `LICENSE.sdcard`.

## Executar

Na raiz deste repositório, usando PlatformIO:

```powershell
pio run -d examples/sd_benchmark -e STM32F411CE
pio run -d examples/sd_benchmark -e STM32F411CE -t upload
pio device monitor -d examples/sd_benchmark -b 115200
```

O upload é uma etapa manual: o exemplo não foi gravado na placa. O teste começa
uma vez e um caractere recebido pela serial inicia outra execução. Cada execução
cria ou substitui **BENCH.DAT**, no diretório raiz do cartão já formatado.

Os ambientes `STM32F446RE` e `STM32F407VE` também correspondem às placas do
projeto original. O adaptador `stm32_spi_port.c` usa diretamente a API C
`spi_init`/`spi_transfer` do core STM32, que também é usada por `SPIClass`.
Mantém os mesmos pinos e os clocks de 400 kHz/20 MHz, configurados somente
no início e na conclusão da inicialização. Não há objeto `SPIClass` nem
chamadas a `beginTransaction`/`endTransaction` no driver.

| Sinal | Pino STM32 |
|---|---|
| MOSI | PB15 |
| MISO | PB14 |
| SCK | PC7 |
| CS, ativo baixo | PC6 |

O driver inicializa o cartão a 400 kHz e passa a 20 MHz após validar a capacidade.
`BENCH_SD_SPI_HZ` permite reduzir a frequência operacional (máximo 25 MHz).
A configuração usa apenas o framework Arduino STM32 e a biblioteca deste
repositório; não há dependência externa para o sistema de arquivos ou o driver SD.

O script de build compila `../../lib/asyncfatfs.c` e `fat_standard.c` como C,
com as mesmas opções de configuração do sketch. Os perfis padrão usam a API
nativa, cache de oito setores e FAT16/FAT32. Para um cartão exFAT, acrescente
`-DASYNCFS_ENABLE_EXFAT` a `build_flags`. Isso não habilita journaling.

### Journal opcional — uma opção para exFAT e FAT32

Os journals de exFAT e FAT32 ficam **desativados por padrão**. Para habilitar
os dois juntos, defina `AFATFS_ENABLE_JOURNAL` em toda a compilação, por exemplo
com `-DAFATFS_ENABLE_JOURNAL` em `build_flags`, ou descomente a definição em
`asyncfatfs_config.h`. LFN e exFAT, isoladamente, não ativam o journal.

O ambiente `STM32F446RE` usa o padrão sem journal. O perfil
`STM32F446RE_nojournal_test` é um alias para essa configuração com diagnóstico;
`STM32F446RE_journal` acrescenta a opção única para a comparação A/B.
O diagnóstico imprime `JOURNAL=ON/OFF` quando `AFATFS_DEBUG` está habilitado.

CRC, cache de oito setores, transferências multissetoriais, flush/fsync e ACK após
programação não mudam com essa opção. Sem journal não há undo/replay nem recuperação
atômica de metadados após queda de energia. Em exFAT, os marcadores dirty/clean
continuam sendo gravados com suas barreiras; um volume encontrado sujo fica em
somente leitura. Journals existentes não são apagados pelo modo desativado.
O workspace compartilhado de validação/mount exFAT permanece alocado; a opção
controla o provisionamento, a captura, o checkpoint e a recuperação do journal.

Para comparar, mantenha cartão, pinos, clock, buffer e pré-alocação iguais e
mude somente o ambiente. A compilação e o upload continuam ações distintas.

## Parâmetros

Adicione as opções a `build_flags` do ambiente desejado:

| Opção | Padrão | Significado |
|---|---:|---|
| `BENCH_BUFFER_SIZE` | 2048 | Bytes de cada pedido lógico; aceita também 257 e 4096. |
| `BENCH_FILE_SIZE_MB` | 5 | MB decimais: 1 MB = 1.000.000 bytes. |
| `BENCH_WRITE_COUNT` | 2 | Passagens de escrita. |
| `BENCH_READ_COUNT` | 2 | Passagens de leitura. |
| `BENCH_SKIP_FIRST_LATENCY` | 1 | Exclui o aquecimento das estatísticas de latência. |
| `BENCH_PRE_ALLOCATE` | 0 | Pré-alocação contígua, disponível com a API estendida. |
| `BENCH_TIMEOUT_MS` | 30000 | Limite sem progresso das operações e transferências. |
| `BENCH_SD_SPI_HZ` | 20000000 | Frequência SPI operacional, após inicialização a 400 kHz. |

Assim como o original, são transferidos somente pedidos completos:
`bytes_por_passagem = floor(FILE_SIZE / BUF_SIZE) * BUF_SIZE`. O total real é
impresso e usado no cálculo da velocidade. O padrão transfere 4.999.168 bytes
por passagem, usando um único buffer da aplicação alinhado a quatro bytes.

O ambiente `STM32F411CE_preallocated` combina
`-DASYNCFS_ENABLE_FATFS_API=1 -DBENCH_PRE_ALLOCATE=1`. A reserva é feita antes
da medição. Como `afatfs_expand(..., true, ...)` publica o tamanho reservado,
o teste corta a sobra no cursor antes de sincronizar, dentro do tempo medido.
Esse perfil usa a API estendida e não o pipeline mínimo da API nativa: compare
resultados com o mesmo perfil e a mesma política de pré-alocação.

## O que é medido

A saída mantém o CSV do original:

```text
speed,max,min,avg
KB/Sec,usec,usec,usec
```

- A latência de cada pedido inclui todas as tentativas e polls necessários para
  aceitar os bytes na escrita ou recebê-los na leitura. Escrita aceita no cache
  ainda não significa escrita persistente no cartão.
- A velocidade de escrita inclui a conclusão do `fsync` final. Truncamento e
  pré-alocação iniciais ficam fora desse intervalo; fechamento e desmontagem
  limpa são aguardados ao final, antes de liberar o cartão.
- O aquecimento excluído na escrita termina quando os pedidos aceitos somam ao
  menos um setor; na leitura, exclui o primeiro pedido. Isso não infere um ACK
  físico. Min/max/média usam o mesmo conjunto de amostras, ao contrário da média
  do original, que incluía a primeira amostra mesmo quando ela era excluída dos
  extremos. Sem amostras, os campos de latência são zero.
- Todos os bytes lidos são verificados, incluindo o padrão alfabético, CR e LF.
  Essa verificação fica fora da latência individual e dentro do tempo total de
  leitura. As leituras são feitas com o cache normal, sem desmontar entre passes.
- Os contadores finais são setores físicos lidos/escritos pelo adaptador,
  incluindo metadados e montagem/desmontagem.

O driver controla o protocolo SD diretamente: CMD0/CMD8/ACMD41/CMD58 para
inicialização, CSD para capacidade, CMD16 e endereços em bytes para SDSC, e
endereços em setores para SDHC/SDXC dentro do limite de 32 bits da biblioteca.
CRC7 é enviado nos comandos e CRC16 é calculado/verificado nos dados.
Ambos usam lookup tables constantes: 256 bytes para CRC7 e 512 bytes para CRC16.
No linker padrão STM32, ficam em Flash (`.rodata`), sem consumir RAM estática.
O recebimento usa TX nulo para gerar bytes 0xFF, sem preencher previamente o buffer.

Leituras usam CMD17. Escritas usam CMD24 ou CMD25 para sequências contíguas,
terminadas pelo token de parada 0xFD. Uma mudança de endereço ou uma leitura
encerra primeiro a sequência de escrita. O driver não faz pré-apagamento
especulativo. As sessões opcionais de leitura mantêm limites e consulta de
sequência usando CMD17, sem leitura antecipada fora do intervalo.

O trabalho de dados é dividido em blocos de 256 bytes por `sdcard_poll()`.
As transferências SPI desses blocos são síncronas; a espera por token e a espera
de programação avançam por polling com timeout. O buffer de escrita permanece
imutável e retido até o cartão sair de ocupado. A resposta de aceitação de dados,
sozinha, não libera o callback. O estado R2 é conferido ao terminar uma escrita
individual ou encerrar uma sequência multibloco.

O reset descarta pedidos ainda não enviados e termina transferências já iniciadas
antes de liberar seus buffers, sem executar callbacks da sessão cancelada. O
timeout do benchmark é avaliado entre polls; as chamadas SPI usam os timeouts do
core STM32. Para medir outro driver, forneça a implementação de `sdcard.h`
e os hooks de `benchmark_port.h`. O arquivo `benchmark_card.c` mantém os
nomes do benchmark separados do driver reutilizável.

## Uso no XC16

Compile `diskio.c` como C99, com os diretórios deste exemplo e `lib` nos includes.
Para habilitar as sessões na biblioteca, mantenha
`AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2` e `AFATFS_READ_SESSION_QUERY=1` na
configuração XC16, como nos ambientes STM32 deste exemplo. O cache continua
configurado em oito setores.
Implemente em C as funções de `sdcard_spi_port.h` usando o SPI, CS e temporizador
da placa XC16. Esse arquivo é a seção de transações dependentes da plataforma do
`diskio.cpp` original: `xchg_spi`, `xmit_spi_multi`, `rcvr_spi_multi`, seleção,
clock e controle de inicialização/encerramento do periférico. As transferências
dessas primitivas são síncronas; a máquina de estados limita cada trecho e as
esperas pelo cartão são assíncronas. Nenhuma primitiva pode reter o buffer após
retornar. O adaptador STM32 não deve entrar no projeto XC16.

`sdcardSpi_init()` apenas inicia o processo. Chame `sdcard_poll()` periodicamente
e aguarde `sdcard_isInitialized()`, verificando `sdcard_isFunctional()` para
detectar falha. Depois inicie a biblioteca. Inicialização e I/O usam o mesmo
estado `sdcard`, sem objetos C++, vtable, buffer global de setor ou CSD persistente.
Os campos de CID/profiler não usados do cabeçalho fornecido não são alocados.
Os timeouts atuais foram mantidos, assim como a confirmação de escrita após
programação e o cancelamento sem reinicialização automática exigido por `sdcard.h`.

`benchmark.cpp`/`sd_benchmark.ino` são somente a interface Arduino do exemplo e
continuam usando a API serial C++ do Arduino. Não fazem parte do driver XC16.
`benchmark_card.c` é uma ponte opcional em C para essa interface.

## Validação local

### Diagnóstico da escrita em 3 MiB

Todo o estudo fica sob `AFATFS_DEBUG`. Habilite `-DAFATFS_DEBUG` em `build_flags`
do ambiente para que a definição valha tanto para a biblioteca C quanto para o
benchmark. Sem essa definição, não são compilados as consultas internas, os
acumuladores, as amostragens adicionais nem os textos de diagnóstico, incluindo
o índice da latência máxima. A saída normal de velocidade/latência permanece.

Após cada passe de escrita, o exemplo imprime `Write diagnostic` para a requisição
que contém o byte de offset 3.145.728. Com buffer de 2048 bytes, é o índice 1536
e o offset inicial é exatamente 3 MiB. Se o passe for menor, informa que a posição
fica fora dele. Não há impressão durante a janela medida.

- `request_us`: latência completa dessa requisição, incluindo o custo do diagnóstico.
- `card_wait_us`: tempo observado nos estados de espera por token, resposta de
  aceitação, programação ou conclusão da parada de uma sequência.
- `metadata_pending_us`: tempo observado com uma operação de alocação, atualização
  de arquivo, travessia de FAT/cursor ou checkpoint do journal pendente.
- `overlap_us`: interseção entre os dois tempos anteriores. Não devem ser somados
  sem subtrair essa interseção.
- `other_us`: intervalos sem nenhuma dessas duas condições, incluindo transferência,
  CRC, trabalho normal da biblioteca e parte do custo da própria instrumentação.

É um diagnóstico por amostragem nas fronteiras de `fwrite` e `poll`, não uma medição
exclusiva de CPU por função nem uma classificação de todos os setores de metadados.
Cada intervalo usa o estado observado no início dele; transições e operações que
começam e terminam inteiramente dentro de uma chamada têm a resolução dessa chamada.
A espera inclui o tempo até o próximo poll reconhecer que o cartão ficou pronto.
Parte do custo de consulta/relógio pode ficar fora da soma amostrada, mas está em
`request_us`. A diferença `metadata_pending_us - overlap_us` representa tempo com
metadados pendentes fora dos estados de espera do cartão; não é CPU pura.

A janela termina quando a requisição inteira foi aceita pela biblioteca. Pode
incluir esperas por dados anteriores ainda no cache; não força flush ou fsync e
não antecipa callbacks. O fsync final mantém o comportamento anterior.
Somente essa requisição é instrumentada: as demais continuam pelo fluxo normal.
Os quatro acumuladores e a latência da requisição ocupam 20 bytes locais. Em
debug, o histograma acrescenta um contador de 32 bits por fase: **140 bytes
locais no total** na configuração atual,
sem ponteiro global, novos campos de runtime ou contadores em RAM estática.

Após `Write diagnostic`, aparecem linhas `Write phase: nome, observed_us=...`
somente para as fases observadas, seguidas de `Dominant metadata phase` com a
fase de metadados de maior duração. Os nomes distinguem busca de espaço, bitmap,
conversão de cadeia, FAT/diretório, esperas de durabilidade, batching, freefile
e os passos individuais do journal (índice, imagem, registro, cabeçalho e commit).
Um journal ativo tem prioridade sobre a fase de alocação que o aguarda. Os tempos
por fase são exclusivos entre si e somam a janela amostrada; não devem ser somados
novamente aos tempos de cartão/metadados do resumo, que medem a mesma janela.
`no_metadata_phase` não concorre à seleção da fase dominante.

O resultado identifica o estado observado durante o pico, não prova sozinho a
causa física do tempo gasto. Mantém a resolução por chamadas do diagnóstico
anterior e a inclusão do custo da instrumentação em `request_us`. A identificação
do pico real do cartão requer uma nova execução na placa com `AFATFS_DEBUG`.

Verificação deste detalhamento: regressão de 4 MB com diagnóstico habilitado
(somatória dos tempos por fase e seleção da dominante conferidas) e regressão
de produção sem as linhas de estudo. A consulta de fase foi testada quanto à
prioridade do journal, ao retorno à fase de alocação e à ausência de I/O/mutação.
Uma auditoria dos objetos ARM confirmou que símbolos e textos do estudo estão
ausentes em produção e que ambos os modos mantêm a RAM estática: benchmark
2.058 bytes, biblioteca 9.648, estado do driver 56 e adaptador SPI 108.
O frame do benchmark ARM foi de 280 bytes em debug e 120 em produção.
O limite interno combinado da biblioteca e driver XC16 em debug permaneceu
em 396/398 bytes, excluindo hooks SPI da placa, libc, callbacks e interrupções.
Esses números não limitam a pilha total do firmware incluindo a aplicação.
Os logs e objetos desta rodada estão em `tests/build/write-phases`.

A conversão C foi compilada em XC16 e no STM32F446RE e passou na regressão
registrada em [C_DRIVER_REGRESSION.md](../../tests/C_DRIVER_REGRESSION.md).
Na configuração atual, biblioteca e driver juntos tiveram limite interno de
396/398 bytes em XC16 (enums normais/curtos), excluindo hooks de hardware,
callbacks, libc e interrupções. O firmware STM32 foi ligado, sem upload.
Os detalhes de RAM e os limites do escopo da análise estão nesse relatório.

A inicialização do cartão também avança por `sdcard_poll()`. `benchmarkBeginCard()`
apenas inicia o processo; seu retorno indica que o início foi aceito.
O chamador consulta `benchmarkCardReady()` e `benchmarkBackendFailed()` antes de
montar o volume. CMD0 e CMD55/ACMD41 são tentados em consultas separadas, com
timeout; a espera pelo token do CSD também devolve o controle entre consultas.
Cada etapa executa um número limitado de transferências SPI síncronas.
O CSD mantém sua validação CRC16, com o mesmo buffer local de 16 bytes.
O cancelamento interrompe a inicialização sem continuar enviando seus comandos.

Os números comparativos históricos abaixo são anteriores à conversão para C;
os resultados atuais e seus escopos estão no relatório acima.

```powershell
./tests/run_arduino_benchmark.ps1
```

O teste executa o código real de `benchmark.cpp` com a biblioteca C e um backend
de I/O atrasado. Cobre buffers de 1, 2, 257, 2048 e 4096 bytes, repetição no mesmo
volume, dados, tamanho final, espelhos FAT, encerramento persistente, corrupção
de byte interno e timeout. O perfil de pré-alocação é testado separadamente.
O teste de protocolo executa o driver SPI real com um cartão simulado, cobrindo
pinos, inicialização SDHC/SDSC, CRC, CMD25 e parada, ACK após programação,
rejeição de escrita, status R2, timeouts, troca de endereço e cancelamento.
Também cobre CMD18/CMD12 em SDHC e SDSC, CRC de cada setor, parada antecipada,
falhas na resposta/parada e liberação do cartão antes de aceitar outra operação.
Um teste integrado executa o benchmark e a biblioteca C sobre esse mesmo driver
e protocolo simulado, com escrita/leitura repetidas e conferência das duas FATs.

As regressões usam simulação de mídia e protocolo no computador. As compilações
STM32/XC16 e as análises de RAM/pilha da conversão C estão registradas no relatório.
O desempenho e a pilha total da aplicação no cartão físico ainda precisam ser medidos.

## Comparar com o resultado SdFat fornecido

As capturas usam KB/s decimais, não KiB/s. A média de latência de escrita é
aproximadamente 3971/2428 = 1,64 vez; a diferença próxima de 12 vezes está na
máxima (30073/2429). Dois passes de 4.999.168 bytes correspondem a 19.528
setores de dados por sentido. Os totais mostrados de 20.445 leituras e 19.984
escritas são 917 leituras e 456 escritas adicionais, incluindo montagem,
metadados e desmontagem; não indicam duplicação do payload.

A comparação exige a mesma placa, clock e pré-alocação. O arquivo SdFat de
referência usa pré-alocação; a captura AsyncFatFS mostra PRE_ALLOCATE=0.
A biblioteca tem garantias de journal/sincronização que também precisam ser
consideradas. A latência do callback de escrita do driver continua aguardando
programação; antecipá-lo faria parecer mais rápido sem manter a mesma garantia.

O projeto habilita `AFATFS_MIN_MULTIPLE_BLOCK_READ_COUNT=2` e
`AFATFS_READ_SESSION_QUERY=1`. Após sincronizar e fechar o escritor, o benchmark
reabre o arquivo apenas para leitura. Isso permite à biblioteca anunciar sequências
contíguas: dentro do cluster em FAT16/FAT32/exFAT e, em FAT32 com clusters de um
setor, entre clusters cujos links já estejam no cache. Dois leitores simultâneos
continuam usando leituras individuais para evitar paradas a cada alternância.

O driver emite CMD18 com o primeiro buffer de uma sequência e mantém CS ativo
entre setores, sem ler dados para buffers adicionais. Cada setor tem CRC16
verificado antes do callback. CMD12 encerra a sequência, inclusive em cancelamento,
mudança de endereço, troca para escrita ou erro. O byte extra de CMD12 é descartado
e seu período de ocupado é aguardado pela máquina de estados, com timeout.
O último callback aguarda também essa parada. Leituras individuais usam CMD17.

A comparação simulada de dois ciclos completos, em FAT32 com clusters de 4096
bytes, manteve 5.377 leituras e 6.353 escritas no último ciclo; a quantidade total
de comandos dos dois ciclos caiu de 24.457 para 18.601. Foram 976 CMD18 e 976
CMD12, com validação completa do conteúdo e das duas FATs. Esses números
demonstram redução de comandos, sem estimar o ganho real de KB/s no cartão.

O cache continua com oito setores. Na compilação ARM Cortex-M4 com `-O3`, o estado
do backend permaneceu com 60 bytes e `SD_SPI` com 120 bytes; as seções de RAM da
biblioteca também permaneceram iguais, com 9.648 bytes na configuração exFAT
atual. As novas flags usam os bits livres do mesmo byte, sem novo buffer.
O limite interno de pilha da biblioteca em PIC24, nas oito configurações testadas
com consulta de sessão, foi de 392 bytes. A análise das chamadas diretas do driver
ARM e dos arquivos SPI/GPIO/tempo compilados encontrou 160 bytes, iguais à versão
CMD17; funções externas,
callbacks da aplicação e interrupções ficam fora dessa análise estática.

Os scripts `tests/stm32_spi_resources.ps1` e `tests/stm32_spi_resources.py` registram
as seções e os caminhos analisados usando o compilador ARM e os metadados locais
do ambiente STM32F446RE. A velocidade e o pico de pilha da aplicação completa
ainda precisam ser medidos na placa.
