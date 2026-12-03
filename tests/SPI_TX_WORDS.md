# TX de setores com palavras SPI de 16 bits

O port STM32 usa 256 palavras por setor TX de 512 bytes. O primeiro TX
mascara TXE; cada RX consome DR antes de lançar o sucessor. O último RX usa
o fechamento HAL original. Assim, o atraso de uma IRQ nunca acumula duas
palavras no registrador RX. Flags de erro continuam pelo dispatcher HAL.

Cada par do buffer é carregado com `memcpy` e invertido somente no registro
transmitido. Não há modificação do buffer, exigência de alinhamento TX nem
scratch de setor. O último RX descartado ocupa `receivedCrc`, campo de 16 bits
já existente e ocioso durante TX. O fechamento distingue esse sink do buffer
RX e restaura 8 bits sem percorrer ou normalizar os dados descartados.
Comandos, comprimentos diferentes de um setor e full duplex explícito mantêm
o caminho anterior. `xchg_spi` permanece síncrono.

CRC continua no protocolo C, limitado por poll; nenhuma alteração foi feita
em `diskio.c`, no filesystem ou na duração de CMD18/CMD25 e seus callbacks.

Validação em `tests/build/spi-tx-words/`:

- Modelo do port real: ordem de todos os bytes, fontes alinhada/desalinhada
  imutáveis, canários, descarte RX, retorno a 8 bits, IRQs atrasadas, abort e
  flags de erro. TX passou de 513 para 257 IRQs por setor.
- Regressão de protocolo: CRC, payload/CRC limitados por poll, sessões,
  arbitragem, timeout, reset, SDSC e callbacks após programação.
- Integração benchmark/filesystem: 21.518 setores lidos, 25.427 escritos e
  66.603 comandos, iguais ao baseline. CMD18/CMD12: 3.908 de cada;
  CMD25: 977 sessões, 7.812 blocos; CMD24: 4.884 comandos.
- Compilação com SDK STM32F446RE real. RAM do port inalterada; workspace de
  20 bytes, objeto SPI do core de 120 bytes, biblioteca/cache inalterados
  (cache de oito setores/4.096 bytes).
- Produção ARM: setup de transferência 32 bytes antes/depois; handlers novos
  com frame zero e wrappers de compatibilidade em tail-call. A estimativa
  conservadora combinada permanece 560 bytes (424 foreground + 104 IRQ +
  32 exceção); este trabalho não estabelece limite total inferior a 400.

Não houve upload nem medição de velocidade no cartão físico. A redução de
IRQs é confirmada pelo modelo; o ganho de KB/s precisa ser medido na placa.
