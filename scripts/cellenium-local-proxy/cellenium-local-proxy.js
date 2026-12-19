#!/usr/bin/env node
/*
 * cellenium-local-proxy.js
 *
 * Servidor de dev local para o overlay RubinOT/Cellenium (cellenium-hybrid/).
 * Faz três coisas na mesma porta (8778, ver Servers em cellenium-hybrid/init.lua):
 *
 *   1. Serve os arquivos estáticos do build (otclient.html/js/wasm/data).
 *   2. Proxia o POST de login pros servidores reais do RubinOT — o browser
 *      não consegue POSTar direto em login.rubinot.net/loginex.rubinot.com.br
 *      por CORS, então este processo faz o request servidor-a-servidor e
 *      repassa a resposta JSON crua pro client.
 *        /__login__/rubinot    -> https://login.rubinot.net/login       (Global/EU)
 *        /__login__/rubinot-br -> https://loginex.rubinot.com.br/login-client (BRA)
 *   3. Ponte WebSocket -> TCP pro socket de jogo, igual ws-tcp-proxy.js:
 *        ws://localhost:8778/ws/<tcp-host>/<tcp-port>
 *
 * Uso:
 *   npm install
 *   CELLENIUM_BUILD_DIR=/c/dev/otcv8-cellenium-build node cellenium-local-proxy.js
 *
 * Variáveis de ambiente:
 *   CELLENIUM_BUILD_DIR  pasta com otclient.html/js/wasm/data (default: ../../../../otcv8-cellenium-build
 *                         relativo a este arquivo, ou seja C:\dev\otcv8-cellenium-build)
 *   PORT                  default 8778
 */

const http = require('http');
const https = require('https');
const net = require('net');
const fs = require('fs');
const path = require('path');
const { WebSocketServer } = require('ws');

const PORT = process.env.PORT ? parseInt(process.env.PORT, 10) : 8778;
const BUILD_DIR = process.env.CELLENIUM_BUILD_DIR || 'C:/dev/otcv8-cellenium-build';

const LOGIN_TARGETS = {
    '/__login__/rubinot': { hostname: 'login.rubinot.net', path: '/login' },
    '/__login__/rubinot-br': { hostname: 'loginex.rubinot.com.br', path: '/login-client' },
};

const MIME_TYPES = {
    '.html': 'text/html',
    '.js': 'text/javascript',
    '.wasm': 'application/wasm',
    '.data': 'application/octet-stream',
    '.json': 'application/json',
};

function serveStatic(req, res) {
    let reqPath = decodeURIComponent(req.url.split('?')[0]);
    if (reqPath === '/') reqPath = '/otclient.html';
    const filePath = path.join(BUILD_DIR, reqPath);

    // Trava simples de path traversal.
    if (!filePath.startsWith(path.resolve(BUILD_DIR))) {
        res.writeHead(403);
        res.end('Forbidden');
        return;
    }

    fs.readFile(filePath, (err, data) => {
        if (err) {
            res.writeHead(404);
            res.end('Not found: ' + reqPath);
            return;
        }
        const ext = path.extname(filePath);
        // Sem cabecalho de cache o navegador usa cache heuristico e guarda
        // otclient.js e otclient.wasm de forma INDEPENDENTE. Rebuildando com o
        // jogo aberto, um reload pega o .wasm novo com o .js velho -- e o
        // cliente aborta com "missing Wasm export: asyncify_start_unwind"
        // (visto no log de 16/08, em tres instancias, junto de um stack
        // overflow). Cliente abortado renderiza tile preto e nao desenha o
        // personagem. Como estes artefatos sao servidos localmente e trocam a
        // cada build, nunca vale a pena cachear.
        res.writeHead(200, {
            'Content-Type': MIME_TYPES[ext] || 'application/octet-stream',
            'Cache-Control': 'no-store, no-cache, must-revalidate',
            'Pragma': 'no-cache',
            'Expires': '0',
        });
        res.end(data);
    });
}

function proxyLogin(req, res, target) {
    const chunks = [];
    req.on('data', (c) => chunks.push(c));
    req.on('end', () => {
        const body = Buffer.concat(chunks);
        const upstreamReq = https.request(
            {
                hostname: target.hostname,
                path: target.path,
                method: 'POST',
                headers: {
                    'Content-Type': req.headers['content-type'] || 'application/json',
                    'Content-Length': body.length,
                },
            },
            (upstreamRes) => {
                console.log(`[login] ${target.hostname}${target.path} -> ${upstreamRes.statusCode}`);
                const resChunks = [];
                upstreamRes.on('data', (c) => resChunks.push(c));
                upstreamRes.on('end', () => {
                    res.writeHead(upstreamRes.statusCode, {
                        'Content-Type': upstreamRes.headers['content-type'] || 'application/json',
                        'Access-Control-Allow-Origin': '*',
                    });
                    res.end(Buffer.concat(resChunks));
                });
            }
        );
        upstreamReq.on('error', (err) => {
            console.error(`[login error] ${target.hostname}: ${err.message}`);
            res.writeHead(502);
            res.end(JSON.stringify({ errorMessage: `proxy error: ${err.message}` }));
        });
        upstreamReq.write(body);
        upstreamReq.end();
    });
}

const server = http.createServer((req, res) => {
    const urlPath = req.url.split('?')[0];

    if (req.method === 'POST' && LOGIN_TARGETS[urlPath]) {
        proxyLogin(req, res, LOGIN_TARGETS[urlPath]);
        return;
    }

    if (req.method === 'GET' || req.method === 'HEAD') {
        serveStatic(req, res);
        return;
    }

    res.writeHead(404);
    res.end('Not found');
});

// ===== Ponte WebSocket -> TCP (mesma lógica do ws-tcp-proxy.js) =====
const wss = new WebSocketServer({ noServer: true });

server.on('upgrade', (req, socket, head) => {
    const parts = (req.url || '').split('/').filter(Boolean); // ["ws", host, port]
    if (parts.length !== 3 || parts[0] !== 'ws') {
        socket.destroy();
        return;
    }
    wss.handleUpgrade(req, socket, head, (ws) => {
        wss.emit('connection', ws, req, parts[1], parseInt(parts[2], 10));
    });
});

wss.on('connection', (ws, req, tcpHost, tcpPort) => {
    if (!tcpHost || !Number.isInteger(tcpPort) || tcpPort <= 0 || tcpPort > 65535) {
        ws.close(1008, 'invalid host/port');
        return;
    }

    console.log(`[game] ${req.socket.remoteAddress} -> ${tcpHost}:${tcpPort}`);
    const tcpSocket = net.connect({ host: tcpHost, port: tcpPort });
    tcpSocket.setNoDelay(true);

    const pending = [];
    let tcpReady = false;

    tcpSocket.on('connect', () => {
        tcpReady = true;
        for (const chunk of pending) tcpSocket.write(chunk);
        pending.length = 0;
    });

    tcpSocket.on('data', (data) => {
        if (ws.readyState === ws.OPEN) ws.send(data);
    });

    tcpSocket.on('error', (err) => {
        console.error(`[tcp error] ${tcpHost}:${tcpPort}: ${err.message}`);
        if (ws.readyState === ws.OPEN) ws.close(1011, 'tcp error');
    });

    tcpSocket.on('close', () => {
        if (ws.readyState === ws.OPEN) ws.close(1000, 'tcp closed');
    });

    ws.on('message', (data) => {
        const buf = Buffer.isBuffer(data) ? data : Buffer.from(data);
        if (tcpReady) tcpSocket.write(buf);
        else pending.push(buf);
    });

    ws.on('close', () => {
        console.log(`[game close] ${tcpHost}:${tcpPort}`);
        tcpSocket.destroy();
    });

    ws.on('error', (err) => {
        console.error(`[ws error] ${err.message}`);
        tcpSocket.destroy();
    });
});

server.listen(PORT, () => {
    console.log(`cellenium-local-proxy escutando em http://localhost:${PORT}/`);
    console.log(`  static: ${BUILD_DIR}`);
    console.log(`  login:  POST /__login__/rubinot -> https://login.rubinot.net/login`);
    console.log(`          POST /__login__/rubinot-br -> https://loginex.rubinot.com.br/login-client`);
    console.log(`  game:   ws://localhost:${PORT}/ws/<host>/<port>`);
});

process.on('SIGINT', () => {
    console.log('encerrando cellenium-local-proxy...');
    server.close(() => process.exit(0));
});
