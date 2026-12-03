# Transições imediatas da leitura

A máquina de estados mantém sua estrutura e o processamento assíncrono, mas
encadeia transições que não exigem uma espera adicional:

- Após aceitar CMD17/CMD18, verifica um token no mesmo poll.
- Ao receber o token válido, submete imediatamente o RX assíncrono de 512 bytes.
- Após o último trecho de CRC/normalização, lê os dois bytes CRC do cartão e
  valida o setor no mesmo poll, sem um poll dedicado ao segundo byte.
- Após aceitar CMD12, verifica o primeiro byte busy no mesmo poll.

Os saltos são acíclicos e limitados a essas transições. Não existe laço de
espera por token, busy ou IRQ: token ausente, cartão ocupado ou transferência
pendente devolvem o controle ao chamador. Cada poll continua processando no
máximo 256 bytes de CRC/normalização, mesmo quando recebe o resultado do SPI
nesse poll. A inicialização conserva seu caminho de CSD anterior.

O callback só ocorre após validar ambos os bytes CRC e, no último bloco CMD18,
após CMD12/busy. Ele pode ocorrer agora no próprio poll do segundo trecho CRC
de um CMD17; antes havia um poll extra para o segundo byte CRC no fio. Nenhuma
transição é encadeada depois do callback, preservando operações que o callback
possa iniciar. Release clocks de CS alto, timeouts e erros conservam os caminhos
anteriores. Escrita, CMD25, proteção contra overrun e atendimento IRQ não mudam.

Não há contador de orçamento, campo, buffer ou estado estático novo. O limite
de trabalho resulta dos caminhos acíclicos e de um único trecho CRC por poll.

## Verificação

Artefatos em `tests/build/read-poll-chain/`:

- Modelo de RX com conclusão atrasada: um bloco intermediário CMD18 requer
  seis polls, contra oito decorrentes da sequência anterior da mesma fixture.
  Confere submissão após token, conclusão após os dois bytes CRC e encerramento
  final por CMD12. O primeiro bloco requer 12 polls e o último 25 nessa fixture,
  incluindo comando e busy; esses números não são latências de hardware.
- Ausência de token: cada chamada retorna sem submeter RX, não há callback
  antecipado e o timeout ainda entrega a falha.
- Permanecem testes de CRC por metades, bytes brutos/normalizados, retenção do
  buffer, falhas CRC/stop/SPI, atrasos, reset, SDSC e barreiras de persistência.
- Integração real benchmark/filesystem mantém 21.518 setores lidos, 25.427
  gravados e 66.603 comandos; 3.908 CMD18/CMD12, 977 CMD25 e 4.884 CMD24.
- Compilações STM32 reais DEBUG/produção e auditoria de diagnósticos.
- RAM de produção igual: driver 56 bytes, port/SPIClass 140 e biblioteca/cache
  9.648; oito setores de cache. Limite conservador conhecido de pilha igual:
  foreground 424 + IRQ 104 + frame básico de exceção 32 = 560 bytes. O frame
  local de sdcardSpi_poll continua em 24 bytes. Valem as exclusões documentadas
  em SPI_RX_WORDS.md.

O ganho em KB/s depende de medição na placa; o teste conta chamadas do modelo,
não estima a duração real dos intervalos entre polls.
