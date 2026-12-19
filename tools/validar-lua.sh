#!/bin/bash
# Valida a SINTAXE de todo .lua do projeto com o MESMO parser que o client usa
# (Lua 5.1). Erro de sintaxe em modulo carregado pelo load-later e FATAL: o
# client nem abre, para no dialogo de erro. Rode isto antes de mexer no
# load-later do interface.otmod.
#
# O luac51.exe foi compilado do fonte em /c/dev/wasm-deps/lua-5.1/src, que e o
# mesmo que o build WASM usa:
#   gcc -O1 -o luac51.exe $(ls *.c | grep -v '^lua\.c$') -lm
cd "$(dirname "$0")/.." || exit 1
LUAC="tools/luac51.exe"
[ -x "$LUAC" ] || { echo "falta $LUAC"; exit 1; }
ruins=0; tot=0
for f in $(find mods modules -name "*.lua" 2>/dev/null); do
  tot=$((tot+1))
  "$LUAC" -p "$f" || ruins=$((ruins+1))
done
echo "$tot arquivos verificados, $ruins com erro de sintaxe"
exit $((ruins > 0))
