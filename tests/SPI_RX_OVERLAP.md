# Sobreposição do RX dummy com a atualização do handle

O handler de palavras inicia o próximo TX 0xFFFF imediatamente depois de ler
DR, antes de armazenar os bytes recebidos e atualizar o handle. O tempo no
fio da próxima palavra pode assim sobrepor esse processamento. Antes, todo
esse trabalho separava a leitura de DR do envio da próxima palavra.

Permanece no máximo uma palavra em trânsito: primeiro o RX anterior é
consumido, depois um único sucessor é transmitido. A interrupção SPI não
preempta a si mesma; se RXNE surgir antes de terminar a atualização do handle,
o próximo atendimento aguarda a saída do atual. Atrasos de outras interrupções
não iniciam outro TX. Não há polling ou espera ocupada dentro da IRQ.

TxXferCount é derivado do RX restante, evitando a leitura de outro contador
volatile. O ponteiro TX dummy não é lido pelo caminho intermediário e passa
a ser reconstruído uma única vez antes do último RX. Ele fica na posição do
primeiro TX durante os RX intermediários; os contadores continuam corretos
ao retornar da IRQ, inclusive para o diagnóstico de erros. O último RX recebe
ponteiros e contadores finais corretos para fechar pelo HAL original.

Uma barreira apenas de compilação depois da escrita em DR mantém os acessos
ao buffer após o lançamento. Ela não emite instruções nem espera pelo SPI e
evita que o compilador retenha um endereço de buffer em registrador salvo.
Com a ordem dos contadores usada aqui, o SDK gera frame zero no handler e na
IRQ, como na versão anterior. O dispatcher, flags de erro, RX mascarado, TX
explícito e caminho de 8 bits conservam seu tratamento anterior.

CRC de software, normalização de bytes, restauração de largura, CMD18/CMD25,
CS, callbacks assíncronos, poll e barreiras de persistência não foram alterados.
Não há novos campos, buffers, DMA ou dados estáticos.

## Verificação

Artefatos em `tests/build/spi-rx-overlap/`:

- Modelo HAL exige o lançamento antes da atualização de ponteiro/contador e
  simula RXNE do sucessor chegando imediatamente, ainda dentro do atendimento
  atual. Confere no máximo uma palavra pendente, relação TX/RX dos contadores,
  ordem dos bytes, ponteiros finais, atrasos, abort, erros, RX mascarado,
  alinhamento, tamanhos curtos e retorno para controles de 8 bits.
- Permanecem 129 IRQs e dois despachos HAL por trecho de 256 bytes.
- Regressão assíncrona e benchmark/filesystem preservam CRC, CMD18/CMD25,
  barreiras, erros, timeout, reset e SDSC. I/O da fixture igual: 21.518 setores
  lidos, 25.427 gravados e 66.603 comandos; 3.908 CMD18/CMD12, 977 CMD25 e
  4.884 CMD24.
- STM32 compilado com o SDK real em DEBUG e produção. Auditoria confirma
  ausência dos estudos de diagnóstico na produção.
- RAM de produção igual: driver 56 bytes, port/SPIClass 140 e biblioteca/cache
  9.648. Cache de oito setores, sem nova alocação.
- Limite conservador conhecido de pilha igual: foreground 424 + IRQ 104 +
  frame básico de exceção 32 = 560 bytes. Valem as exclusões de callbacks
  externos, outras IRQs e contexto estendido de FPU de SPI_RX_WORDS.md.

O ARM gerado confirma leitura de DR seguida pelo lançamento do sucessor antes
do armazenamento no buffer. A auditoria mantém a exigência de nenhuma chamada
ou frame no IRQ de produção, com fallback por tail branch ao HAL.
O ganho em KB/s depende de medição na placa; não foi estimado pelo modelo.
