# Opcodes de envio extraidos do rubinot_dx.exe (17/05)

Extraidos por analise estatica, sem depurador. Metodo reproduzivel abaixo.

## Como foram obtidos

1. Cada funcao exposta ao Lua e registrada com o nome em string, entao a string
   `"sendForgeFusion"` existe no `.rdata`. Achar o offset e converter para VA.
2. Varrer o `.text` por `lea r64, [rip+disp32]` (bytes `48|4C 8D 05|0D|15|...`)
   e calcular `rip + 7 + disp`. Onde bater com a VA da string, esta a chamada de
   registro do binding.
3. Ao redor dessa chamada ha outro `lea` apontando para dentro do `.text`: e o
   ponteiro da funcao C++.
4. Desmontar essa funcao. O `addU8` esta INLINE e sempre com a mesma forma:

        mov byte ptr [rdx + rcx + 0x64], <imm>   <- byte escrito no buffer
        inc dword ptr [rcx + 0x5c]               <- avanca escrita
        inc dword ptr [rcx + 0x60]               <- avanca tamanho

   Os primeiros imediatos sao o opcode e, quando existe, a sub-acao. Onde
   aparece registrador em vez de imediato, e parametro da funcao.

Script pronto: veja o final deste arquivo.

## Tabela

| funcao | opcode | sub | observacao |
|---|---|---|---|
| **FORGE** | | | |
| sendForgeFusion | `0xBF` | `0x00` | +2 parametros |
| sendForgeTransfer | `0xBF` | `0x01` | +2 parametros |
| requestForgeHistory | `0xC0` | -- | sem payload |
| **RODA (Wheel of Destiny)** | | | |
| sendOpenDestinyWheel | `0x61` | -- | sem payload |
| sendApplyWheelPoints | `0x62` | -- | +5 parametros |
| sendGemAtelierAction | `0xE7` | -- | +1 parametro |
| **CYCLOPEDIA / BESTIARY / CHARMS** | | | |
| openCyclopedia | `0xE1` | -- | sem payload |
| requestCyclopediaData | `0xE5` | -- | +1 parametro |
| bestiaryOverview | `0xE2` | -- | +1 parametro |
| bestiarySearch | `0xE2` | `0x01` | +1 parametro |
| bestiaryMonsterData | `0xE3` | -- | |
| charmUnlock | `0xE4` | `0x00` | +1 parametro |
| charmSelect | `0xE4` | `0x01` | +1 parametro |
| charmRemove | `0xE4` | `0x02` | +1 parametro |
| resetAllCharm | `0xE4` | `0x03` | |
| **BOSSTIARY** | | | |
| openBosstiaryWindow | `0xAE` | -- | sem payload |
| openBosstiarySlots | `0xAF` | -- | sem payload |
| sendBosstiarySlotAction | `0xB0` | -- | +1 parametro |
| **OUTROS** | | | |
| requestResource | `0xED` | -- | +1 parametro |
| sendMonsterTracker | `0x2A` | -- | +1 parametro |
| sendInspectionObject | `0xCD` | -- | +2 parametros |
| sendHouseAction | `0xAD` | -- | +1 parametro |
| doDonateMap | `0xDB` | `0x01` | |
| updateCharacterTitle | `0x81` | `0x0E` | +1 parametro |

Nao resolvidas (a funcao nao escreve imediato direto; provavelmente monta
lista antes): `sendAutoAimList`, `sendUpdateAutoAimList`, `sendPartyLootPrice`.

## Confere com o lado servidor

Os opcodes de SERVIDOR ja eram conhecidos pelo `protocol.lua` da extracao de
maio: bestiary `0xD5`-`0xD9`, charms `0xD8`, cyclopedia `0xDA`, highscores
`0xB1`. Junto com esta tabela, os dois lados de cyclopedia, bestiary, charms,
bosstiary, forge e roda estao mapeados.

## Enderecos das funcoes (build de 17/05, base 0x140000000)

```
sendForgeFusion         0x140341800     openCyclopedia          0x1403433b0
sendForgeTransfer       0x140341a50     requestCyclopediaData   0x140344710
requestForgeHistory     0x1403416e0     bestiaryOverview        0x1403434d0
sendOpenDestinyWheel    0x140345ed0     bestiarySearch          0x1403436b0
sendApplyWheelPoints    0x140346010     bestiaryMonsterData     0x140344020
sendGemAtelierAction    0x140346a30     charmSelect             0x1403438e0
openBosstiaryWindow     0x14033e440     charmUnlock             0x140343cc0
openBosstiarySlots      0x14033e560     charmRemove             0x140343ae0
sendBosstiarySlotAction 0x14033e680     resetAllCharm           0x140343ea0
requestResource         0x14033e160     sendInspectionObject    0x140344520
```

Para outro build, rode o script de novo: os nomes das strings nao mudam.

## Aviso

A tabela e do build de 17/05, que e o par do Lua-fonte em
`/c/dev/rubinot-lua-clear-may`. O servidor hoje roda build 4046 (11/08). Os
opcodes normalmente nao mudam entre builds, mas **confirme cada um** antes de
confiar: mandar opcode errado e mandar lixo ao servidor. O jeito barato de
confirmar e enviar e ver se vem resposta coerente, um de cada vez.
