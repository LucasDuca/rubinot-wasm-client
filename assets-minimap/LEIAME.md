# Minimapa

Mapa explorado, versionado de proposito: e conhecimento do MUNDO, nao do
personagem, e vale para todos que jogam. Sem isto, quem clona comeca com o mapa
em branco e tem de reandar tudo.

| arquivo | o que e |
|---|---|
| `master.otmm` | o mestre compartilhado entre as portas -- **use este** |
| `minimap-base.otmm` | a base que vai dentro do pacote do client |

## Como usar

Copie o `master.otmm` para a pasta apontada por `MINIMAP_DIR` no proxy
(padrao `C:\dev\minimap-master\master.otmm`). No primeiro boot o client baixa e
funde com o que ja tiver.

A fusao e **tile a tile**: quem ja conhece o tile mantem o que tem, quem nao
conhece aceita o que vier. Nunca sobrescreve bloco inteiro, entao juntar dois
mapas nao apaga exploracao de ninguem.

## Como atualizar

Depois de explorar area nova, o client envia para o mestre a cada 30 s e no
fechamento. Para compartilhar, basta commitar o `master.otmm` atualizado:

```bash
cp <MINIMAP_DIR>/master.otmm assets-minimap/master.otmm
git add assets-minimap/master.otmm && git commit -m "minimapa: area nova"
```

Cresce devagar e comprime bem -- nao e preocupacao de tamanho.
