# RX de palavras com limite por ponteiro

O primeiro TX dummy de uma recepção alinhada de 16 bits gera `0xFFFF`
diretamente. Com mais de uma palavra, o port deixa de preencher o buffer
com `0xFF`: nenhuma etapa TX lê esse buffer. O fallback de um elemento,
recepção ímpar/desalinhada e full duplex explícito conserva o caminho anterior.

Depois desse primeiro TX, `pTxBuffPtr` marca o destino da última palavra RX.
O handler intermediário drena DR, lança um sucessor, armazena a palavra e
avança somente `pRxBuffPtr`. Compara esse ponteiro com o limite, sem atualizar
contadores HAL a cada palavra. TXE permanece mascarado e só há uma palavra
em trânsito, mesmo se uma interrupção atrasar.

Na fronteira do último destino, uma rotina leaf restaura RxXferCount=1,
TxXferCount=0, o ponteiro TX final e o RxISR original. O último RX fecha pelo
HAL. A compilação ARM confirma tail branch para essa rotina, sem chamada ou
frame retido no dispatcher. A captura de erro deriva os restantes dos
ponteiros durante o trecho customizado; abort e flags de erro usam HAL.

Validação em `tests/build/spi-rx-pointer-limit/`:

- SDK STM32F446RE: caminho comum RX passou de 15 para 10 instruções por palavra.
  Elimina 254 stores do contador RX por setor e o preenchimento prévio de
  512 bytes. As 257 IRQs e duas passagens pelo dispatcher HAL permanecem.
- Modelo do port real passou: tamanhos 1..18, CSD, setores completos, ordem
  não uniforme, buffers desalinhados, canários, fonte TX imutável, IRQs atrasadas,
  RXNEIE desabilitado, OVR/MODF/FRE e abort. Verifica buffer inalterado antes
  do primeiro RX e ponteiros/contadores corretos antes do fechamento HAL.
- Regressões com CRC opcional 0/1 e integração passaram. CMD18/CMD25,
  persistência, arbitragem e I/O preservados: 21.518 setores lidos, 25.427
  escritos, 66.603 comandos. O protocolo C e o filesystem não foram alterados.
- Auditoria exige dispatcher sem frame/chamadas, tail branch para fechamento
  leaf sem frame e fallback HAL. Modela também o primeiro TX customizado.
- RAM inalterada: driver 56, port/core SPI 140 e biblioteca/cache 9.648 bytes;
  oito setores de cache. Setup de transferência segue com frame de 32 bytes;
  handlers/leaf/dispatcher com zero. Limite combinado conservador segue
  560 bytes em produção e 612 em debug, incluindo IRQ e exceção.

Não houve upload nem medição de KB/s no cartão físico.
