# ws-tcp-proxy

Proxy local WebSocket → TCP para rodar o build WASM do OTClient (`otclient.html`)
apontando pra um servidor Tibia de verdade (ex.: `netunia.net:7171`).

O navegador não tem sockets TCP nativos, então `src/framework/net/connection.cpp`
abre um WebSocket para `ws://127.0.0.1:7172/<tcp-host>/<tcp-port>` — este script
escuta nessa porta, extrai host/porta do path da URL e abre a conexão TCP real,
repassando os bytes binários crus nos dois sentidos.

## Uso

```bash
npm install     # uma vez só, instala a dependência "ws"
node ws-tcp-proxy.js
```

Por padrão escuta em `127.0.0.1:7172` (mesmo default do
`WASM_WEBSOCKET_URL` em `src/framework/CMakeLists.txt`). Para mudar:

```bash
WS_PROXY_HOST=0.0.0.0 WS_PROXY_PORT=7172 node ws-tcp-proxy.js
```

Precisa estar rodando **enquanto o client WASM estiver aberto no navegador**,
senão a conexão com o servidor de jogo falha silenciosamente (a UI carrega,
mas o login trava).
