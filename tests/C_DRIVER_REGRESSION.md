# Regressão do driver C — 2026-11-23

## Compilações

- **STM32F446RE:** firmware completo compilado e ligado pelo PlatformIO, ARM GCC
  12.3.1, core STM32duino 3.0.0, `-O3`. RAM total do firmware: **16.588 bytes**;
  Flash: **78.848 bytes**. Nenhuma gravação na placa foi realizada.
- **XC16 2.10 / PIC24FJ256GA702:** `diskio.c` e `benchmark_card.c` compilados como
  C99 em objetos e assembly, com enums normais e curtos. A interface SPI específica
  da placa XC16 não foi fornecida; seus hooks permanecem externos. Não se trata
  de um firmware XC16 ligado para uma placa física.
- Corrigido o include de `SPI/src` no script de integração STM32: `spi_com.c`
  inclui `utility/spi_com.h` e necessita também do diretório pai.

O XC16 informa licença restrita para as opções de otimização. Os limites abaixo
foram calculados sobre o assembly efetivamente produzido, sem presumir uma
otimização disponível apenas em outra licença.

## CRC, persistência e multissetorial

`run_arduino_benchmark.ps1 -OutputDirectory tests/build/c-driver-regression`
passou com o driver compilado em uma unidade **C**, separado do simulador C++:

- CRC7: **32.768** combinações; CRC16: **16.777.216** combinações, contra cálculo
  bit a bit independente.
- SDHC, SDSC v1/v2, CRC do CSD e dos setores, rejeição de dados, status R2,
  ausência de token, timeout, cancelamento e callbacks após programação.
- CMD18/CMD12: fim normal, parada antecipada, mudança de endereço, transição
  para escrita, erros de CRC/token/resposta e cartão permanentemente ocupado.
- CMD25 e token de parada, escrita individual, buffer de escrita imutável e ACK
  somente após a programação simulada estar efetivamente concluída.
- Benchmark com buffers **1, 2, 257, 2048 e 4096 bytes**, pré-alocação e perfil
  multissetorial; duas execuções consecutivas e validação de dados e espelhos FAT.
- Integração SPI multissetorial: **976 CMD18 e 976 CMD12**. O último ciclo teve
  **5.377 setores lidos e 6.353 gravados**; total dos dois ciclos: **18.601 comandos**.
  Esses contadores coincidem com a referência anterior à simplificação/C.

`run_multiread_tests.ps1 -ReadSessionQuery` passou nos dez casos: `fat_legacy`,
`fat_only`, `fat_lfn`, `exfat_only`, `exfat_freefile`, `lfn_exfat`, `focused`,
`backend`, `integration` e `deferred_directory`.
Inclui recuperação exFAT em **22 cortes**, quatro casos de falha/retry, detecção
de CRC inválido do journal, setores rasgados, callbacks antigos, remoção/reinserção,
falhas que impedem desligamento limpo, confirmação final e conferência após remontagem.
Esses testes são executados no computador, sobre mídia e protocolo simulados.

## RAM estática e cache

O cache continua definido em **8 setores de 512 bytes**, sem alteração de
`asyncfatfs_config.h`. Os dois builds habilitam leitura multissetorial e consulta
de sessão. Nenhum novo buffer persistente foi adicionado.

| Medida | Referência | Driver C |
|---|---:|---:|
| ARM: estado + adaptador SPI + ponte do benchmark | 180 | **164 bytes** |
| ARM: biblioteca com configuração exFAT atual | 9.648 | **9.648 bytes** |
| XC16: estado do driver + ponte, enums normais/curtos | 54 | **50 bytes** |

A referência ARM é `tests/build/spi-simplify/before.cpp`, anterior à simplificação
e à remoção do campo de clock. Para XC16, o compilador não aceita o arquivo C++
anterior; compara-se uma transcrição C dos mesmos campos, mantendo o estado em
um byte, como no enum C++ original. Esse resultado compara layout, não dois
firmwares XC16. O adaptador SPI da placa XC16 fica fora dessa comparação.

## Pilha: escopo e resultados

| Alvo/configuração | Escopo | Limite calculado |
|---|---|---:|
| XC16, configuração atual, enums normais | biblioteca + driver + ponte C | **396 bytes** |
| XC16, configuração atual, enums curtos | biblioteca + driver + ponte C | **398 bytes** |
| ARM, `-O3` | driver + port STM32 + SPI/GPIO/tempo analisados | **136 bytes** |

Os valores XC16 incluem os PCs de retorno. O limite de 400 bytes foi atendido
**nesses escopos**. Não incluem o corpo dos hooks SPI da placa XC16, libc/rotinas
do compilador, callbacks indiretos da aplicação ou interrupções. O valor ARM não
inclui a pilha da biblioteca ou da aplicação chamadora e corta funções externas
não compiladas na análise. Não constituem medição do pico total do firmware.

A matriz PIC24 também compilou oito configurações da biblioteca, em duas larguras
de enum, com pilha **da biblioteca isolada** de até 392 bytes. Os limites combinados
396/398 acima são da configuração atual, não uma garantia para todas as combinações
de recursos opcionais dessa matriz.

Os resultados estão em `tests/build/c-driver-regression`, incluindo `arm/report.json`,
`xc16/report.json`, `library-pic24/report.json`, objetos, assembly e logs de execução.
Reprodução: `stm32_spi_resources.ps1`, `stm32_spi_resources.py`,
`optional_stack_budget.py` e `spi_driver_xc16.py`.

O contador de RAM XC16 foi corrigido para reconhecer reservas na mesma linha
do rótulo (`_sdcard: .space 50`). A auditoria agora rejeita estados contados como
zero bytes, evitando uma aprovação indevida da comparação.

Um teste unitário auxiliar do analisador (`test_pic24_stack_budget.py`) não pôde
concluir: o ambiente negou acesso aos arquivos temporários e a autorização para
reexecutá-lo fora dessa restrição foi recusada pelo usuário. Não houve nova
tentativa. Isso não interrompeu as compilações, as regressões do driver/biblioteca
ou as análises de assembly e RAM descritas acima, que concluíram com sucesso.
