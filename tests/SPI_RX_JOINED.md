# RX e próximo TX na mesma interrupção

A evolução para RX dummy em elementos de 16 bits, sem RAM adicional, está em
[SPI_RX_WORDS.md](SPI_RX_WORDS.md).

O port STM32 continua usando SPIClass::getHandle() e a transferência HAL por
interrupção para buffers. Agora a interrupção RX consome um byte pelo handler
original do HAL e despacha o próximo TX no mesmo atendimento. TXE permanece
mascarado. Assim, um atraso de interrupção não pode deixar um segundo byte
sobrescrever o registrador RX: só há um byte em trânsito.

O handler combinado é instalado apenas quando mais de um byte será recebido.
Antes de transmitir o último byte, ele restaura o handler RX original. O último
RX fecha pelo HAL, sem passar pela continuação combinada ou enviar outro byte.
Callbacks, busy, CRC e propriedade dos buffers continuam sob o mesmo contrato:
o poll consome a conclusão e valida os dados antes de liberar a operação.

Os dois ponteiros originais do HAL reutilizam o scratch do comando (TX) e o
campo value (RX) do workspace existente. Ambos já estão ociosos no payload/CSD.
Trocas de controle de um byte não sobrescrevem esse armazenamento. Nenhum novo
objeto de runtime, buffer ou handle foi alocado.

Conforme solicitado, `xchg_spi()` é síncrono via `SPIClass::transfer()`. A máquina
de estados usa esse caminho para bytes de controle e CRC. Não se inicia uma
troca síncrona enquanto um buffer HAL ainda está em trânsito. Pacotes de comando
e payload mantêm a transferência assíncrona por interrupção; CMD18/CMD25 mantêm
CS ativo e preservam as barreiras de leitura, metadados, sync e erros.

## Verificação

O modelo do port executou a mesma transferência de 256 bytes com o atendimento
anterior e com o novo:

| Payload RX | Antes | Depois |
| --- | ---: | ---: |
| IRQs por trecho de 256 bytes | 512 | 257 |
| IRQs de payload por setor de 512 bytes (dois trechos) | 1.024 | 514 |

A redução do payload é de 49,8%; comandos/tokens não estão nessa contagem.
As trocas por xchg_spi não geram IRQ de transferência. O teste também cobre
atraso prolongado no atendimento, abort parcial, comprimentos de 1 a 17 bytes,
ordem dos bytes e fechamento final pelo handler original. Sem a proteção, o
modelo continua reproduzindo overrun. O teste de integração verificou CRC,
CMD18/CMD25, persistência/encerramento, leitura de conteúdo e FATs espelhadas.
Os contadores permaneceram iguais: 21.518 setores lidos, 25.427 gravados e
66.603 comandos. O teste do protocolo também impede xchg_spi enquanto há um
buffer assíncrono pendente e verifica que uma falha no último trecho não pode
ser reconhecida como uma leitura bem-sucedida.

## Recursos de produção

Na comparação STM32F446 com o port SPIClass anterior:

- Driver: 56 bytes, inalterado.
- Port: 140 bytes (120 SPIClass + 20 workspace), inalterado nesta alteração.
- Biblioteca/cache: 9.648 bytes, incluindo oito setores, inalterado.
- Limite conservador conhecido: 424 bytes foreground + 104 HAL IRQ + 32 de
  frame básico de exceção = 560 bytes, iguais ao limite anterior.

O handler combinado tem frame de 16 bytes no compilador ARM usado. Esse frame
não acompanha o fechamento final do HAL, pois o handler original já foi
restaurado antes do último RX. O verificador representa explicitamente os
contextos não finais RX/TX; os testes confirmam que a continuação nunca recebe
o último byte. A comparação inclui os handlers indiretos HAL e preserva as
exclusões de callbacks externos, outras interrupções e contexto estendido de
ponto flutuante. Não é uma medição física da pilha completa no STM32.

A diferença anterior de 32 bytes introduzida por SPIClass permanece; esta
alteração não acrescenta RAM. O caminho C/XC16 e o tamanho do cache não mudaram.

Os artefatos desta execução ficam em `tests/build/spi-rx-joined/`, incluindo
`async/hal-port-result.log`, `async/io-comparison.json`,
`production/arm/interrupt-comparison.json` e `guard-audit.json`. A comparação
de produção usa os objetos preservados do driver em
`tests/build/spi-rx-pacing/production/arm/after.*` como versão anterior, mais o
port anterior capturado antes das edições. O verificador aceita
`--spi-class --baseline-spi-class` para contar SPIClass em ambos os lados.

Os testes foram executados no host e o código foi compilado com o SDK STM32
local. O ganho de velocidade precisa ser medido novamente na placa.
