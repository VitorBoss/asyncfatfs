# Regressão após centralização de constantes

Fontes atuais congeladas e recompiladas; referência validada anterior às refatorações em write-window-cpu/final/normal/lib. A referência original anterior à ordenação é medida novamente para verificar os ganhos de 4096 bytes.

## Resultado funcional e persistência

- 7 suítes funcionais FAT/exFAT, 28 testes de alocação/cache e 22 suítes multibloco/consulta aprovados; os programas legados também foram compilados.
- Layouts x64/x86/PIC24, agrupamento de I/O e analisador de pilha aprovados.
- Cortes FAT32/LFN, exFAT com journal, interrupção da recuperação e API exFAT aprovados; verificações externas exigem saída limpa e código zero do fsck.
- 9 casos nativos Windows: FAT32/LFN e exFAT MBR/GPT, três configurações por campanha, com remontagem, dados conferidos e limpeza dos VHDs concluída.
- Interoperabilidade externa exFAT x64/x86 em MBR/GPT aprovada.

O teste antigo de cache pressupunha quatro setores. A falha foi reproduzida na referência com oito; o teste agora cria explicitamente uma única página reutilizável e verifica também o caso com espaço. A referência e a versão atual passam com esse ajuste; nenhum código da biblioteca foi alterado nesta campanha. As falhas iniciais de acesso à pasta temporária e do verificador externo foram resolvidas repetindo os mesmos testes com acesso autorizado. Tentativas iniciais e repetições constam no JSON.

## RAM, pilha e I/O

Cache oito em todas as 48 configurações PIC24. RAM estática igual em cada par; pilha interna máxima **396 bytes**, incluindo PCs internos e excluindo backend, aplicação e libc.

A matriz usa oito setores também nos perfis opcionais, cujo fixture comum original usava quatro. A referência foi recompilada com os mesmos oito setores; o máximo de 396 bytes é igual antes/depois. As datas FAT foram normalizadas somente nas cópias de benchmark/objetos, inclusive x86.

Código, dados e informações de desenrolamento de pilha idênticos à referência validada: três perfis x64 e padrão x86. Portanto os algoritmos que produziram os ganhos anteriores permanecem iguais.

192 pares de fases de I/O contra a referência validada e 64 contra a original mantêm exatamente leituras, escritas, metadados por FAT/diretório, polls, sessões/blocos multibloco e tempo virtual nas duas latências. Conteúdo, espelhos FAT e ordem de publicação auditados.

- x64: {"before": {"static_ram_bytes": 4872, "code_bytes": 46119}, "after": {"static_ram_bytes": 4872, "code_bytes": 46119}}
- x86: {"before": {"static_ram_bytes": 4760, "code_bytes": 34869}, "after": {"static_ram_bytes": 4760, "code_bytes": 34869}}

## CPU: pedidos de 4096 bytes

21 repetições alternadas, aquecimento e afinidade fixa, MSVC x64 /O2, sem compilações ou outras suítes concorrentes. 1 MiB por arquivo; CPU inclui aplicação, biblioteca e backend RAM. Não mede cartão SD físico ou PIC24. Delta negativo é redução de CPU; mediana das razões pareadas. As colunas Antes/Atual mostram medianas independentes: a razão delas pode divergir do delta pareado quando há dispersão.

| Ritmo | Cluster | Escritores | Antes ciclos/B | Atual ciclos/B | Delta vs validada | Delta vs original |
|---|---:|---:|---:|---:|---:|---:|
| serial | 512 | 1 | 3.758 | 3.833 | +0.04% | -1.20% |
| serial | 512 | 2 | 3.797 | 3.787 | +0.29% | -0.39% |
| serial | 4096 | 1 | 3.882 | 3.846 | -0.33% | -5.59% |
| serial | 4096 | 2 | 4.832 | 4.828 | -0.04% | -9.67% |
| interleaved | 512 | 1 | 3.896 | 3.873 | +0.31% | -6.91% |
| interleaved | 512 | 2 | 3.901 | 3.829 | -0.23% | -4.80% |
| interleaved | 4096 | 1 | 3.910 | 3.892 | -0.10% | -13.03% |
| interleaved | 4096 | 2 | 4.694 | 4.696 | +0.03% | -11.23% |

Todos os perfis, leituras, blocos de 257 bytes, amostras e quartis estão no JSON. Variações de CPU entre executáveis com código idêntico são variação de medição; não significam uma otimização adicional.

Evidências: tests/build/refactor-regression-20261123. Fontes e executáveis conferidos por hash. VHDs são imagens novas de teste; não foram usados volumes pessoais ou dispositivos físicos.
