# Despacho direto do RX intermediário

SPI2_IRQHandler reconhece RXNE sem OVR/MODF/FRE, exige RXNEIE habilitado e
confere que RxISR ainda aponta para o handler dedicado de palavras dummy.
Somente esse caso chama diretamente sdcardSpi_receiveWords. A seleção de
largura já ocorreu no início da transferência; não há novo estado em RAM.

O handler é incorporado pelo compilador ARM no corpo da interrupção. O caminho
intermediário não chama funções, não cria frame de pilha e evita o dispatcher
HAL e sua chamada indireta. O fallback é um salto para HAL_SPI_IRQHandler.

A primeira transmissão e o último RX seguem pelo HAL. Antes de transmitir a
última palavra, o handler já restaura o RxISR original, portanto o fechamento
não pode usar o atalho. RX mascarado e flags de erro também seguem pelo HAL.
Um erro simultâneo com RXNE não entra no atalho; a prioridade de tratamento
dentro do HAL continua sendo a do SDK. O despacho normal de 8 bits e TX não
foi substituído.

O RX continua drenando DR antes de enviar uma única palavra sucessora. Nenhum
TX antecipado foi introduzido; atrasos no atendimento não permitem overrun por
acúmulo de palavras. Não há loop de espera na interrupção. CRC, normalização,
restauração de 8 bits, xchg_spi síncrono, callbacks, poll, CS, CMD18/CMD25 e
barreiras de persistência conservam seus caminhos anteriores.

## Verificação

Artefatos em `tests/build/spi-rx-fast-dispatch/`:

- Modelo HAL: 129 IRQs por trecho de 256 bytes, com apenas dois despachos HAL
  (antes eram 129). Primeiro TX e último RX continuam genéricos. Testes incluem
  RXNE mascarado e RXNE simultâneo com OVR, MODF e FRE, além de dados não
  uniformes, atrasos, abort, falhas, largura, alinhamento e tamanhos curtos.
- Regressão assíncrona: CRC, CMD18/CMD25, barreiras, erros, timeout, reset,
  SDSC e integração do benchmark/filesystem. I/O igual à referência: 21.518
  setores lidos, 25.427 gravados, 66.603 comandos; 3.908 CMD18/CMD12,
  977 CMD25 e 4.884 CMD24.
- Compilação STM32 real DEBUG/produção e auditoria dos diagnósticos.
- RAM de produção igual: driver 56, port/SPIClass 140 e biblioteca/cache
  9.648 bytes; cache de oito setores. Nenhum buffer ou campo foi adicionado.
- Limite conservador conhecido de pilha igual: foreground 424 + IRQ 104 +
  frame básico de exceção 32 = 560 bytes. As exclusões de callbacks externos,
  outras IRQs e contexto estendido de FPU seguem SPI_RX_WORDS.md.

O verificador de recursos salva `production/arm/rx-dispatch.dis` e exige
frame zero, ausência de chamadas e tail branch ao HAL no IRQ de produção.
O ganho de velocidade requer medição na placa; o modelo não prevê KB/s.
