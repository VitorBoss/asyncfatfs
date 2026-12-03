# Diagnóstico detalhado por passe de leitura

Com AFATFS_DEBUG, a leitura imprime os mesmos grupos de diagnóstico da escrita,
sempre depois do resultado CSV de cada passe:

- `Max read latency:`: índice e offset da requisição com maior latência, zero-based.
- `Read SPI commands:`: tentativas/aceitações de CMD17, CMD18 e CMD12,
  paradas concluídas e erros de parada.
- `Read SPI blocks:`: blocos CMD18/CMD17 recebidos e confirmados,
  falhas de operação e erros de CRC.
- `Read SPI time:`: SPI, CRC, normalização, retorno a 8 bits, finalização,
  espera fora de SPI, bytes, IRQs, duração da janela e tempo residual.
- `Read card wait:`: espera pelo token e busy da parada CMD12, com
  tempo de parede, parcela SPI sobreposta e parcela fora de SPI.
- `Read CMD18 totals:` e `distribution:`: quantidade, aborts, mínimo,
  máximo e média de blocos confirmados por sessão, histograma e registros descartados.
- `Read CMD18 session:`: primeiro LBA, hint, blocos recebidos/confirmados,
  motivo da parada, resultado, carry, SPI/CRC, esperas e IRQs da sessão.

## Tempos

`spi_call_us` soma os tempos SPI observados. `read_payload_us` é a parcela de
recepção dos blocos; `control_spi_us` é a diferença. Em buffers assíncronos,
SPI mede o intervalo até o callback HAL, incluindo preparação, clocks e IRQs.
Em xchg_spi síncrono mede a chamada. Não é apenas CPU ou apenas clocks no fio.

`crc_cpu_us` mede CRC7 de comandos e CRC16 de dados. `normalize_us` mede a
normalização das palavras recebidas, e `restore_8bit_us`, o retorno a 8 bits.
`finalize_cpu_us` contém ambas as parcelas e o restante do caminho de conclusão
no poll; não se deve somar novamente normalize e restore ao total.

`wait_non_spi_us` é a soma das esperas por token/parada menos o SPI sobreposto.
Inclui intervalos entre polls, portanto não representa exclusivamente o cartão.
`other_us` é o residual de elapsed menos SPI, CRC, finalização e espera fora de
SPI, limitado a zero caso haja sobreposição na borda da janela. Pode incluir
filesystem, validação do conteúdo, instrumentação e trabalho entre polls.

Os intervalos usam micros() e incluem instrumentação e possíveis preempções.
Os contadores de finalização são cumulativos no port; cada passe captura sua
própria diferença. Nenhuma medição ou impressão adicional existe em produção.

## Blocos, sessões e janela

Recebido significa que o payload chegou ao estágio de conferência do CRC.
Confirmado significa que a operação foi liberada com sucesso. No último bloco
CMD18 isso ocorre depois de CMD12 e seu busy, não apenas após o CRC. Uma falha
CRC não é contada novamente quando o callback de falha é entregue após a parada.
Erros de parada abrangem rejeição de CMD12, erro de I/O ou timeout ao encerrá-lo.

Motivos: hint_exhausted, explicit, write_switch, noncontiguous, crc_error,
io_error e reset. O resultado distingue stopped_ok, crc_error, stop_error e
aborted. CMD17 é agregado, assim como CMD24 no diagnóstico de escrita.

A janela começa após rewind e termina após a checagem de tamanho, antes de
imprimir. Inclui a primeira requisição mesmo quando a primeira amostra de
latência é ignorada. O cronômetro CSV mantém seu cálculo anterior e pode terminar
antes do trabalho pendente dessa checagem de tamanho.

O diagnóstico não força parada, flush ou drenagem de prefetch. Uma sessão que
atravessa a borda aparece com carried=1 ou como sessão ainda aberta. SPI de uma
transferência concluída na janela pode começar antes dela. Um comando iniciado
antes da captura pode ser aceito dentro dela, sem uma tentativa correspondente
na janela. Um bloco cujo CRC foi conferido antes da janela pode ser confirmado
dentro dela: recebido e confirmado podem diferir na borda. O hint de uma sessão
carregada reflete o restante observado, e o motivo pode ser none se a decisão
de parada ocorreu antes da captura.

`spi_bytes` conta bytes lógicos dos calls concluídos, incluindo dados/metadados
e controle. Elementos HAL de 16 bits contam como dois bytes. `spi_irq_count`
é a diferença do contador existente de SPI2_IRQHandler; não inclui SysTick/USB.
Ports sem SPI por interrupção reportam zero. Cada linha de sessão possui sua
própria diferença de IRQs, inclusive no caso de comando carregado entre janelas.

## Limites e implementação

`sdcard_read_trace.h` e `diskio_read_trace.inc` mantêm o trace separado do de
escrita, que permanece congelado durante os passes de leitura. O limite padrão
é 512 registros, configurável por SDCARD_READ_TRACE_SESSION_CAPACITY. Totais,
histograma e dropped_sessions continuam sendo atualizados após atingir o limite.
A captura é reiniciada por passe; end congela a saída sem avançar I/O.

O formato e a impressão ficam em benchmark_trace.inc. Não há Serial dentro
dos hooks, do poll ou da IRQ. Os contadores SPI/CRC compartilham os hooks já
existentes. A contagem de IRQ reutiliza o contador do port, sem adicionar
trabalho ao atendimento por elemento. Na compilação ARM de debug, o estudo
leitura ocupa 20.820 bytes com o limite padrão, mais 12 bytes de finalização
no port. Isso tudo fica atrás de AFATFS_DEBUG.

## Verificação

Os testes cobrem reset/freeze por passe, rollover, escrita congelada, contadores
CMD17/18/12, CRC vs falha de parada, timeout, motivos explícito/troca de operação/
endereço/reset, sessões e comandos carregados e limite de linhas com histograma
completo. A integração confere o agrupamento depois do CSV, contagens de blocos,
esperas, soma dos tempos e registros retidos/descartados.

I/O da fixture inalterado: 21.518 setores lidos, 25.427 gravados e 66.603 comandos.
As versões síncrona e por interrupção passaram. A compilação ARM com/sem debug
e a auditoria de objetos verificam a ausência dos símbolos, dados e mensagens
em produção. Os frames individuais de driver, port, benchmark e ponte permanecem
idênticos em produção.

RAM de produção: biblioteca/cache 9.648 bytes, incluindo oito setores, driver
56 bytes e SPIClass/workspace 140 bytes. Limite estático conhecido: 424 bytes
foreground + 104 IRQ HAL + 32 de frame básico = 560, inalterado. As exclusões de
callbacks externos, outras interrupções e contexto estendido de ponto flutuante
continuam válidas; não é medição física do firmware inteiro. A diferença antiga
de 32 bytes da migração SPIClass permanece, sem aumento nesta instrumentação.

Artefatos em `tests/build/read-detail/`: `async/io-comparison.json`,
`guard-audit.json`, `production/arm/interrupt-comparison.json`,
`production/arm/production-frames.json` e os logs de teste síncrono/assíncrono.
