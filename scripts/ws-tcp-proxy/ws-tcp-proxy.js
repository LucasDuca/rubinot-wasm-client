#!/usr/bin/env node
/*
 * ws-tcp-proxy.js
 *
 * O client WASM (rodando no navegador) não tem sockets TCP nativos, então
 * src/framework/net/connection.cpp abre um WebSocket para
 *   ws://<host>:<port>/<tcp-host>/<tcp-port>
 * (ver WS_URL_PREFIX em connection.cpp — o host/porta TCP alvo vem
 * codificado no path da URL). Este proxy escuta WebSocket, extrai o
 * host/porta do path, abre uma conexão TCP real pra lá, e repassa os bytes
 * binários nos dois sentidos sem tocar no protocolo (Tibia 8.6 + extensões
 * do Netunia).
 *
 * Uso:
 *   npm install        # (uma vez, instala a dependência "ws")
 *   node ws-tcp-proxy.js
 *
 * Variáveis de ambiente opcionais:
 *   WS_PROXY_HOST  (default 127.0.0.1)
 *   WS_PROXY_PORT  (default 7172, precisa bater com WASM_WEBSOCKET_URL do CMake)
 */

const { WebSocketServer } = require('ws');
const net = require('net');

const HOST = process.env.WS_PROXY_HOST || '127.0.0.1';
const PORT = process.env.WS_PROXY_PORT ? parseInt(process.env.WS_PROXY_PORT, 10) : 7172;

const wss = new WebSocketServer({ host: HOST, port: PORT });

console.log(`ws-tcp-proxy escutando em ws://${HOST}:${PORT}/  (path esperado: /<tcp-host>/<tcp-port>)`);

wss.on('connection', (ws, req) => {
    const parts = (req.url || '').split('/').filter(Boolean);
    if (parts.length !== 2) {
        console.error(`[reject] path invalido: ${req.url}`);
        ws.close(1008, 'expected /<host>/<port>');
        return;
    }

    const [tcpHost, tcpPortStr] = parts;
    const tcpPort = parseInt(tcpPortStr, 10);
    if (!tcpHost || !Number.isInteger(tcpPort) || tcpPort <= 0 || tcpPort > 65535) {
        console.error(`[reject] host/porta invalidos: ${req.url}`);
        ws.close(1008, 'invalid host/port');
        return;
    }

    console.log(`[open] ${req.socket.remoteAddress} -> ${tcpHost}:${tcpPort}`);

    const socket = net.connect({ host: tcpHost, port: tcpPort });
    socket.setNoDelay(true);

    // Frames que chegarem do browser antes do TCP terminar de conectar
    // ficam na fila e são escoados assim que o socket abrir.
    const pending = [];
    let tcpReady = false;

    socket.on('connect', () => {
        tcpReady = true;
        for (const chunk of pending) socket.write(chunk);
        pending.length = 0;
    });

    socket.on('data', (data) => {
        if (ws.readyState === ws.OPEN) ws.send(data);
    });

    socket.on('error', (err) => {
        console.error(`[tcp error] ${tcpHost}:${tcpPort}: ${err.message}`);
        if (ws.readyState === ws.OPEN) ws.close(1011, 'tcp error');
    });

    socket.on('close', () => {
        if (ws.readyState === ws.OPEN) ws.close(1000, 'tcp closed');
    });

    ws.on('message', (data) => {
        const buf = Buffer.isBuffer(data) ? data : Buffer.from(data);
        if (tcpReady) socket.write(buf);
        else pending.push(buf);
    });

    ws.on('close', () => {
        console.log(`[close] ${tcpHost}:${tcpPort}`);
        socket.destroy();
    });

    ws.on('error', (err) => {
        console.error(`[ws error] ${err.message}`);
        socket.destroy();
    });
});

wss.on('error', (err) => {
    console.error('[server error]', err.message);
});

process.on('SIGINT', () => {
    console.log('encerrando ws-tcp-proxy...');
    wss.close(() => process.exit(0));
});
