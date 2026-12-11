# Benchmark SDIO / SDMMC DMA

Projeto PlatformIO independente para STM32, usando o AsyncFatFS deste repositório.
`SDIO.ino` inicia o benchmark; `backend/` contém o adaptador AsyncFatFSSDIO e
`native/` contém o driver SDIO/SDMMC. A política de cache fica em `../../lib`.
Os fontes foram incorporados da branch `sdio-library` de Arduino_Core_STM32.
Não é necessário manter um checkout externo desse projeto para compilar.

## Compilar e executar

Na raiz do repositório:

```powershell
pio run -d examples/SDIO -e f446
pio run -d examples/SDIO -e f446 -t upload
pio device monitor -d examples/SDIO -b 115200
```

O ambiente padrão usa STM32F446RE, barramento de quatro bits e clock solicitado
de 48 MHz. Os pinos em `benchmark_card.cpp` são D0=PC8, D1=PC9, D2=PC10,
D3=PC11, CMD=PD2, CLK=PC12 e detecção=PA8 (nível 1). Ajuste a detecção e os
pinos ao seu módulo antes de executar. O clock efetivo é impresso na inicialização.
O upload usa ST-Link. O benchmark cria/escreve seu arquivo de teste no cartão;
confira os parâmetros em `benchmark.cpp` antes de usar um cartão com dados.

Outros ambientes disponíveis: `f411`, `f407`, `f745`, `h562`, `f446_mmc` e
`h562_mmc`; confira pinos, clock e suporte da placa antes do upload.

## Tracing

A configuração padrão desliga `AFATFS_DEBUG` para medir vazão. Para diagnóstico:

```powershell
pio run -d examples/SDIO -e f446_debug
```

Toda coleta e impressão de tracing depende de `AFATFS_DEBUG`. Saídas imediatas
exigem também `AFATFS_DEBUG_VERBOSE`; os relatórios detalhados são exibidos após
a medição. O tracing aumenta o custo de execução. `f446_release` também está
disponível explicitamente. Nenhuma configuração modifica o arquivo de configuração
da biblioteca: o script gera a configuração em `.pio`.

Os buffers permanecem pertencentes ao DMA até a conclusão assíncrona. O backend
aceita lotes multissetoriais, sem cópia de payload, e preserva os tracing de
DCOUNT, DMA, DAT0 e interrupções quando debug está habilitado.

## STM32H562RGT6

O ambiente `h562` usa a definição local `boards/genericSTM32H562RG.json`,
para H562RGT6 (LQFP64, flash de 1 MiB), com a variante
`STM32H5xx/H562R(G-I)T` do framework Arduino. Não requer instalar um ID de
placa global no PlatformIO. `h562_mmc` herda essa mesma definição.

```powershell
pio run -d examples/SDIO -e h562
```

O ambiente requer um framework STM32duino que contenha essa variante.
A definição identifica o microcontrolador; confira os pinos e a configuração
de clock da sua placa física antes do upload.
