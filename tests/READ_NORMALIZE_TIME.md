# Tempo de normalização em diskio.c

Com `AFATFS_DEBUG`, cada trecho de normalização limitado a 256 bytes em
`sdcard_asyncData` é cronometrado. O tempo entra nos campos existentes
`normalizeUs` e `finalizeUs`, sem estado adicional. No fim do passe somam-se
os deltas do port, em vez de sobrescrever os totais acumulados pelo driver.

`normalize_us` inclui a conversão no driver e no port; `finalize_cpu_us`
inclui essa normalização e o fechamento/restauração do port. A fórmula
existente de `other_us` desconta finalize uma única vez, portanto não é
necessário subtrair normalize separadamente e duplicar o desconto.

Com CRC habilitado, somente debug separa as passagens de normalização e CRC
para cronometrá-las independentemente. Produção mantém o laço fundido e o
limite de trabalho por poll. Sem CRC, a normalização continua sendo medida,
e `crc_cpu_us` permanece zero. Nenhuma impressão foi adicionada ao poll.

Verificação em `tests/build/read-normalize-time/`:

- Regressão e integração nos modos CRC 0/1 passaram. A simulação avança o
  relógio durante as regiões CPU para verificar normalize positivo, inclusão
  em finalize, fechamento da soma de tempos, reset/congelamento de contadores
  e ausência de impressão durante a medição.
- I/O nos dois modos permaneceu em 21.518 leituras, 25.427 escritas e 66.603
  comandos. CRC habilitado continua detectando os erros injetados.
- Compilações STM32F446RE debug/produção aprovadas. Auditoria confirmou ausência
  do estudo em produção, RAM do driver/port/biblioteca inalterada e cache de oito
  setores. Estimativa conservadora de pilha combinada permanece 560 bytes.
- Binários extraídos dos objetos C de produção antes/depois são idênticos
  (SHA256 `842a5cc4542dba6201553180d42600885832e1b8bb411937a1f5b5baf648818e`).

Não houve medição no cartão físico. Os tempos debug com CRC habilitado incluem
o custo de duas passagens e não representam o caminho fundido de produção.
