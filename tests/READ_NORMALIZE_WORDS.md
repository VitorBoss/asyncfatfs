# Normalização de dois pares por palavra

No caminho sem CRC e no diagnóstico de normalização separado, um buffer
alinhado em quatro bytes passa a ser processado por palavras de 32 bits:
uma leitura, troca dos bytes de cada metade e uma escrita por quatro bytes.
No ARMv6+ GCC, `REV16` é selecionado explicitamente, pois o compilador local
não reconhece a expressão portátil de máscaras/shifts como essa instrução.
XC16 e host usam a expressão portátil, válida nas duas ordens de bytes.

`memcpy` mantém as regras de aliasing, e a verificação de alinhamento impede
introduzir acessos word desalinhados. O laço anterior trata buffers com
alinhamento de dois bytes e eventual par final. RX de bytes desalinhados
continua sem normalização, como antes. Produção com CRC mantém o laço fundido
anterior; apenas debug usa passagens separadas para medir os dois custos.

O limite continua em 256 bytes por poll. O segundo trecho de um setor ainda
não é normalizado no primeiro poll, e o callback espera o setor completo e
a validação CRC quando habilitada. Nenhum handler SPI ou estado foi alterado.

Validação em `tests/build/read-normalize-words/`:

- Regressão com CRC 0/1 passou. Novo teste usa alinhamentos 0/1/2/3, dados
  não uniformes, canários, verifica os primeiros 256 bytes após um poll de
  processamento e que o restante continua na representação original até
  o próximo. Ordem final, CRC opcional e callbacks preservados.
- Integração: mesmos 21.518 setores lidos, 25.427 escritos e 66.603 comandos;
  sessões CMD18/CMD25, falhas e persistência passaram.
- SDK STM32F446RE: disassembly confirma `LDR / REV16 / STR` por quatro bytes
  no laço rápido, sem chamada de memcpy. Frame `sdcard_asyncData` permanece
  40 bytes. RAM e cache de oito setores inalterados. Limite combinado de
  pilha permanece 560 em produção e 612 em debug, incluindo IRQ/exceção.
- XC16 C99 nos modos CRC 0/1 e enums normais/curtos: RAM driver/ponte 52
  bytes, limite interno biblioteca/driver 284/280 bytes, sem aumento.

Não houve upload nem medição de velocidade ou normalize_us no cartão físico.
