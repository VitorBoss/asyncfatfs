# Port STM32 com SPI.h e interrupção HAL

O ajuste posterior que une RX e próximo TX na mesma IRQ, com `xchg_spi`
síncrono, está em [SPI_RX_JOINED.md](SPI_RX_JOINED.md).

## Controle de RX a 20 MHz

O caminho full duplex do HAL pode enfileirar TX antes de RX ser consumido.
No F4, atrasar a interrupção nesse intervalo permite overrun do registrador
RX. A inicialização a 400 kHz pode passar e a primeira leitura do volume
falhar após a mudança de clock.

O port agora mascara TXE antes de despachar o handler TX do HAL. A interrupção
RXNE só reabilita TXE para o próximo despacho; HAL consome RX primeiro. Assim
há no máximo um byte em trânsito, mantendo HAL, SPIClass e a conclusão do lote
por interrupção. O ponteiro do handler HAL TX é guardado nos seis bytes de
scratch do comando, já concluído antes de receber CSD/payload. Trocas de um byte
não reutilizam esse scratch, pois podem preceder o envio do comando. O teste
do port roda em ABI de 32 bits, como o STM32.

O teste reproduz HAL error 4 (overrun) sem esse controle e passa com ele.
As compilações e testes estão em `tests/build/spi-rx-pacing/`. Setores/comandos,
cache, RAM e limite estático de pilha de produção permanecem iguais à versão
SPIClass anterior; a diferença de 32 bytes da migração C/C++ abaixo permanece.

Com AFATFS_DEBUG, a primeira falha é capturada antes de abortar/limpar o estado.
`haltBenchmark()` imprime uma linha `SPI failure:` após o erro, com estado do
protocolo, fases, último byte, retorno HAL, ErrorCode, SR/CR2, contagens TX/RX e
número de interrupções. Não há impressão no caminho SPI ou durante medição.
O registro e seus contadores não são compilados em produção. Essa instrumentação
permite distinguir overrun, timeout, rejeição HAL e resposta inválida no cartão
real; o teste simulado não confirma sozinho a causa do erro observado na placa.

O adaptador STM32 passa de `stm32_spi_port.c` para `stm32_spi_port.cpp`.
A biblioteca, `diskio.c`, seus estados e o caminho XC16 continuam em C.

O port usa `SPI.h`. `SD_SPI` é uma referência ao objeto `SPI` do core, evitando
alocar um segundo SPIClass. Os setters configuram PB15/PB14/PC7; CS continua em
PC6. `beginTransaction()` é chamado somente nas duas mudanças de frequência,
400 kHz e frequência operacional, sem reconfigurar o bus em cada seleção.
Não se chama `endTransaction()`.

As transferências mantêm `HAL_SPI_Transmit_IT`/`HAL_SPI_TransmitReceive_IT`, agora
usando `SD_SPI.getHandle()`. Os callbacks e `SPI2_IRQHandler` conservam ligação C.
As respostas continuam sendo consumidas somente no próximo poll após conclusão;
CS permanece ativo durante CMD18/CMD25. Não há sobreposição de workspace com
campos internos do SPIClass. O build deixa a biblioteca SPI do framework para
o resolvedor de dependências do PlatformIO, evitando compilar cópias duplicadas.

## Recursos medidos

| Produção STM32F446 | Port HAL C | Port SPIClass C++ |
| --- | ---: | ---: |
| Estado SPI | 108 bytes | 120 bytes |
| Workspace separado | incluído acima | 20 bytes |
| Total do port | 108 bytes | 140 bytes |
| Estado do driver | 56 bytes | 56 bytes |
| Biblioteca e cache | 9.648 bytes | 9.648 bytes |
| Cache | 8 setores | 8 setores |

A migração exige **32 bytes adicionais de RAM estática** neste SDK. Isso é uma
exceção à restrição anterior de RAM inalterada; a diferença é explícita no
relatório e na opção `--spi-class` dos verificadores, não aceita silenciosamente.

O limite estático conservador continua em 424 bytes para chamadas normais, mais
104 bytes do handler SPI HAL e 32 bytes do frame básico de exceção: 560 bytes
no total, iguais ao port anterior. Valem as exclusões de callbacks da aplicação,
outras interrupções, contexto estendido de ponto flutuante e folhas externas
não compiladas. Isso não é uma medição física de pilha do firmware inteiro.

## Verificação

Passaram a compilação ARM com/sem AFATFS_DEBUG, a auditoria dos símbolos C,
o teste C++ do port com SPIClass/HAL simulados e os testes de continuação SPI,
CRC, CMD18/CMD25, barreiras, erros, timeout, reset e inicialização. A integração
mantém 21.518 setores lidos, 25.427 gravados e 66.603 comandos, iguais ao port C.

Os relatórios estão em `tests/build/spi-class/`:

- `production/arm/interrupt-comparison.json`: RAM e comparação de pilha.
- `guard-audit.json`: exclusão dos diagnósticos em produção.
- `async/io-comparison.json`: igualdade dos setores e comandos.

Exemplos de verificadores:

```powershell
./tests/run_sd_write_trace.ps1 -InterruptTransfers -OutputDirectory tests/build/spi-class/async
python tests/spi_interrupt_resources.py --directory tests/build/spi-class/production/arm --spi-class
python tests/write_phase_guards.py --directory tests/build/spi-class --spi-class
```

Não houve upload nem confirmação de correção do erro 5 na placa. O erro 5
identifica falha de I/O do backend; a saída recebida não especifica a etapa
de inicialização/comando que falhou.
