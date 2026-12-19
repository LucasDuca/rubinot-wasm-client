# Portar cyclopedia, bosstiary, forge e roda de habilidades

Levantamento de 17/08. Le isto antes de comecar: metade do caminho ja esta
resolvida e a outra metade tem um bloqueio unico e bem definido.

## A descoberta que muda o custo: existe FONTE, nao so bytecode

    /c/dev/rubinot-lua-clear       -> build de agosto, .lua = BYTECODE LuaJIT (inutil para ler)
    /c/dev/rubinot-lua-clear-may   -> build de 17/05,  .lua = CODIGO FONTE  <-- usar este

O de maio tem os modulos inteiros, legiveis:

| modulo | linhas Lua | bindings g_game que faltam |
|---|---|---|
| game_cyclopedia (inclui bestiary, charms, bosstiary, casas, mapa) | 8.445 | ~28 |
| game_wheel (Wheel of Destiny) | 8.783 | 5 |
| game_forge | 1.323 | 7 |

Total ~18.500 linhas de Lua. Nao precisa ser reescrito -- e portar.

## Opcodes de SERVIDOR: achados

`modules/game_protocol/protocol.lua` (na extracao de maio) traz a tabela:

    BestiaryData = 0xD5   BestiaryOverview = 0xD6   BestiaryMonsterData = 0xD7
    BestiaryCharmsData = 0xD8   BestiaryTracker = 0xD9   BestiaryTrackerTab = 0xB9
    CyclopediaCharacterInfo = 0xDA   Highscores = 0xB1   Inspection = 0x76
    TournamentLeaderBoard = 0xC5   LootContainer = 0xC0   PartyAnalyzer = 0x2B

Sao os MESMOS do Tibia 12 padrao, o que sugere que o resto do protocolo
tambem segue o padrao.

## O servidor SUPORTA forge e roda -- provado

`modules/gamelib/const.lua` do cliente oficial:

    ResourceForgeDust = 70   ResourceForgeSlivers = 71   ResourceForgeExaltedCore = 72
    ResourceWheelPoints = 80

Sao tipos do 0xEE (resource balance), que o nosso client JA parseia -- e o 0x50
(=80) inclusive ja esta na lista kU32Types de parseResourceBalance. Ou seja
esses recursos chegam aqui hoje. Nao e um recurso desligado no servidor.

## O BLOQUEIO: faltam os opcodes de ENVIO

Nosso `protocolcodes.h` nao tem NENHUM opcode de pedido para esses recursos --
nem poderia, porque sao adicoes do Tibia 12/13 e o OTCv8 base e 10.x. Conferido
todo o intervalo 0xD0-0xF0 dos ClientOpcodes.

Sem eles nada abre: cyclopedia, bestiary, forge e roda sao todos pedido-resposta.
E os valores nao estao no Lua -- ficam compilados no `rubinot_dx.exe`, porque no
cliente oficial esses envios sao `g_game.*` (C++), nao Lua.

## Tres caminhos, com o custo de cada um

1. **Referencia aberta.** Como os opcodes de servidor batem com o Tibia 12
   padrao, os de cliente provavelmente batem tambem. Pegar a tabela do
   opentibiabr/canary (publico) e conferir contra o servidor um a um. Barato,
   mas precisa de validacao: chutar opcode de envio manda lixo ao servidor.

2. **Captura ao vivo.** MITM no cliente oficial enquanto se usa cada recurso, e
   ler os bytes do pedido. O repo ja tem `mitm-oficial-tls.js`, usado para o
   login. Da o valor REAL, sem chute, mas exige o cliente oficial funcionando.

3. **Desmontar o `rubinot_dx.exe`.** Da a tabela completa de uma vez. E o
   caminho que o Lucas pediu para evitar.

## Ordem sugerida quando destravar

`forge` primeiro: 1.323 linhas e so 7 bindings, e serve de molde para o resto.
Depois `wheel` (5 bindings, mas UI grande). `cyclopedia` por ultimo: 28 bindings
e o maior alcance de protocolo.
