# cellenium-hybrid — RubinOT WASM overlay

Asset overlay for **RubinOT**. This folder holds **only the files that differ**
from the otcv8-dev repo root — it is NOT a full standalone asset tree like
`netunia-hybrid/` or `miracle-hybrid/`.

## Regiões

RubinOT roda duas infraestruturas independentes (contas **não** são
compartilhadas entre elas):

| Região | Login endpoint | Mundos | Endereço do mundo na resposta |
|--------|----------------|--------|-------------------------------|
| Global/EU | `https://login.rubinot.net/login` | Cellenium, Neutral | IP real (`109.61.94.18:7172/7182`) |
| BRA | `https://loginex.rubinot.com.br/login-client` | Elysian, Grimoria I–IV, Serenian, … (19 mundos) | **IP virtual** `1.2.3.X` |

O endpoint BR é o que o client oficial usa (`bin/config.otml`:
`host: https://loginex.rubinot.com.br/login-client`, `server: BRA`).
Ambos falam o mesmo formato JSON Tibia-12 (`playdata`/`session`), então
`onTibia12HTTPResult()` do OTCv8 serve os dois sem alteração.

### ⚠ Mundos BR não são alcançáveis por TCP direto

O login BR autentica normal e devolve os personagens, mas o endereço de cada
mundo vem como `1.2.3.X` (X = id da máquina; a porta 7172/7182/7192 é o slot do
mundo naquela máquina). Esse IP **não existe na internet** — quem o traduz é o
**ExitLag SDK** que o client oficial carrega
(`bin/exitlag-sdk/lib/x86_64/exitlaghook.dll`, símbolos `exitlag_install_hooks`
/ `exitlag_start` no `rubinot_dx.exe`): ele faz hook de `connect()` dentro do
processo e redireciona para o túnel. Verificado:

- nenhuma rota `1.2.3.0/24` nem entrada em `hosts` na máquina — a tradução é
  in-process, não por adaptador virtual;
- nenhuma string `1.2.3.` nos binários — o mapa vem do backend do ExitLag
  (`enterprise-mainws.exitlag.com`), não do client;
- `rubinot.com.br` / `loginex.rubinot.com.br` estão atrás de Cloudflare e os
  `<mundo>.rubinot.com.br` que resolvem (45.141.214.42/44, 45.130.137.35) têm
  as portas de jogo fechadas — ou seja, o IP real não vaza por DNS.

### Captura no client oficial logado (2026-08-01) — o IP real não vai pro fio

`netstat` no `rubinot_dx.exe` com o char dentro do GrimoriaIV:

```
Listen       127.0.0.1:51513                       <- listener do proprio processo
Established  127.0.0.1:56965  -> 127.0.0.1:51513   <- o connect(1.2.3.19:7192) hookado cai aqui
Established  192.168.100.10   -> 200.25.57.126:10836
Established  192.168.100.10   -> 152.233.19.201:37243   (unn-...datapacket.com)
```

O socket de jogo nunca sai para um IP de mundo: o hook do ExitLag o desvia para
um proxy local dentro do próprio processo, que retransmite por **dois** POPs
simultâneos (duplicação de rota, feature do ExitLag). Os dois POPs aceitam
conexão nova mas ficam **mudos** — um servidor OT de verdade manda o challenge
de 14 bytes no `connect` (`109.61.94.18:7172` responde
`010000000000011f2c5b6e6a75ff` na hora). Ou seja, são entradas de túnel, não
game servers, e o endereço real do mundo BR só é conhecido pelo backend do
ExitLag.

**Conclusão:** não existe IP para preencher no `VIRTUAL_IP_MAP` — os mundos BR
não são alcançáveis por TCP direto de lugar nenhum, é anti-DDoS por design. O
web client autentica no BR e lista os personagens, mas parar aí é o teto sem
reimplementar o protocolo de túnel do ExitLag (projeto à parte, e serviço de
terceiro). O `VIRTUAL_IP_MAP` fica no proxy como ponto de aplicação caso um
endereço direto apareça.

## What's here

| File | Purpose |
|------|---------|
| `init.lua` | `Servers` com as entradas `RubinOT BR` e `RubinOT EU`; `g_app` name/version. |
| `modules/game_features/features.lua` | Enables `GameRubinotProtocol` (id 131) + the standard 1520 feature ladder. |
| `modules/game_features/features.otmod` | Module manifest (unchanged copy of the stock one). |

## How the RubinOT mode is wired

1. `init.lua` registers `Servers["RubinOT BR"]` / `Servers["RubinOT EU"]`, ambos
   apontando para o `cellenium-local-proxy.js` (`/__login__/rubinot-br` e
   `/__login__/rubinot`, que o proxy encaminha para o login server da região).
   `entergame.lua` posta o JSON e `onTibia12HTTPResult()` faz o parse
   (RubinOT devolve o formato Tibia-12 `playdata` que o OTCv8 já entende).
2. `onTibia12HTTPResult()` calls `g_game.setClientVersion(1520)`, which fires
   `onClientVersionChange` → `updateFeatures(1520)` in `features.lua`.
3. `features.lua` calls `g_game.enableFeature(GameRubinotProtocol)`.
4. On connect, `ProtocolGame::sendLoginPacket` sees `GameRubinotProtocol` and
   builds the RubinOT login packet, then calls `enableRubinotProtocol()`,
   `enableChecksum()` and (post-login) `enableXteaEncryption()`.
5. `Protocol::send`/`recv` use the RubinOT `[u16 A][u32 B][payload]` framing
   for the rest of the session.

`GameRubinotProtocol` is OFF by default everywhere else, so the DucaOT,
Netunia and Miracle builds are byte-for-byte unaffected.

## Building

The WASM build needs a full asset tree (`data/`, `layouts/`, `mods/`, the rest
of `modules/`). Compose the build root by overlaying this folder on top of the
repo root, then point `-DWASM_ASSETS_DIR` at the composed tree:

```bash
source /c/dev/emsdk/emsdk_env.sh

# compose: repo root assets + cellenium overrides
ASSETS=/c/dev/cellenium-assets
rm -rf "$ASSETS" && mkdir -p "$ASSETS"
cp -r /c/Users/lucas/OneDrive/Desktop/OtclientDc/otcv8-dev/{data,layouts,mods,modules} "$ASSETS/"
cp -r /c/Users/lucas/OneDrive/Desktop/OtclientDc/otcv8-dev/cellenium-hybrid/init.lua "$ASSETS/"
cp -r /c/Users/lucas/OneDrive/Desktop/OtclientDc/otcv8-dev/cellenium-hybrid/modules/. "$ASSETS/modules/"

mkdir -p /c/dev/otcv8-cellenium-build && cd /c/dev/otcv8-cellenium-build
emcmake cmake /c/Users/lucas/OneDrive/Desktop/OtclientDc/otcv8-dev \
  -G Ninja -DWASM_ASSETS_DIR="$ASSETS" \
  -DWASM_WEBSOCKET_URL="ws://localhost:8778/ws/"
ninja
```

`WASM_WEBSOCKET_URL` é o prefixo do bridge WS→TCP compilado no binário
(`OTC_WS_URL` em `src/framework/net/connection.cpp`). Para rodar tudo local ele
tem que apontar para o `cellenium-local-proxy.js`; o default do repo
(`wss://ducaot.com.br/ws/`) manda o socket de jogo para o proxy do VPS.

No Git Bash o `emsdk_env.sh` não exporta os wrappers (só existem `.bat`), então
exporte na mão antes de chamar cmake/ninja:

```bash
export EMSDK=C:/dev/emsdk \
       EMSDK_PYTHON="C:/dev/emsdk/python/3.13.3_64bit/python.exe" \
       EMSDK_NODE="C:/dev/emsdk/node/22.16.0_64bit/bin/node.exe"
```

Output: `/c/dev/otcv8-cellenium-build/otclient.{html,js,wasm,data}`.

## Estado (01/08/2026): login OK, sprites errados

O EU **loga de verdade** — o personagem entra no mundo, HP/mana/cap corretos e o
mapa chega. O que destravou foi o `RUBINOT_RSA_TAIL` em
`src/client/protocolgamesend.cpp`: aquele `u16` no fim do bloco RSA é o **build
number** do client, não uma constante. O update de 01/08 subiu de `4013` para
`4044`; com o valor velho o servidor responde `0x14` *"Your client version is
too old"*. A string `15.02.<sha1>` continua igual desde maio.

Para recapturar quando o servidor atualizar de novo: `C:/dev/arm_capture.sh`
(espera o `rubinot_dx.exe` subir e grava 180s de loopback — o dumpcap do
Wireshark captura loopback sem admin) e `C:/dev/extract_rubinot_login.js`
(mostra a string em claro e abre o bloco RSA com a chave OTServ default).

Falta só renderizar certo: os assets do RubinOT são **AES** (todos os tamanhos
múltiplos de 16, sem blocos repetidos, e o exe tem S-box + 517 `AESENC`), então
o `data/things/1520/*` deste bundle é placeholder de outro servidor e os IDs não
batem. Ver `memory/rubinot_cellenium.md`.

## Things assets

Cellenium is a Tibia 12.92 server; its `.dat`/`.spr` (12.x format) are not in
this repo (the official `.rtc` bundle is encrypted with an unknown key — see
`memory/rubinot_cellenium.md`). The protocol/login path implemented here works
without them, but the in-game world will not render until 1520-format
`data/things/1520/Tibia.dat` + `Tibia.spr` are supplied. That is out of scope
for the protocol port.
