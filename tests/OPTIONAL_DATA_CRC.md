# CRC16 opcional no backend SD SPI

`SDCARD_USE_DATA_CRC` aceita 0/1 e vale 0 por padrão. O valor 1 inclui a tabela
CRC16 de 512 bytes, calcula o CRC dos setores escritos e valida setores/CSD
recebidos. O valor 0 remove tabela/cálculo, envia dois bytes `0xFF` na escrita
e consome os dois bytes de CRC recebidos sem compará-los. Não altera CMD59.

A normalização de palavras STM32 continua limitada a 256 bytes por poll nos
dois modos. O buffer TX é imutável; o payload continua assíncrono. Os limites
de tempo, tokens, respostas de erro, espera de programação, CMD13 e encerramento
de CMD18/CMD25 continuam ativos. A opção não muda o cache ou suas barreiras.

Verificações em `tests/build/optional-data-crc/`:

- `run_sd_write_trace.ps1 -DataCrc 0`: CRC recebido propositalmente incorreto
  é ignorado em setores/CSD; TX envia dummy CRC; ordem dos bytes e callback
  após programação, SDSC, arbitragem, rejeição de escrita e barreira de
  metadados (inclusive erro de CMD13) passaram.
- `run_sd_write_trace.ps1 -DataCrc 1`: regressão anterior de CRC, corrupção,
  timeout, reset, sessões multissetoriais e persistência passou.
- Integração nos dois modos: 21.518 setores lidos, 25.427 escritos e 66.603
  comandos, iguais ao baseline. Nenhuma impressão ocorre na medição.
- Compilação STM32F446RE com SDK real e XC16 C99 nos dois modos. XC16:
  driver/ponte 52 bytes de RAM, limite interno biblioteca/driver 284/280 bytes
  para enums normais/curtos, excluindo hooks, libc, callbacks e ISR.
- RAM do port STM32 inalterada; biblioteca/cache não foram modificados.
  Produção ARM mantém a estimativa combinada anterior de 560 bytes incluindo
  IRQ/frame de exceção; não se trata de uma garantia de pilha total <400.
- Símbolo `crc16Table` ausente do objeto ARM padrão, presente no modo habilitado.

Não houve upload nem medição de velocidade no cartão físico.
