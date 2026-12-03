# Restauração SPI por aquisição

O driver adquire o barramento após spiIsBusy liberar uma nova transação e antes
de selecionar o cartão ou emitir os clocks de entrada no modo SPI. O novo hook
C sdcardSpi_acquire(frequency) restaura o clock solicitado, modo 0, MSB-first e
frames de controle de 8 bits. Usa 400 kHz durante inicialização e BENCH_SD_SPI_HZ
depois; a frequência real respeita os divisores suportados pelo SPI2/APB1.

No STM32, beginTransaction atualiza o cache do SPIClass. Em seguida HAL_SPI_Init
reaplica polaridade, fase, ordem dos bits, largura e divisor calculado a partir
do APB1 atual. Isso também restaura os registradores quando outro objeto SPI
alterou o periférico sem atualizar o cache do objeto usado pelo cartão. A lógica
fica em stm32_spi_settings.inc, compartilhada pelos ports síncrono/assíncrono.

setClock prepara as fronteiras da inicialização, mas não configura o barramento
enquanto outro dispositivo pode estar selecionado. Não há configuração durante
a espera por spiIsBusy. Em caso de falha de aquisição, o caminho assíncrono
entrega falha sem baixar CS nem enviar o comando.

Um bit livre busAcquired no byte de flags existente do workspace mantém a
aquisição durante os clocks iniciais, comandos, buffers e clocks finais com CS
alto. É liberado após esses clocks, no abort ou na preparação da próxima fase
de inicialização. Não se reconfiguram clock/modo/ordem por poll, setor ou lote
dentro de CMD18/CMD25. As trocas de largura de frames já existentes no RX de
16 bits permanecem; não mudam os parâmetros da sessão. Nenhum endTransaction
foi introduzido, nem configuração estática ou cópia adicional de SPISettings.

O port C de outra placa deve implementar o novo hook e retornar false se não
puder restaurar sua configuração. O driver portátil permanece em C.

## Verificação

Artefatos em `tests/build/spi-acquire-settings/`:

- Modelo HAL com cache de SPIClass: polui os campos de clock/modo/ordem e
  confere restauração mesmo quando beginTransaction não reinicializa o objeto.
  Confere divisor APB1, retorno a 8 bits e falha de configuração com CS alto.
- Modelo do protocolo: nenhum acquire enquanto ocupado; uma aquisição para a
  nova leitura liberada; nenhuma aquisição adicional durante CMD18/CMD25,
  mesmo entre blocos e no encerramento. Inclui inicialização, espera maior que
  o timeout e reset de pedido adiado.
- Integrações síncrona e assíncrona preservam CRC, CMD18/CMD25, erros, barreiras
  e contadores: 21.518 setores lidos, 25.427 gravados e 66.603 comandos;
  3.908 CMD18/CMD12, 977 CMD25 e 4.884 CMD24.
- Compilações STM32 DEBUG/produção. RAM igual: driver 56 bytes, port/SPIClass
  140 e biblioteca/cache 9.648, com oito setores. Limite conservador conhecido
  de pilha igual: 424 foreground + 104 IRQ + 32 frame básico = 560 bytes,
  com as exclusões documentadas em SPI_RX_WORDS.md.
- XC16 normal/short: driver mantém 50 bytes de RAM; limite interno conhecido
  de biblioteca + driver mantém 342/338 bytes. Hooks externos e interrupções
  permanecem fora dessa análise.

O hook spiIsBusy STM32 continua retornando false, como solicitado anteriormente.
