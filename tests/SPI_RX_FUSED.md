# Normalização e CRC em uma passagem

O RX de setor continua com uma operação assíncrona de 512 bytes. O port restaura
o SPI para 8 bits ao concluir, mas permite ao driver receber as palavras na
ordem bruta de DR. O driver lê cada par de bytes uma vez, grava a ordem correta
na mesma página e calcula CRC16 na ordem do fio. Cada poll processa no máximo
256 bytes, incluindo normalização e CRC. A segunda metade permanece bruta até
o poll seguinte; a página continua retida e não é publicada nesse intervalo.

O campo normalizeWithCrc ocupa um bit livre no byte de flags existente do
workspace. O estado de payload solicita esse modo antes de iniciar o RX;
o port confirma apenas quando realmente usa palavras de 16 bits. Comprimentos
ímpares, buffers desalinhados e TX explícito desativam o modo e mantêm o caminho
de bytes. A entrada em um estado e o abort limpam o pedido. Não há novo buffer,
tabela CRC, alocação ou byte de RAM estática.

CSD e demais transferências não solicitam a fusão e continuam normalizadas
pelo port. Escrita conserva o cálculo CRC anterior. Erros na restauração de
8 bits continuam impedindo qualquer processamento/publicação bem-sucedidos.
CRC no fio, validação final, CMD18/CMD25, CS, callback, persistência e proteção
contra overrun não mudam. O atendimento IRQ permanece igual.

## Tempos do diagnóstico

Nos setores recebidos em palavras, crc_cpu_us passa a incluir a passagem
combinada de normalização e CRC. normalize_us mede somente normalizações
separadas no port, portanto pode ser zero no passe de leitura. Não se deve
interpretar essa migração como remoção da validação CRC nem comparar apenas
crc_cpu_us entre versões. Compare a soma CRC + finalização, sem somar de novo
normalize_us e restore_8bit_us, já incluídos na finalização. Não há impressão
durante o processamento.

## Verificação

Artefatos em `tests/build/spi-rx-fused/`:

- Modelo HAL confere RX bruto de palavras, restauração prévia para 8 bits,
  ausência da passagem separada, fallback ímpar/desalinhado, abort e falha
  na restauração. Mantém os testes de overrun, erros, atrasos e fechamento HAL.
- Modelo do protocolo emula a ordem de DR. Um setor não uniforme confere a
  primeira metade normalizada e a segunda ainda bruta após um poll, os CRCs
  parciais exatos e a normalização completa no poll seguinte. O buffer não é
  liberado antes da validação final. Corrupção CRC continua sendo rejeitada.
- Regressão assíncrona e integração benchmark/filesystem mantêm CRC,
  CMD18/CMD25, barreiras de persistência, erros, timeout, reset e SDSC.
  I/O igual: 21.518 setores lidos, 25.427 gravados, 66.603 comandos;
  3.908 CMD18/CMD12, 977 CMD25 e 4.884 CMD24.
- Compilações STM32 reais DEBUG/produção e auditoria dos diagnósticos.
- RAM de produção igual: workspace/SPIClass 140 bytes, driver 56 e
  biblioteca/cache 9.648; oito setores. Limite conservador conhecido de pilha
  igual: foreground 424 + IRQ 104 + frame básico de exceção 32 = 560 bytes,
  com as exclusões documentadas em SPI_RX_WORDS.md.

O desempenho deve ser medido na placa. A referência de recursos preserva os
headers e os includes anteriores junto aos fontes para comparar ambos os ABIs.
