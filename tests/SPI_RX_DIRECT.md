# Atendimento RX de palavras sem chamadas intermediárias

O RX dummy alinhado e de comprimento par usa um handler dedicado de 16 bits,
selecionado ao iniciar a transferência. Cada RX intermediário lê DR com acesso
volatile de meia palavra, armazena os dados e atualiza os ponteiros e contadores
do handle HAL. Só depois escreve 0xFFFF em DR para iniciar a próxima palavra.
Não há espera ocupada nem mais de uma palavra em trânsito. Atrasar a IRQ não
permite que outro elemento sobrescreva o RX ainda não consumido.

Isso elimina as chamadas indiretas aos handlers genéricos RX/TX por palavra,
as verificações de encerramento nesses handlers e a leitura do buffer dummy
para TX. Não há teste de largura em cada RX: a seleção ocorre uma vez por
transferência. O número de IRQs permanece igual; o custo de cada IRQ diminui.

HAL_SPI_TransmitReceive_IT continua iniciando a operação. A primeira transmissão,
o dispatcher de erros e o último RX continuam usando o HAL original. Antes de
enviar a última palavra, o handler restaura RxISR; o fechamento e o callback
mantêm seu caminho anterior. O retorno ao poll, normalização da ordem dos bytes,
restauração para 8 bits e CRC de software permanecem iguais. O hardware CRC
do SPI não é usado. RX de 8 bits, TX explícito, CMD18/CMD25, CS e barreiras de
persistência conservam seus caminhos anteriores. xchg_spi continua síncrono.

## Verificação

Artefatos: `tests/build/spi-rx-dispatch/`.

- Modelo HAL: 129 IRQs por trecho de 256 bytes, como antes; chamadas aos
  handlers genéricos RX/TX caem de 256 para duas (primeiro TX e último RX).
  Confere dados não uniformes, ponteiros e contadores finais, atrasos de IRQ,
  overrun, abort, erros, restauração de largura, alinhamento e tamanhos curtos.
- Regressão assíncrona e integração do benchmark/filesystem: CRC, CMD18/CMD25,
  barreiras, erros, timeout, reset e SDSC. Fixture preservada: 21.518 setores
  lidos, 25.427 gravados e 66.603 comandos; 3.908 CMD18/CMD12, 977 CMD25 e
  4.884 CMD24.
- Compilação STM32 com SDK real, em produção e DEBUG. Auditoria confirma
  diagnóstico ausente em produção e oito setores de cache.
- RAM de produção igual: driver 56 bytes, port/SPIClass 140 bytes e biblioteca
  9.648 bytes. Nenhum campo ou buffer foi adicionado.
- Limite conservador de pilha conhecido igual: foreground 424 + IRQ 104 +
  frame básico de exceção 32 = 560 bytes. Valem as exclusões documentadas em
  SPI_RX_WORDS.md; não representa medição física do firmware inteiro.

O teste de recursos inclui explicitamente o novo handler na chamada indireta
do dispatcher HAL e confirma que ele não chama outras funções no ARM gerado.
O ganho de velocidade deve ser medido na placa; os testes não estimam KB/s.
