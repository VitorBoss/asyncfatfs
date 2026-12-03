# RX HAL de dois bytes por elemento

O port mantém SPIClass, `getHandle()` e `HAL_SPI_TransmitReceive_IT`. Para RX
dummy com buffer alinhado a uint16_t e comprimento par, configura DataSize de
16 bits e passa ao HAL metade do número de bytes. O TX dummy é 0xFFFF, portanto
o cartão recebe exatamente os mesmos bits e o mesmo número de clocks. Somente
um elemento de hardware pode estar em trânsito: o próximo TX continua sendo
despachado após consumir o RX anterior. Um atraso de IRQ não enfileira outro
elemento capaz de causar overrun.

O handler combinado restaura o handler HAL original antes do último elemento.
Conclusão e erros continuam sendo sinalizados por interrupção. No próximo poll,
o port normaliza as palavras MSB-first para a ordem original de bytes, usando
REV16 e memcpy, e restaura DataSize de 8 bits antes de retornar sucesso.
Somente então o driver executa o CRC sobre os bytes normalizados.

HAL_SPI_Init desabilita o periférico antes de alterar DFF. O port reabilita SPE
após a configuração, pois SPIClass::transfer() usa a transferência síncrona do
core. Essa troca de largura só ocorre sem transferência em andamento; mantém
frequência, modo, pinos e CS. CMD18/CMD25 conservam suas sessões e barreiras.
Comandos, tokens, CRC no fio, escrita e `xchg_spi()` continuam em 8 bits;
`xchg_spi()` permanece síncrono. Não se adiciona DMA nem outro buffer.

Tamanhos ímpares, buffers desalinhados e full duplex com TX explícito conservam
o caminho de 8 bits. Abort restaura esse modo; falha de reconfiguração não pode
publicar uma leitura bem-sucedida. O estado anterior de DataSize é preservado
quando HAL_SPI_Init falha, para permitir uma restauração real na tentativa de
abort seguinte.

O atendimento não final também chama o TX original diretamente, eliminando a
chamada indireta adicional e a atualização repetida de CR2 por elemento. TXE
já foi mascarado no primeiro TX e permanece assim até o fim do buffer.

## Verificação

O modelo do port mediu a mesma transferência e os mesmos bytes:

| Payload | 8 bits, RX/TX combinado | 16 bits |
| --- | ---: | ---: |
| IRQs por trecho de 256 bytes | 257 | 129 |
| IRQs de payload por setor, dois trechos | 514 | 258 |

A redução é de 49,8% no payload. O ganho real de velocidade depende da medição
na placa; inicialização HAL e normalização de bytes também consomem CPU.

O teste do port verifica entrada não uniforme para detectar troca de bytes,
ordem dos dados, comprimentos de 1 a 18 bytes, buffers desalinhados, atrasos de
IRQ, abort parcial, falha ao entrar em 16 bits e falha ao restaurar 8 bits.
Também confirma que o periférico está habilitado em 8 bits antes de xchg_spi,
que TX explícito permanece intacto e que o último RX fecha pelo HAL original.

A integração do driver/filesystem mantém CRC, CMD18/CMD25, sync, rejeição de
erros e os mesmos contadores da fixture: 21.518 setores lidos, 25.427 gravados
e 66.603 comandos. Ela usa o modelo de protocolo SPI; a conversão 16/8 bits do
port é coberta separadamente pelo modelo HAL descrito acima. Houve compilação
ARM com o SDK STM32, mas não upload ou medição de velocidade na placa.

## Recursos

Comparação de produção com o port SPIClass anterior:

- Driver: 56 bytes antes/depois.
- SPIClass e workspace: 140 bytes antes/depois.
- Biblioteca/cache: 9.648 bytes antes/depois, com oito setores de 512 bytes.
- Pilha conhecida: 424 bytes foreground + 104 IRQ HAL + 32 do frame básico
  de exceção = 560 bytes antes/depois.

O verificador inclui os handlers HAL de 8 e 16 bits. Os handlers de 16 bits
usam um frame local de quatro bytes, mas o restauram antes de saltar para
SPI_CloseRxTx_ISR. O teste examina o código ARM e a relocação de tail branch;
não soma esse frame como se permanecesse empilhado durante o fechamento.
Continuam valendo as exclusões de callbacks externos, outras interrupções e
contexto estendido de ponto flutuante; não se trata de um pico físico de pilha
do firmware inteiro. A diferença anterior de 32 bytes da migração SPIClass
permanece; esta otimização não aumenta RAM.

Os artefatos ficam em `tests/build/spi-rx-words/`: `async/hal-port-result.log`,
`async/io-comparison.json`, `production/arm/interrupt-comparison.json`,
`production/arm/hal_spi.dis` e `guard-audit.json`.

```powershell
./tests/run_sd_write_trace.ps1 -InterruptTransfers -OutputDirectory tests/build/spi-rx-words/async
python tests/spi_interrupt_resources.py --directory tests/build/spi-rx-words/production/arm --spi-class --baseline-spi-class
python tests/write_phase_guards.py --directory tests/build/spi-rx-words --spi-class
```
