# Menos trabalho por palavra no RX dummy de 16 bits

O handler intermediário continua drenando DR antes do próximo TX dummy e
atualizando RX a cada palavra. Como TXE está mascarado e esse handler não
chama HAL, o contador TX não é consumido nesse intervalo: passa a ser
restaurado uma vez, junto do ponteiro TX, antes de instalar o RX final HAL.
Assim, HAL continua recebendo TxXferCount zero antes de fechar o último RX.
Abort e erros continuam nos caminhos anteriores; a captura debug deriva o
restante TX do RX enquanto o handler customizado é dono da transferência.

O SDK HAL local foi revisado: o dispatcher/erro não usa o contador TX nesse
intervalo. Nenhuma estrutura HAL, estado de protocolo ou buffer foi ampliado.
O caminho curto/desalinhado e full duplex explícito permanece igual.

Verificação em `tests/build/spi-rx-bookkeeping/`:

- ARM Cortex-M4, SDK STM32F446RE: caminho comum RX intermediário passou de
  19 para 15 instruções na desmontagem (contando do acesso DR ao branch de
  continuação). Por setor, 254 stores do contador TX foram eliminados.
  Handlers/dispatcher continuam sem frame e sem chamadas por palavra.
- Modelo do port real: 257 IRQs por setor, duas passagens HAL; uma palavra em
  voo mesmo com IRQs atrasadas; ordem dos bytes e ponteiros/contadores finais
  corretos, inclusive CSD, tamanhos pares variados e fallback desalinhado.
  RXNEIE desabilitado não consome dados; OVR/MODF/FRE e abort passaram.
  O diagnóstico de erro foi verificado após vários RX intermediários, quando
  o contador TX HAL já não representa o restante; o valor reportado é derivado.
- Regressão e integração com CRC opcional 0/1 passaram: persistência,
  CMD18/CMD25, callbacks, arbitragem e I/O preservados (21.518 leituras,
  25.427 escritas, 66.603 comandos).
- RAM inalterada: driver 56 bytes, port/core SPI 140, biblioteca/cache 9.648;
  cache de oito setores. Limite conservador combinado de pilha permanece
  560 bytes em produção e 612 em debug, incluindo IRQ e frame de exceção.

Não houve upload nem medição de KB/s na placa. A redução de instruções/stores
está confirmada na compilação real; o ganho de velocidade precisa ser medido.
