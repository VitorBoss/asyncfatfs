# RX assíncrono de um setor por operação

O payload de leitura usa uma única operação SPI de 512 bytes, diretamente na
página de cache já retida pelo driver. CSD, comandos, tokens e CRC no fio
conservam suas operações anteriores. Escritas continuam em trechos de 256 bytes.

Depois que o SPI completa e o port normaliza os bytes e restaura o modo de
8 bits, o driver processa no máximo transferChunk (256) bytes de CRC em cada
poll. O primeiro poll de conclusão processa a primeira metade; o próximo
processa a segunda. Apenas depois disso lê o CRC do cartão e valida o setor.
O callback e a publicação da página continuam aguardando essa validação e,
quando aplicável, o encerramento CMD12. A normalização do setor de 512 bytes
ocorre no poll de conclusão; o orçamento de CRC permanece separado e limitado.

O campo index do workspace, ocioso na fase de payload de leitura e zerado ao
entrar no estado, indica que o setor já foi recebido. O offset existente mede
o progresso do CRC. Não há campo, buffer, alocação ou flag adicional. O port
continua com uma palavra em trânsito e drenagem RX antes do próximo TX;
comprimento maior não modifica a proteção contra overrun.

Por setor, os inícios/fechamentos HAL e as trocas de largura caem pela metade.
As IRQs do payload de 16 bits passam de 258 (dois trechos de 129) a 257
(uma operação). O benefício pretendido é reduzir o custo por operação,
não eliminar as IRQs por palavra. Nenhuma velocidade foi presumida.

## Verificação

Artefatos em `tests/build/spi-rx-sector/`:

- Modelo HAL recebe 512 bytes não uniformes com IRQs atrasadas e confere
  ordem dos bytes, limite de uma palavra pendente, ponteiros finais, 257 IRQs,
  dois despachos HAL, uma restauração para 8 bits e CS preservado.
- Modelo do protocolo exige uma submissão RX de 512 bytes, simula atraso e
  falha de transferência, confere o CRC exato de cada metade em polls distintos
  e exige ausência de nova submissão, callback ou liberação entre as metades.
- Regressão assíncrona e integração benchmark/filesystem: CRC, CMD18/CMD25,
  barreiras de persistência, erros, timeout, reset, SDSC e diagnósticos.
  I/O preservado: 21.518 setores lidos, 25.427 gravados, 66.603 comandos;
  3.908 CMD18/CMD12, 977 CMD25 e 4.884 CMD24.
- Compilações STM32 reais em DEBUG e produção; diagnóstico ausente em produção.
- RAM de produção igual: driver 56 bytes, port/SPIClass 140 e biblioteca/cache
  9.648; oito setores de cache. Limite conservador conhecido de pilha igual:
  foreground 424 + IRQ 104 + frame básico de exceção 32 = 560 bytes.
  Valem as exclusões descritas em SPI_RX_WORDS.md.

A referência do driver preserva também diskio_async.inc anterior para comparar
recursos; copiar apenas diskio.c faria a referência incluir o código novo.
