#!/bin/bash
# build_cellenium.sh -- compoe os assets do RubinOT/Cellenium e builda o WASM.
# Variaveis opcionais (sobrescreva se seus caminhos forem diferentes):
#   EMSDK_DIR          (padrao: /c/dev/emsdk)
#   ASSETS_DIR         (padrao: /c/dev/cellenium-assets)
#   BUILD_DIR          (padrao: /c/dev/otcv8-cellenium-build)
#   RUBINOT_ASSETS_DIR (pasta contendo Rubinot.dat classico + Rubinot.spr/Tibia.spr)
export EMSDK_QUIET=1
EMSDK_DIR="${EMSDK_DIR:-/c/dev/emsdk}"
if [ -d "$EMSDK_DIR/python" ]; then
  PY_DIR="$(find "$EMSDK_DIR/python" -maxdepth 1 -mindepth 1 -type d | head -n1)"
  [ -n "$PY_DIR" ] && export PATH="$PY_DIR:$PATH"
fi
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ASSETS="${ASSETS_DIR:-/c/dev/cellenium-assets}"
BUILD="${BUILD_DIR:-/c/dev/otcv8-cellenium-build}"
LIVE="${RUBINOT_ASSETS_DIR:-/c/dev/rubinot-assets}"

echo "=== [1/4] compondo assets em $ASSETS (repo: $REPO) ==="
if [ -d "$LIVE" ]; then
  rm -rf "$ASSETS"
else
  echo "  (RUBINOT_ASSETS_DIR ausente em $LIVE -- sincronizando por cima e preservando data/things)"
fi
mkdir -p "$ASSETS"
cp -r "$REPO/data" "$REPO/layouts" "$REPO/mods" "$REPO/modules" "$ASSETS/" || exit 1
cp "$REPO/cellenium-hybrid/init.lua" "$ASSETS/" || exit 1
cp -r "$REPO/cellenium-hybrid/modules/." "$ASSETS/modules/" || exit 1

echo "=== [2/4] colocando Rubinot.dat (classico) + Tibia.spr em data/things/1520/ ==="
mkdir -p "$ASSETS/data/things/1520"
DAT_SRC=""
[ -f "$LIVE/Tibia.dat" ] && DAT_SRC="$LIVE/Tibia.dat"
[ -z "$DAT_SRC" ] && [ -f "$LIVE/Rubinot.dat" ] && DAT_SRC="$LIVE/Rubinot.dat"
SPR_SRC=""
[ -f "$LIVE/Tibia.spr" ] && SPR_SRC="$LIVE/Tibia.spr"
[ -z "$SPR_SRC" ] && [ -f "$LIVE/Rubinot.spr" ] && SPR_SRC="$LIVE/Rubinot.spr"

if [ -n "$DAT_SRC" ] && [ -n "$SPR_SRC" ]; then
  cp "$DAT_SRC" "$ASSETS/data/things/1520/Tibia.dat" || exit 1
  cp "$SPR_SRC" "$ASSETS/data/things/1520/Tibia.spr" || exit 1
elif [ -f "$ASSETS/data/things/1520/Tibia.dat" ] && [ -f "$ASSETS/data/things/1520/Tibia.spr" ]; then
  echo "  (fontes ausentes em $LIVE -- mantendo o .dat/.spr ja presentes)"
else
  echo "ERRO: coloque Tibia.dat (ou Rubinot.dat classico) e Tibia.spr (ou Rubinot.spr) em $LIVE ou em $ASSETS/data/things/1520/"; exit 1
fi
# Trava de sanidade: header do .dat classico nao pode comecar com 0x0a (protobuf).
if [ "$(head -c1 "$ASSETS/data/things/1520/Tibia.dat" | xxd -p)" = "0a" ]; then
  echo "ERRO: Tibia.dat parece ser o appearances protobuf, nao o .dat classico"; exit 1
fi
ls -la "$ASSETS/data/things/1520/"

echo "=== [3/4] emsdk env ==="
export EMSDK="$EMSDK_DIR"
if [ -n "$PY_DIR" ] && [ -f "$PY_DIR/python.exe" ]; then
  export EMSDK_PYTHON="$PY_DIR/python.exe"
fi
export PATH="$EMSDK_DIR/upstream/emscripten:$EMSDK_DIR:$PATH"
source "$EMSDK_DIR/emsdk_env.sh" 2>/dev/null || true

if command -v emcmake >/dev/null 2>&1; then
  EMCMAKE=(emcmake)
elif command -v emcmake.bat >/dev/null 2>&1; then
  EMCMAKE=(emcmake.bat)
elif [ -f "$EMSDK_DIR/upstream/emscripten/emcmake.py" ]; then
  EMCMAKE=(python "$EMSDK_DIR/upstream/emscripten/emcmake.py")
else
  echo "ERRO: emcmake nao encontrado em $EMSDK_DIR"; exit 1
fi

echo "=== [4/4] cmake reconfig + ninja build em $BUILD ($(date)) ==="
mkdir -p "$BUILD"
cd "$BUILD" || exit 1
"${EMCMAKE[@]}" cmake "$REPO" -G Ninja -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DBROWSER_STATE_CLIENT=OFF -DWASM_WEBSOCKET_URL="ws://localhost:8778/ws/" -DWASM_ASSETS_DIR="$ASSETS" 2>&1 | tail -10
# O carimbo [BUILD] vem de __DATE__/__TIME__ dentro do protocolgameparse.cpp, e
# esses macros so sao reavaliados quando ESSE arquivo recompila. Um build que
# mexeu so em tile.cpp deixava o carimbo velho -- e o log passava a mentir sobre
# qual binario estava rodando, que foi exatamente o que me fez tratar cache do
# navegador como causa por dois ciclos. Tocar o arquivo custa uma recompilacao e
# compra um carimbo que nunca mente.
touch "$REPO/src/client/protocolgameparse.cpp"
# forca relink (init.lua/assets nao sao rastreados pelo ninja)
rm -f otclient.html otclient.js otclient.wasm otclient.data
ninja -j8
RC=$?
echo "=== NINJA EXIT CODE: $RC ==="
ls -la otclient.* 2>/dev/null || echo "NO otclient.* FILES"
exit $RC
