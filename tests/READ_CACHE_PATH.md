# Caminho de leitura do cache e cópias do filesystem

O caminho rápido de afatfs_cacheSector atende READ e READ|RETAIN quando a
página já existe. IN_SYNC, DIRTY e WRITING continuam legíveis, com a mesma
contagem de retenção e atualização de LRU. READING retorna IN_PROGRESS sem
expor o buffer, incrementar a retenção ou executar outra busca no alocador.
O acesso a páginas vazias, misses, recuperação de mirrors, escrita e alocação
mantém o caminho anterior. As verificações de limite físico permanecem.

Antes, o lookup rápido de READ descartava uma correspondência READING e o
alocador precisava procurá-la novamente. READ|RETAIN passava pelo alocador
mesmo em hits. A mudança evita essas buscas/caminhos redundantes sem criar
índice auxiliar, hint, descriptor ou estado adicional por arquivo.

afatfs_fread expõe a cópia de setor completo com tamanho constante de 512 bytes
também nos builds multissetoriais. No exFAT copia apenas o prefixo inicializado
por validDataLength e zera o sufixo diretamente. Antes copiava também o sufixo
do cartão para sobrescrevê-lo com zeros. Leituras parciais, EOF, seek e a retenção
da página continuam com as mesmas regras.

A cópia cache→usuário necessária à API fread permanece: a biblioteca não retém
o ponteiro do usuário entre chamadas. Não há novo buffer nem nova API; CRC,
normalização e publicação de páginas continuam sob responsabilidade do backend.
CMD18/CMD25, cache de oito setores e persistência não foram alterados.

## Verificação

Artefatos em `tests/build/read-cache-path/`:

- Integração SPI/benchmark/filesystem assíncrona: CRC, overrun, CMD18/CMD25,
  falhas, timeout, reset, SDSC e barreiras. I/O igual: 21.518 setores lidos,
  25.427 gravados e 66.603 comandos; 3.908 CMD18/CMD12, 977 CMD25 e 4.884 CMD24.
- Dez perfis multiread passaram: fat_legacy, fat_only, fat_lfn, exfat_only,
  exfat_freefile, lfn_exfat, focused, backend, integration e deferred_directory.
- O caso default do runner está incompatível com a configuração atual: usa
  TEST_FAT_ONLY e exige rejeição de GPT/exFAT, mas o default da biblioteca
  habilita exFAT. Falha igual na referência anterior, em test_exfat.c:2877.
  O runner foi preservado; essa falha não foi contada como teste aprovado.
- `run_read_cache_path.ps1`: cache de oito setores, journal desligado/ligado,
  hits com retenção, estados legíveis/em leitura, LRU, locks e liberação;
  cópias completas/parciais, VDL 0/1/257/499/500/700, offsets e pedidos de vários
  tamanhos, EOF e canários de buffer. Todos passaram.
- CPU host: cinco rodadas pareadas, 16 passes de leitura, blocos de 257/4096
  bytes e um/dois arquivos. Todos os contadores de I/O, sessões e polls iguais.
  As medianas de tempo de leitura caíram 1,03%, 2,52%, 1,91% e 0,23%,
  respectivamente. São medições de CPU host; a menor diferença pode ser ruído
  e não representa estimativa do ganho na placa. Escritas não regrediram nas
  medianas medidas. Detalhes em cpu-comparison.json.
- Compilações STM32 DEBUG/produção: RAM igual (driver 56, port/SPIClass 140,
  biblioteca/cache 9.648 bytes); limite conservador conhecido de pilha igual,
  424 foreground + 104 IRQ + 32 frame básico = 560 bytes, com as exclusões de
  SPI_RX_WORDS.md.
- XC16 normal/short: seções estáticas iguais à referência; limite interno da
  biblioteca 284/280 bytes, e biblioteca + driver 342/338 bytes. Não inclui
  hooks externos, libc, callbacks indiretos e interrupções, conforme os scripts.

Nenhum estudo novo foi incluído no firmware de produção. O ganho em KB/s deve
ser medido no hardware com o mesmo benchmark sem AFATFS_DEBUG.
