# SPI STM32F4 por interrupção HAL

Este relatório descreve o port C anterior. A migração posterior para SPIClass,
incluindo sua diferença de RAM, está documentada em [SPI_CLASS.md](SPI_CLASS.md).

O caminho STM32F4 do benchmark usa `HAL_SPI_Transmit_IT` para transmissão e
`HAL_SPI_TransmitReceive_IT` para recepção/full duplex. `SPI2_IRQHandler` chama
`HAL_SPI_IRQHandler`. Os callbacks HAL apenas registram conclusão ou falha; não
processam o filesystem, não chamam callbacks de arquivos e não alteram CS.
O próximo `sdcard_poll()` consome a conclusão, valida os bytes e avança a operação.

Comandos, respostas, OCR, CSD, tokens, payload e CRC seguem esse contrato.
Comandos de seis bytes e o byte de troca ficam em armazenamento persistente;
nenhuma interrupção guarda ponteiros para variáveis automáticas já retornadas.
O payload usa diretamente a página de cache, em partes de até 256 bytes. O CRC
só avança depois da conclusão. Um erro periférico não permite consumir um byte
antigo como resposta válida. Timeout e cancelamento abortam HAL antes de liberar
o buffer. CSD é recebido no prefixo da operação, ainda ocioso durante o mount,
e esse prefixo é limpo após a validação ou cancelamento.

CMD18/CMD25 mantêm CS ativo entre transferências e lotes. CMD12/token de parada,
busy, CMD13, barreiras de metadados e sync continuam sendo concluídos antes de
liberar a operação. Após elevar CS, o poll envia os clocks de liberação antes
de selecionar o cartão novamente. O começo de CMD25 pode retornar IN_PROGRESS;
o chamador deve fazer poll e repetir até SUCCESS antes de submeter payload.

`diskio_async.inc` contém a continuação do protocolo; o caminho síncrono continua
disponível para outros ports C, incluindo XC16. `diskio_csd.inc` compartilha a
decodificação do CSD. O port HAL está em `stm32_spi_interrupt.inc`.

## RAM e pilha

A configuração `spi_t` começa com o handle HAL. Depois de `spi_init()`, seus
campos de seleção de pinos não são mais usados. Uma união sobrepõe somente essa
cauda com o workspace do protocolo, mantendo o handle HAL intacto. Uma asserção
de compilação impede que a união ultrapasse o tamanho anterior do objeto SPI.
A flag de início de operação usa padding já existente do driver ARM; ela não
é compilada no caminho XC16. Nenhum novo buffer de setor foi alocado.

Na configuração de produção STM32F446 analisada:

| Medição | Antes | Depois |
| --- | ---: | ---: |
| Estado do driver | 56 bytes | 56 bytes |
| Estado do port SPI | 108 bytes | 108 bytes |
| Estado/cache da biblioteca | 9.648 bytes | 9.648 bytes |
| Cache | 8 setores | 8 setores |
| Limite conservador de chamadas normais | 560 bytes | 424 bytes |
| Interrupção SPI HAL + frame básico de entrada | — | 104 + 32 bytes |
| Soma conservadora, incluindo a nova interrupção | 560 bytes | 560 bytes |

Essa comparação inclui o HAL SPI compilado, seus handlers indiretos de 8 bits e
o frame básico de exceção Cortex-M4. Não inclui callbacks da aplicação, folhas
externas não compiladas, outras interrupções ou contexto estendido de ponto
flutuante. É uma comparação estática; não comprova pico total de firmware abaixo
de 400 bytes no STM32. No XC16, a análise interna biblioteca + driver continua
em 342/338 bytes (enums normais/curtos) e o estado do driver em 50 bytes.

Os dois timestamps adicionais do port são exclusivos de AFATFS_DEBUG. A auditoria
dos objetos de produção confirma a ausência dos diagnósticos e dessa RAM.

## Validação

```powershell
./tests/run_sd_write_trace.ps1 -InterruptTransfers -OutputDirectory tests/build/spi-interrupt/async-final
./tests/stm32_spi_resources.ps1 -Production -CompileHalSpi -MatchLibraryFeatures -Before tests/build/spi-interrupt/before/diskio.c -BeforePort tests/build/spi-interrupt/before/stm32_spi_port.c -OutputDirectory tests/build/spi-interrupt/production/arm
python tests/spi_interrupt_resources.py
```

O teste do port usa o código HAL do exemplo com uma implementação HAL simulada
que só completa durante a interrupção. Verifica RX dummy, TX imutável, handle
preservado, callbacks, busy/erro, abort e reconfiguração. O teste do protocolo
atrasa as conclusões por vários polls e cobre CRC, falha no último byte de CRC,
CMD18/CMD25, troca para leitura/endereço não contíguo, barreiras de metadados,
CMD13 com erro, timeout, reset, SDSC, CSD inválido e cancelamento do CSD.

A integração executa o benchmark real e valida conteúdo, FATs espelhadas,
conclusão dos busy e `afatfs_canPowerOff()`. Mantém exatamente os contadores do
caminho síncrono: 21.518 setores lidos, 25.427 gravados e 66.603 comandos.
Os resultados ficam em `tests/build/spi-interrupt/`, incluindo
`production/arm/interrupt-comparison.json` e `async-final/io-comparison.json`.
O caminho síncrono também passou novamente em sua integração e nos testes SPI.

A compilação usa o SDK STM32 local, sem upload. A velocidade e a latência com HAL
por interrupção ainda precisam ser medidas no cartão físico.
