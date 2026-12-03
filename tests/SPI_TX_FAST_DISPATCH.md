# Dispatcher direto de TX de 16 bits

`SPI2_IRQHandler` reconhece o handler de RX intermediário do TX de setor e
o atende diretamente, como já fazia para RX dummy em palavras. O caminho
exige RXNE, RXNEIE habilitado e ausência de OVR/MODF/FRE. Qualquer outro caso
segue pelo HAL. O último RX tem seu handler HAL restaurado antes de chegar,
mantendo fechamento/callbacks e tratamento de erro originais.

O handler drena RX antes de escrever o próximo par, preservando uma única
palavra em voo. O contador TX é derivado de RX após o envio, eliminando uma
leitura/decremento volátil por palavra. A inversão acontece somente no valor
enviado a DR; fontes alinhadas/desalinhadas permanecem imutáveis. Não há novo
estado, buffer, campo ou alteração em diskio.c/filesystem.

Verificação em `tests/build/spi-tx-dispatch/`:

- Modelo do port real: 257 IRQs por setor, mas 257 -> 2 passagens HAL. As
  255 palavras intermediárias usam o dispatcher direto. Ordem dos 512 bytes,
  fonte imutável, canários, buffer desalinhado e restauração de 8 bits passaram.
- IRQs atrasadas mantêm uma palavra em voo; RXNEIE desabilitado não consome
  dados. OVR/MODF/FRE, isolados com RXNE, retornam ao HAL tanto em RX quanto TX.
  Abort libera a transferência e preserva a fonte.
- Regressões e integração com CRC opcional 0/1 preservam erros, persistência,
  CMD18/CMD25 e I/O: 21.518 setores lidos, 25.427 escritos, 66.603 comandos.
- SDK real STM32F446RE: produção e debug compilados. Desmontagem de produção
  confirma os caminhos RX/TX embutidos, sem chamada ou frame no dispatcher,
  e fallback por tail branch ao HAL. Handler intermediário TX também tem
  frame zero. RAM permanece driver 56, port/core SPI 140, biblioteca 9.648
  bytes (incluindo oito setores de cache). Limite combinado conservador de
  pilha segue 560 bytes incluindo IRQ e frame de exceção, sem aumento.

Não houve upload nem medição de KB/s na placa; o ganho confirmado pelo modelo
é a redução de passagens pelo dispatcher genérico por setor.
