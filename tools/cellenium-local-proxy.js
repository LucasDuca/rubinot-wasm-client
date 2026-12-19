// cellenium-local-proxy.js — roda o client WASM do Cellenium 100% local.
// Numa unica porta: serve os arquivos do build + proxia o login HTTP +
// faz a ponte WebSocket<->TCP do jogo. Tudo same-origin -> sem CORS.
//   node cellenium-local-proxy.js [port=8778]
const net = require('net');
const http = require('http');
const https = require('https');
// Usado SO pela rota de login quando ela sai pelo pool: o tunel CONNECT entrega
// um socket TCP cru, e o login e HTTPS -- entao o TLS sobe por cima dele aqui,
// neste processo. A conexao de jogo nao precisa (e TCP cru dos dois lados).
const tls = require('tls');
const crypto = require('crypto');
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');
const { execSync, spawn } = require('child_process');

const PORT = parseInt(process.argv[2] || '8778', 10);
// Onde o build do client saiu (otclient.html/.js/.wasm/.data). Em outra maquina
// aponte por env em vez de editar aqui:  set BUILD_DIR=D:/caminho/build
const BUILD_DIR = process.env.BUILD_DIR || 'C:/dev/otcv8-cellenium-build';
// Assets do RubinOT decifrados (AES-256-CBC + zlib, ver decrypt_rubinot_assets.js).
// Servidos em /assets/* fora do bundle porque o .spr tem ~957MB.
// Se este caminho estiver errado, o download do .spr da 404, o client fica com o
// espaco reservado do bundle e o mapa aparece em TABULEIRO DE XADREZ -- sem
// nenhuma mensagem apontando para a causa.  set ASSETS_DIR=D:/caminho/assets
const ASSETS_DIR = process.env.ASSETS_DIR || 'C:/dev/rubinot-assets';

// ---------- Minimapa compartilhado entre TODAS as portas ----------
// Um arquivo so, em disco, fora do navegador. Ver o bloco /__minimap__/ em
// handleRequest para o porque.
const MINIMAP_DIR  = process.env.MINIMAP_DIR || 'C:/dev/minimap-master';
const MINIMAP_FILE = path.join(MINIMAP_DIR, 'master.otmm');
const MM_POST_MAX  = 64 * 1024 * 1024;

// =====================================================================
// PROXIES DE SAIDA (Webshare) -- DESATIVADO POR PADRAO (conexao direta).
// Para habilitar:
//   PROXY_ENABLE=1
//   WEBSHARE_USER / WEBSHARE_PASS
//   WEBSHARE_LIST="ip:porta=Rotulo; ip:porta=Rotulo"  (ou via JSON local)
// =====================================================================
// Credenciais NAO ficam no codigo-fonte. Ordem de busca:
//   1) variaveis de ambiente WEBSHARE_USER / WEBSHARE_PASS / WEBSHARE_LIST
//   2) arquivo JSON local (WEBSHARE_CFG, padrao: ./webshare.local.json)
//      formato: { "user": "...", "pass": "...", "list": ["ip:porta=Rotulo"] }
// Sem PROXY_ENABLE=1 ou sem credenciais, toda conexao sai direto pela sua rede.
const WEBSHARE_CFG_PATH = process.env.WEBSHARE_CFG || path.join(__dirname, 'webshare.local.json');

function loadWebshareConfig() {
  let fileCfg = {};
  try {
    fileCfg = JSON.parse(fs.readFileSync(WEBSHARE_CFG_PATH, 'utf8')) || {};
  } catch (e) { /* arquivo opcional */ }
  const user = process.env.WEBSHARE_USER || fileCfg.user || '';
  const pass = process.env.WEBSHARE_PASS || fileCfg.pass || '';
  const list = Array.isArray(fileCfg.list) ? fileCfg.list : [];
  return { user, pass, list };
}
const __ws = loadWebshareConfig();
const WEBSHARE_USER = __ws.user;
const WEBSHARE_PASS = __ws.pass;
const WEBSHARE_OK = !!(WEBSHARE_USER && WEBSHARE_PASS);
const WEBSHARE_LIST = __ws.list;

// Webshare comeca DESATIVADO por padrao; defina PROXY_ENABLE=1 para ativar.
const PROXY_ENABLED = process.env.PROXY_ENABLE === '1' && process.env.PROXY_DISABLE !== '1';
if (!PROXY_ENABLED)
  console.log('[proxy] Webshare DESATIVADO por padrao (conexao direta). Defina PROXY_ENABLE=1 para ativar.');
else if (!WEBSHARE_OK)
  console.log('[proxy] PROXY_ENABLE=1 sem credencial Webshare (env ou ' + WEBSHARE_CFG_PATH + ') -- saida direta');
// Vida maxima de uma ATRIBUICAO de proxy. O usuario diz que o proxy cai sozinho
// perto de 48h; trocamos antes disso, e a troca so acontece entre partidas
// (na proxima conexao), nunca no meio do jogo.
const PROXY_MAX_AGE_MS = parseInt(process.env.PROXY_MAX_AGE_MS || String(40 * 3600 * 1000), 10);
// Depois de falhar, o proxy fica de molho por este tempo antes de voltar a ser
// candidato.
const PROXY_FAIL_COOLDOWN_MS = parseInt(process.env.PROXY_FAIL_COOLDOWN_MS || String(5 * 60 * 1000), 10);
// Tempo maximo para o CONNECT (TCP + resposta HTTP do proxy) antes de desistir
// e ir para o proximo da lista. Medido contra os 10 proxies da lista: 0,55s a
// 1,4s. 6s da ~4x de folga sem deixar o jogador olhando para tela parada.
const PROXY_CONNECT_TIMEOUT_MS = parseInt(process.env.PROXY_CONNECT_TIMEOUT_MS || '6000', 10);
// Quantos proxies tentar antes de cair para conexao direta. SEM esse teto, uma
// pane geral (rede caida, conta suspensa) faria o client esperar
// 10 x PROXY_CONNECT_TIMEOUT_MS antes de ver qualquer coisa -- e o client
// desiste muito antes disso. 3 x 6s = 18s de pior caso.
const PROXY_MAX_TRIES = Math.max(1, parseInt(process.env.PROXY_MAX_TRIES || '3', 10));
// Socket que morre logo depois de estabelecido = proxy ruim. Depois desse
// tempo, uma queda e vida normal (logout, kick, os 48h do Webshare) e NAO pode
// pontuar como falha, senao o personagem perde o IP fixo dele a cada logout.
const PROXY_EARLY_FAIL_MS = parseInt(process.env.PROXY_EARLY_FAIL_MS || '30000', 10);
// So informativo, para a pagina de status: o Webshare derruba o tunel sozinho
// perto disso. Cada reconexao abre um CONNECT novo, entao o relogio zera --
// o limite so morde numa sessao que fique 48h ININTERRUPTAS no ar.
const PROXY_SESSION_MAX_MS = parseInt(process.env.PROXY_SESSION_MAX_MS || String(48 * 3600 * 1000), 10);

// ---- Orcamentos so do LOGIN (rota /__login__ saindo pelo pool) ----
// Sao menores que os do jogo de proposito. O jogador olhando "Connecting to
// login server..." desiste (e clica de novo) muito antes do que quem ja esta
// dentro de uma partida, e cada clique a mais e uma tentativa a mais no
// contador do RubinOT -- que e exatamente o que causou o bloqueio de IP.
// 3s contra 0,55-1,4s medidos de CONNECT da ~2x de folga.
const LOGIN_CONNECT_TIMEOUT_MS = parseInt(process.env.LOGIN_CONNECT_TIMEOUT_MS || '3000', 10);
// 2 e nao 3 (o teto do jogo): 2 x 3s = 6s de pior caso so para abrir o tunel.
// ATENCAO se algum dia um client NATIVO usar esta rota: la Http::post corta em
// 5s (http.cpp:124) e o 502 com a causa explicita nunca chegaria na tela. No
// build WASM, que e o que roda aqui, o EM_ASM dispara fetch() SEM
// AbortController e o timeout e simplesmente ignorado (http.cpp:144-160).
const LOGIN_MAX_TRIES = Math.max(1, parseInt(process.env.LOGIN_MAX_TRIES || '2', 10));
// Tunel aberto que emudece: o timeout do CONNECT ja passou e nao vale mais.
// Sem isto a tela de login fica pendurada para sempre.
const LOGIN_REPLY_TIMEOUT_MS = parseInt(process.env.LOGIN_REPLY_TIMEOUT_MS || '15000', 10);

function parseProxyList(entries) {
  const out = [];
  for (const raw of entries) {
    const s = String(raw).trim();
    if (!s || s[0] === '#') continue;
    const eq = s.indexOf('=');
    const addr = (eq >= 0 ? s.slice(0, eq) : s).trim();
    const country = eq >= 0 ? s.slice(eq + 1).trim() : '';
    const m = addr.match(/^([^:\s]+):(\d+)$/);
    if (!m) { console.log(`${ts()} lista de proxy: entrada invalida ignorada -> "${s}"`); continue; }
    out.push({
      id: out.length, host: m[1], port: parseInt(m[2], 10),
      country: country || '(sem rotulo)',
      fails: 0, lastError: null, cooldownUntil: 0,
      live: 0, totalConns: 0, firstUsedAt: 0, lastUsedAt: 0
    });
  }
  return out;
}

// Cuidado ao separar as entradas do WEBSHARE_LIST: os rotulos tem virgula
// dentro ("Reino Unido, Londres"), entao cortar em toda virgula picava o
// rotulo e o pedaco orfao ("Londres") era descartado como entrada invalida.
// Cortamos em quebra de linha, em ponto e virgula, e so na virgula que vem
// ANTES de um "host:porta" -- ou seja, no comeco de uma entrada nova.
function splitProxyEntries(s) {
  return String(s).split(/[\n;]+|,(?=\s*[^\s,;=]+:\d+\s*(?:=|,|;|$))/);
}

const PROXIES = parseProxyList(
  process.env.WEBSHARE_LIST ? splitProxyEntries(process.env.WEBSHARE_LIST) : WEBSHARE_LIST
);
// =====================================================================
// COTA DE TRAFEGO (Webshare: 1 GB no total, somando TODOS os proxies)
//
// O QUE CONTA E O QUE NAO CONTA -- verificado no codigo, nao suposto:
//   CONTA   : so os bytes que atravessam o tunel CONNECT do Webshare, ou seja
//             os pacotes do jogo (ws <-> tcp) das conexoes com route='proxy'.
//   CONTA TAMBEM: a rota 'tunel' (mundo BR) QUANDO o Proxifier esta ativo com
//             regra para o executavel do SDK. Nesse caso o SDK fala com o POP
//             da ExitLag por dentro de um proxy do Webshare: o Node nao ve o
//             CONNECT, mas os bytes atravessam o proxy e consomem a cota. Ate
//             06/08 isto NAO era contado e o medidor errava para baixo.
//   CONTA TAMBEM: o POST de login QUANDO o client pede proxy (?proxy=1). Ele
//             passa pelo mesmo CONNECT, entao consome cota de verdade: alguns
//             KB por tentativa, quase tudo handshake e cadeia de certificado,
//             nao o JSON. Com ?proxy=0 o login sai direto e NAO conta.
//   NAO CONTA: os assets locais (otclient.wasm/.data e o Rubinot.spr de ~1 GB)
//             sao servidos por fs.createReadStream direto do disco para o
//             navegador -- nunca passam pelo proxy. Idem o login quando sai
//             direto, o temp-mail, o crawler de SMS, a rota 'direta' e a rota
//             'tunel' quando o Proxifier esta fora.
//             Ou seja: baixar o client NAO consome cota. Se consumisse, um
//             unico reload torraria o pacote inteiro.
//
// PERSISTENCIA: a cota e mensal e o processo reinicia varias vezes por dia. Se
// o contador vivesse so em memoria, cada restart zeraria o consumo e o numero
// mentiria para baixo -- que e o erro mais caro possivel aqui. Por isso grava
// em disco, com escrita atomica (tmp + rename) e no maximo 1x a cada 10s.
const COTA_ARQ    = process.env.COTA_ARQ || 'C:/dev/webshare_uso.json';
const COTA_LIMITE = parseInt(process.env.COTA_LIMITE || String(1024 * 1024 * 1024), 10); // 1 GB
let cota = { desde: Date.now(), total: 0, porProxy: {} };
try {
  const j = JSON.parse(fs.readFileSync(COTA_ARQ, 'utf8'));
  if (j && typeof j.total === 'number') cota = { desde: j.desde || Date.now(), total: j.total, porProxy: j.porProxy || {} };
  console.log(`${ts()} cota carregada: ${(cota.total / 1048576).toFixed(1)} MB usados desde ${new Date(cota.desde).toISOString().slice(0, 10)}`);
} catch (e) { /* primeira execucao */ }

let cotaSujaEm = 0;
function cotaGrava(forcar) {
  const agora = Date.now();
  if (!forcar && agora - cotaSujaEm < 10000) return;
  cotaSujaEm = agora;
  try {
    const tmp = COTA_ARQ + '.tmp';
    fs.writeFileSync(tmp, JSON.stringify(cota));
    fs.renameSync(tmp, COTA_ARQ);
  } catch (e) { console.log(`${ts()} cota: falha ao gravar (${e.message})`); }
}

// Chamada nos dois sentidos do bridge. 'pxy' nulo = conexao direta ou tunel:
// nao consome cota, entao nem entra na conta.
function cotaSoma(pxy, bytes) {
  if (!pxy || !bytes) return;
  const k = pxy.host + ':' + pxy.port;
  cota.total += bytes;
  cota.porProxy[k] = (cota.porProxy[k] || 0) + bytes;
  cotaGrava(false);
}

function cotaView() {
  const pct = COTA_LIMITE > 0 ? (cota.total / COTA_LIMITE) * 100 : 0;
  return {
    limite: COTA_LIMITE, total: cota.total, restante: Math.max(0, COTA_LIMITE - cota.total),
    pct: Math.round(pct * 10) / 10, desde: cota.desde, porProxy: cota.porProxy,
    alerta: pct >= 90 ? 'critico' : (pct >= 70 ? 'atencao' : null)
  };
}
process.on('exit', () => cotaGrava(true));

const PROXY_AUTH = 'Basic ' + Buffer.from(`${WEBSHARE_USER}:${WEBSHARE_PASS}`).toString('base64');

// Atribuicao "grudenta" por PORTA local. Por que por porta e nao round-robin
// puro por conexao: no modelo deste proxy cada porta = um personagem (o
// IndexedDB do navegador e por origem), entao amarrar o proxy a porta faz o
// servidor de jogo ver SEMPRE o mesmo IP para o mesmo personagem. Round-robin
// puro trocaria o pais do personagem a cada relog, que e exatamente o padrao
// que chama atencao. O round-robin continua existindo, mas so na hora de
// ESCOLHER um proxy novo, para espalhar as portas por proxies diferentes.
const leases = new Map(); // porta local -> { proxy, since, conns }
let rrCursor = 0;

function proxyHealthy(p, now) { return now >= p.cooldownUntil; }

function markProxyOk(p) { p.fails = 0; p.cooldownUntil = 0; p.lastError = null; }

function markProxyFail(p, err) {
  p.fails++;
  p.lastError = String(err || 'erro');
  p.cooldownUntil = Date.now() + PROXY_FAIL_COOLDOWN_MS;
  console.log(`${ts()} proxy ${p.host}:${p.port} marcado como falho (${p.lastError}) ` +
              `-- de molho por ${Math.round(PROXY_FAIL_COOLDOWN_MS / 1000)}s`);
}

// Devolve o proxy que a porta local deve usar, ou null se nao houver nenhum
// saudavel. `excluded` sao os que ja falharam NESTA tentativa de conexao.
function pickProxy(localPort, excluded) {
  const now = Date.now();
  const lease = leases.get(localPort);
  if (lease && !excluded.has(lease.proxy.id) &&
      proxyHealthy(lease.proxy, now) &&
      (now - lease.since) < PROXY_MAX_AGE_MS) {
    return lease.proxy;
  }
  if (lease && (now - lease.since) >= PROXY_MAX_AGE_MS) {
    console.log(`${ts()} porta ${localPort}: proxy ${lease.proxy.host}:${lease.proxy.port} ` +
                `passou de ${Math.round(PROXY_MAX_AGE_MS / 3600000)}h de uso -- rodizio proativo`);
  }
  for (let i = 0; i < PROXIES.length; i++) {
    const p = PROXIES[(rrCursor + i) % PROXIES.length];
    if (excluded.has(p.id) || !proxyHealthy(p, now)) continue;
    rrCursor = (rrCursor + i + 1) % PROXIES.length;
    leases.set(localPort, { proxy: p, since: now, conns: 0 });
    return p;
  }
  return null;
}

// Abre o tunel CONNECT. onReady(socket, leftover) recebe o socket ja tunelado e
// os bytes que vieram COLADOS no fim do cabecalho (o servidor pode mandar o
// primeiro pacote do jogo no mesmo segmento TCP -- descartar isso quebraria o
// handshake). onFail(err) devolve o controle para tentar o proximo proxy.
//
// timeoutMs e OPCIONAL e existe so para a rota de login, que tem um jogador
// olhando uma caixa de espera e precisa de um orcamento mais curto que o do
// jogo. Omitido (o caso do jogo) cai no PROXY_CONNECT_TIMEOUT_MS de sempre.
function connectViaProxy(p, destHost, destPort, onReady, onFail, timeoutMs) {
  let done = false;
  const finishFail = (err) => {
    if (done) return; done = true;
    try { sock.destroy(); } catch (e) {}
    onFail(err);
  };
  const sock = net.connect(p.port, p.host);
  const timer = setTimeout(() => finishFail('timeout no CONNECT'), timeoutMs || PROXY_CONNECT_TIMEOUT_MS);
  let head = Buffer.alloc(0);

  sock.on('connect', () => {
    sock.write(
      `CONNECT ${destHost}:${destPort} HTTP/1.1\r\n` +
      `Host: ${destHost}:${destPort}\r\n` +
      `Proxy-Authorization: ${PROXY_AUTH}\r\n` +
      `Proxy-Connection: Keep-Alive\r\n\r\n`);
  });
  const onData = (chunk) => {
    if (done) return;
    head = Buffer.concat([head, chunk]);
    const idx = head.indexOf('\r\n\r\n');
    if (idx < 0) {
      if (head.length > 16384) finishFail('cabecalho de resposta absurdo');
      return;
    }
    const status = head.slice(0, head.indexOf('\r\n')).toString('latin1');
    const leftover = head.slice(idx + 4);          // bytes do jogo colados: NAO descartar
    clearTimeout(timer);
    sock.removeListener('data', onData);
    if (!/^HTTP\/1\.[01] 200/.test(status)) { finishFail(`CONNECT recusado: ${status}`); return; }
    done = true;
    onReady(sock, leftover);
  };
  sock.on('data', onData);
  sock.on('error', e => { clearTimeout(timer); finishFail(e.code || e.message); });
  sock.on('close', () => { clearTimeout(timer); finishFail('proxy fechou durante o CONNECT'); });
}

// POST HTTPS ATRAVESSANDO o mesmo tunel CONNECT do jogo. Usado so pela rota
// /__login__ quando o client pede proxy.
//
// Por que existe: o jogo e TCP cru, entao o socket que sai do CONNECT ja serve;
// o login e HTTPS, entao alguem tem de subir o TLS por cima. Esse alguem e este
// processo. O operador do Webshare ve apenas "CONNECT login.rubinot.net:443" --
// corpo e resposta seguem cifrados fim a fim, a senha da conta NAO passa em
// claro por ele.
// onErr(err, fase) -- 'tunel' enquanto NADA saiu para o login server (dava para
// retentar sem custo), 'enviado' depois que o handshake TLS fechou e o POST foi
// para o fio (retentar contaria uma SEGUNDA tentativa de login no servidor).
function loginRequestViaProxy(p, host, pathname, body, onRes, onErr) {
  let fase = 'tunel';
  // Guarda a causa REAL de um estouro de tempo. Nao da para confiar no erro que
  // o fwd.destroy(err) propaga: medido, o 'socket hang up' da destruicao do
  // socket chega ANTES e mascara a mensagem, e o usuario veria uma causa
  // generica no lugar da explicacao.
  let motivoTimeout = null;
  const fwd = https.request({
    host, port: 443, path: pathname, method: 'POST',
    headers: { 'Host': host, 'Content-Type': 'application/json',
               'Content-Length': body.length, 'User-Agent': 'Mozilla/5.0' },
    // NAO passar a chave `agent` aqui. Sem agent e com createConnection, o node
    // nao cria agent nenhum e usa o socket que devolvemos. Passar `agent: false`
    // faz o CONTRARIO do que o nome sugere: o node cria um Agent novo, IGNORA o
    // createConnection e disca direto -- o login sairia pelo IP da maquina em
    // silencio, que e exatamente o que esta rota existe para impedir.
    createConnection(opts, cb) {
      connectViaProxy(p, host, 443,
        (sock, leftover) => {
          // connectViaProxy leu a resposta do CONNECT com um ouvinte 'data', o
          // que poe o socket em modo fluindo. Ele tira o ouvinte, mas o socket
          // continua fluindo -- e byte que chega sem ninguem ouvindo e
          // DESCARTADO. pause() manda o que vier para o buffer, de onde o
          // TLSSocket recolhe ao assumir o socket.
          sock.pause();
          // Bytes colados no fim da resposta do CONNECT. Contra um servidor TLS
          // isto e sempre vazio (ele espera o ClientHello antes de falar), mas
          // devolver ao buffer custa nada e evita um bug mudo se um dia deixar
          // de ser verdade.
          if (leftover && leftover.length) sock.unshift(leftover);
          // COTA: depois que o TLS assume o handle, o net.Socket nao emite mais
          // 'data' -- nao da para somar por chunk como a ponte do jogo faz. Os
          // contadores do proprio socket continuam somando, entao a conta fecha
          // uma vez so, no 'close'. Sao os bytes CIFRADOS, que e exatamente o
          // que atravessa o Webshare: contar o texto claro daria ~240B contra
          // ~4,5KB reais, porque o grosso de um login e a cadeia de certificado.
          sock.once('close', () => cotaSoma(p, (sock.bytesRead || 0) + (sock.bytesWritten || 0)));
          const t = tls.connect({
            socket: sock,
            // servername E host: o primeiro manda o SNI (sem ele o Cloudflare do
            // RubinOT nao serve o certificado certo) e a conferencia do nome usa
            // `servername || host`. Faltando os dois, o node cai no default
            // 'localhost' e TODO login morre com ERR_TLS_CERT_ALTNAME_INVALID.
            servername: host, host,
            // Explicito de proposito: o default ja e true, mas
            // NODE_TLS_REJECT_UNAUTHORIZED=0 no ambiente desligaria em silencio,
            // e o valor passado aqui vence a variavel. NUNCA trocar por false --
            // o dono do proxy esta no meio do caminho e um certificado forjado
            // entregaria a senha da conta a ele.
            rejectUnauthorized: true,
            // O https.Agent normal anuncia isto sozinho; sem agent, somos nos.
            // Sem ALPN o servidor pode negociar h2, que este cliente nao fala.
            ALPNProtocols: ['http/1.1']
          });
          // Cobre a janela entre devolver o socket e a requisicao adota-lo
          // (onSocket roda em nextTick). Passada a janela quem escuta e a
          // propria ClientRequest, e como o node embrulha este cb em once(),
          // esta chamada vira no-op em vez de erro duplo.
          t.once('error', e => cb(e));
          // O node so entrega os bytes do POST depois do handshake fechar, entao
          // ate aqui o RubinOT nao viu tentativa de login nenhuma -- nem falha de
          // CONNECT nem certificado invalido chegam a contar como tentativa.
          t.once('secureConnect', () => { fase = 'enviado'; });
          cb(null, t);
        },
        (err) => cb(new Error(`CONNECT ${p.host}:${p.port}: ${err}`)),
        LOGIN_CONNECT_TIMEOUT_MS);
    }
  }, onRes);
  fwd.on('error', e => onErr(motivoTimeout || e, fase));
  // Tunel que abre e emudece: o timeout do CONNECT ja passou e nao vale mais.
  // Sem isto a tela de login fica pendurada para sempre.
  fwd.setTimeout(LOGIN_REPLY_TIMEOUT_MS, () => {
    motivoTimeout = new Error(
      `sem resposta em ${Math.round(LOGIN_REPLY_TIMEOUT_MS / 1000)}s pelo proxy ${p.host}:${p.port}`);
    fwd.destroy(motivoTimeout);
  });
  fwd.write(body); fwd.end();
}

// ---------- Registro das conexoes vivas (para a pagina de status) ----------
let connSeq = 0;
const liveConns = new Map();
const recentConns = [];   // ultimas encerradas, so para contexto
const MAX_RECENT = 20;

// Login endpoints por regiao. O client pede POST /__login__/<tag>; a tag vem do
// entry correspondente na tabela Servers do init.lua.
//   rubinot    -> RubinOT Global/EU  (mundos Cellenium, Neutral, ...)
//   rubinot-br -> RubinOT BR         (mundos Grimoria, Serenian, ...)
// Os hosts/paths sao os mesmos que o client oficial usa (bin/config.otml:
// `host: https://loginex.rubinot.com.br/login-client`, `server: BRA`).
const LOGIN_ENDPOINTS = {
  'rubinot':    { host: 'login.rubinot.net',        path: '/login' },
  'rubinot-br': { host: 'loginex.rubinot.com.br',   path: '/login-client' }
};
const DEFAULT_LOGIN = 'rubinot';

// ---------- BR: tunel ExitLag ----------
// Os mundos BR nao devolvem IP real: a API retorna enderecos virtuais
// 1.2.3.X (id da maquina) + porta = slot do mundo. Esses IPs so existem
// dentro do tunel do ExitLag SDK que o client oficial carrega
// (bin/exitlag-sdk/lib/x86_64/exitlaghook.dll faz hook de connect()).
// Nao ha rota nem entrada em hosts, e o dominio esta atras de Cloudflare.
//
// Em vez de descobrir o IP real (que so o POP do ExitLag sabe resolver),
// entramos no tunel pela porta de tras: o hook abre um listener em
// 127.0.0.1 dentro do rubinot_dx.exe e o proprio client fala com ele em
// texto claro, precedido de um cabecalho tipo SOCKS de 7 bytes:
//
//     [u8 0x01][4B IP virtual][u16 porta big-endian]
//
// Depois disso o listener repassa byte a byte para o POP (envelope TLV
// tipo 0x09, campo 0x23 = payload intacto) e o POP resolve o destino.
// Verificado na captura rubinot_lo.pcapng: perna loopback = protocolo do
// jogo em claro, perna externa = mesmo payload dentro do TLV.
//
// Requisito: o rubinot_dx.exe precisa estar ABERTO (basta a tela de login,
// nao precisa logar) porque o listener vive dentro do processo dele.
const EXITLAG_VIRTUAL_RE = /^1\.2\.3\.\d+$/;

// Nome do mundo: o servidor BR tem um front-end que roteia por nome, entao
// logo apos o cabecalho o client manda "<Mundo>\n" antes do protocolo do
// jogo. Chave = "ip:porta". A tabela abaixo e o fallback; o mapa e
// reaprendido a cada login proxeado (ver learnWorlds()).
const BR_WORLDS = {
  '1.2.3.14:7172': 'Elysian',   '1.2.3.14:7192': 'Lunarian',
  '1.2.3.15:7172': 'Bellum',    '1.2.3.15:7192': 'Solarian',
  '1.2.3.16:7182': 'Belaria',   '1.2.3.16:7192': 'Vesperia',
  '1.2.3.17:7172': 'Neutral',   '1.2.3.17:7182': 'Mystian',
  '1.2.3.17:7192': 'Auroria',   '1.2.3.18:7172': 'Tenebrium',
  '1.2.3.18:7182': 'Spectrum',  '1.2.3.19:7172': 'Halorian',
  '1.2.3.19:7182': 'Divinian',  '1.2.3.19:7192': 'GrimoriaIV',
  '1.2.3.20:7172': 'Serenian',  '1.2.3.20:7182': 'GrimoriaIII',
  '1.2.3.20:7192': 'Etherian',  '1.2.3.29:7172': 'GrimoriaI',
  '1.2.3.29:7182': 'GrimoriaII'
};

// Le a lista de mundos da resposta de login e atualiza BR_WORLDS, para o
// mapa nao envelhecer quando o RubinOT abrir/mover mundos.
function learnWorlds(buf) {
  try {
    const j = JSON.parse(buf.toString('utf8'));
    const ws = (j.playdata && j.playdata.worlds) || j.worlds;
    if (!Array.isArray(ws)) return;
    let n = 0;
    for (const w of ws) {
      const ip = w.externaladdressprotected || w.externaladdress;
      const pt = w.externalportprotected || w.externalport;
      if (!ip || !pt || !w.name || !EXITLAG_VIRTUAL_RE.test(ip)) continue;
      const k = `${ip}:${pt}`;
      if (BR_WORLDS[k] !== w.name) { BR_WORLDS[k] = w.name; n++; }
    }
    if (n) console.log(`${ts()} mundos BR atualizados (${n} entradas)`);
  } catch (e) { /* resposta de erro/nao-JSON: mantem o fallback */ }
}

// Descobre a porta do listener do ExitLag: socket TCP em escuta em 127.0.0.1
// pertencente ao host do SDK. Procuramos primeiro o exitlagsdk.exe (que o proxy
// sobe sozinho) e, se nao houver, o rubinot_dx.exe -- se o client oficial
// estiver aberto, o tunel dele serve igual. Casamos pelo endereco remoto
// 0.0.0.0:0 em vez da palavra "LISTENING" para nao depender do idioma.
let exitlagPort = null;
// MULTI-INSTANCIA DO SDK (para "um IP por client" no BR).
//
// O exitlag_multi.ps1 sobe N copias do SDK com nomes proprios (exitlag_1.exe,
// exitlag_2.exe, ...), cada uma com seu listener local. O Proxifier casa regra
// por NOME DE PROCESSO, entao cada copia sai por um proxy diferente -- e e assim
// que cada client ganha um IP distinto mesmo no BR, onde o tunel e obrigatorio.
//
// Aqui descobrimos quais instancias existem e amarramos PORTA DO CLIENT ->
// INSTANCIA, em ordem estavel (a 1a porta usa exitlag_1, a 2a usa exitlag_2...).
// Estavel importa: se a associacao dancasse a cada relogin, o personagem trocaria
// de IP -- exatamente o padrao que a atribuicao grudenta de proxy evita.
// ---------------------------------------------------------------------------
// PROXIFIER: o proxy que este processo NAO ve.
//
// Ate agora a tela dizia, para o mundo BR, "PROXY NAO APLICAVEL". Isso era
// verdade enquanto o SDK do ExitLag falava direto com o POP. Com o Proxifier
// configurado deixou de ser: quem sai para a internet e o PROCESSO do SDK, e o
// Proxifier o intercepta por NOME DE EXECUTAVEL e o joga dentro de um proxy do
// Webshare. O Node continua sem ver nada disso -- ele so entrega os bytes ao
// listener local do SDK -- mas os bytes saem por proxy do mesmo jeito.
//
// Duas consequencias, e a segunda e a que importa de verdade:
//   1. a conexao BR ESTA atras de proxy, e a tela afirmava o contrario;
//   2. esses bytes CONSOMEM a cota de 1 GB e ninguem os contava. Como o limite
//      e a SOMA de todos os proxies, um contador que ignora o trafego do jogo
//      BR erra justamente para baixo -- o erro mais caro possivel aqui, porque
//      da a sensacao de folga que nao existe.
//
// Lemos o perfil ATIVO do Proxifier (o mesmo XML que o app usa, nao uma copia)
// e montamos o mapa executavel -> proxy. Cache de 15s: cada leitura mexe em
// registro + disco e o snapshot da tela roda a cada 2s.
const PROXIFIER_TTL = 15000;
let pxfCache = { em: 0, dados: null };

function proxifierEstado() {
  const agora = Date.now();
  if (pxfCache.dados && agora - pxfCache.em < PROXIFIER_TTL) return pxfCache.dados;
  const d = { rodando: false, perfil: null, porApp: new Map(), erro: null };
  try {
    const tl = execSync('tasklist /FI "IMAGENAME eq Proxifier.exe" /FO CSV /NH', { encoding: 'latin1' });
    d.rodando = /Proxifier\.exe/i.test(tl);
  } catch (e) { /* sem tasklist: segue sem saber, melhor que derrubar */ }
  try {
    const reg = execSync('reg query "HKCU\\Software\\Initex\\Proxifier\\Settings" /v ActiveProfile4',
                         { encoding: 'latin1' });
    const m = reg.match(/ActiveProfile4\s+REG_SZ\s+(.+)/i);
    if (m) d.perfil = m[1].trim();
  } catch (e) { /* chave ausente = o app nunca rodou */ }

  // IMPORTANTE: e o perfil ATIVO que vale. Ler o ExitLag.ppx quando o ativo e
  // outro faria a tela afirmar um proxy que nao esta em uso -- de novo o erro
  // de dizer que ha protecao onde nao ha.
  if (d.perfil) {
    try {
      const arq = (process.env.APPDATA || '') + '\\Proxifier4\\Profiles\\' + d.perfil + '.ppx';
      const xml = fs.readFileSync(arq, 'utf8');
      const proxies = new Map();
      const rxP = /<Proxy\s+id="(\d+)"[^>]*>([\s\S]*?)<\/Proxy>/gi;
      let m;
      while ((m = rxP.exec(xml))) {
        const corpo  = m[2];
        const host   = (corpo.match(/<Address>([^<]+)<\/Address>/i) || [])[1];
        const porta  = (corpo.match(/<Port>(\d+)<\/Port>/i) || [])[1];
        const rotulo = (corpo.match(/<Label>([^<]*)<\/Label>/i) || [])[1] || '';
        if (host && porta) proxies.set(m[1], { host: host.trim(), port: parseInt(porta, 10), label: rotulo.trim() });
      }
      // No Proxifier a PRIMEIRA regra que casa e a que vale -- por isso o
      // has() abaixo nao sobrescreve: preserva a precedencia do app.
      const rxR = /<Rule\s+enabled="true"[^>]*>([\s\S]*?)<\/Rule>/gi;
      while ((m = rxR.exec(xml))) {
        const corpo = m[1];
        const acao  = corpo.match(/<Action\s+type="Proxy">(\d+)<\/Action>/i);
        const apps  = corpo.match(/<Applications>([^<]+)<\/Applications>/i);
        if (!acao || !apps) continue;
        const pxy = proxies.get(acao[1]);
        if (!pxy) continue;
        for (const app of apps[1].split(';').map(x => x.trim().toLowerCase()).filter(Boolean))
          if (!d.porApp.has(app)) d.porApp.set(app, pxy);
      }
    } catch (e) { d.erro = e.message; }
  }
  pxfCache = { em: agora, dados: d };
  return d;
}

// Qual proxy o Proxifier aplica a ESTE executavel (null = nenhum).
function proxifierProxyDe(exe) {
  const st = proxifierEstado();
  if (!st.rodando || !st.porApp.size) return null;
  const p = st.porApp.get(String(exe || '').toLowerCase());
  if (!p) return null;
  // Se for um proxy da nossa propria lista, usa o MESMO rotulo de pais, para a
  // tela nao mostrar dois nomes diferentes para o mesmo endereco.
  const conhecido = PROXIES.find(x => x.host === p.host && x.port === p.port);
  return { host: p.host, port: p.port,
           country: (conhecido && conhecido.country) || p.label || 'Proxifier' };
}

function listarInstanciasExitlag() {
  const out = [];
  try {
    const tl = execSync('tasklist /FO CSV /NH', { encoding: 'latin1' });
    const alvo = /"(exitlag_\d+\.exe|exitlagsdk\.exe|rubinot_dx\.exe)","(\d+)"/gi;
    const pids = Array.from(tl.matchAll(alvo)).map(m => ({ nome: m[1], pid: m[2] }));
    if (!pids.length) return out;
    const ns = execSync('netstat -ano -p tcp', { encoding: 'latin1' });
    const porPid = new Map();
    for (const line of ns.split('\n')) {
      const m = line.match(/^\s*TCP\s+127\.0\.0\.1:(\d+)\s+0\.0\.0\.0:0\s+\S+\s+(\d+)\s*$/);
      if (m && !porPid.has(m[2])) porPid.set(m[2], parseInt(m[1], 10));
    }
    for (const { nome, pid } of pids) {
      const porta = porPid.get(pid);
      if (porta) out.push({ nome, pid: parseInt(pid, 10), porta });
    }
    // Ordem estavel: exitlag_1, exitlag_2, ... e o original por ultimo.
    out.sort((a, b) => {
      const na = (a.nome.match(/_(\d+)\./) || [0, 999])[1];
      const nb = (b.nome.match(/_(\d+)\./) || [0, 999])[1];
      return Number(na) - Number(nb);
    });
  } catch (e) { console.log(`${ts()} listarInstanciasExitlag: ${e.message}`); }
  return out;
}

// Porta do tunel para ESTE client. Com varias instancias, distribui por ordem
// da porta local; com uma so, todos usam ela (comportamento antigo).
// Devolve a INSTANCIA (nao so a porta): o nome do executavel e o que amarra a
// conexao a uma regra do Proxifier, e portanto ao proxy e a cota.
function instanciaTunelPara(localPort, querProxy) {
  let inst = listarInstanciasExitlag();
  if (!inst.length) return null;

  // O CHECKBOX DO CLIENT TEM DE VALER TAMBEM NA ROTA DO TUNEL.
  //
  // O Proxifier casa regra por NOME DE EXECUTAVEL -- ele nao sabe nada do que o
  // client pediu. Entao, com uma instancia so do SDK, desmarcar o proxy nao
  // mudava nada: a conexao saia proxificada do mesmo jeito, porque quem decide
  // e a regra do perfil, nao o Node. Foi exatamente isso que aconteceu com o
  // Lucas em 07/08 -- conta entrou pelo proxy sem ele ter marcado.
  //
  // A correcao e escolher a INSTANCIA conforme o pedido: instancia mapeada no
  // perfil quando ele quer proxy, instancia SEM regra quando ele quer saida
  // direta. Se nao existir a do tipo pedido, NAO caimos na outra caladamente --
  // o chamador avisa na tela, porque sair por um IP que o usuario nao pediu e
  // pior do que nao conectar.
  const mapeada = i => !!proxifierProxyDe(i.nome);
  const doTipo = inst.filter(i => querProxy ? mapeada(i) : !mapeada(i));
  if (!doTipo.length) return { faltaTipo: true, querProxy };
  inst = doTipo;

  if (inst.length === 1) return inst[0];
  const idx = Math.max(0, boundPorts.indexOf(localPort));
  const escolhida = inst[idx % inst.length];
  console.log(`${ts()} porta ${localPort} -> tunel ${escolhida.nome} (pid ${escolhida.pid}, ` +
              `listener ${escolhida.porta})`);
  return escolhida;
}

function findExitlagPort(force) {
  if (exitlagPort && !force) return exitlagPort;
  try {
    let pids = [];
    for (const exe of ['exitlagsdk.exe', 'rubinot_dx.exe']) {
      const tl = execSync(`tasklist /FI "IMAGENAME eq ${exe}" /FO CSV /NH`, { encoding: 'latin1' });
      const re = new RegExp(`"${exe.replace('.', '\\.')}","(\\d+)"`, 'gi');
      pids = pids.concat(Array.from(tl.matchAll(re)).map(m => m[1]));
    }
    if (!pids.length) return (exitlagPort = null);
    const ns = execSync('netstat -ano -p tcp', { encoding: 'latin1' });
    for (const line of ns.split('\n')) {
      const m = line.match(/^\s*TCP\s+127\.0\.0\.1:(\d+)\s+0\.0\.0\.0:0\s+\S+\s+(\d+)\s*$/);
      if (m && pids.indexOf(m[2]) >= 0) return (exitlagPort = parseInt(m[1], 10));
    }
  } catch (e) { console.log(`${ts()} findExitlagPort: ${e.message}`); }
  return (exitlagPort = null);
}

// O tunel do ExitLag nao e servico: vive dentro de um processo e some junto com
// ele. Mas NAO precisa ser o jogo: o proprio SDK vem com um host autonomo,
// bin/exitlag-sdk/bin/x86_x64/exitlagsdk.exe, que o proxy sobe sozinho.
//
//   exitlagsdk.exe --dll <exitlag.dll> --apikey <chave> --mode hook
//
// Em modo "hook" ele carrega o exitlaghook.dll no proprio processo e abre o
// MESMO listener loopback que o rubinot_dx.exe abria -- e ai qualquer processo
// pode usar, inclusive este proxy. Leva ~25-30s para autenticar no backend do
// ExitLag e medir os POPs (Lisbon01 / SaoPaulo06) antes de abrir a porta.
//
// Por que nao o modo "wfp" (o default): ele filtra no nivel do sistema via
// NFSDK, o que seria ainda melhor (a regra PROXIFY do backend casa so por porta
// de destino, sem filtro de processo), mas exige o driver de kernel do
// NetFilter e privilegio de admin -- sem isso morre com
// "nf_init failed, status=-1".
//
// A apikey e a do proprio RubinOT, extraida do rubinot_dx.exe: e a mesma que o
// client oficial usa para o mesmo tunel.
const SDK_DIR = process.env.EXITLAG_SDK_DIR ||
  'C:\\Program Files (x86)\\RubinOT 2.0\\bin\\exitlag-sdk';
const SDK_EXE = path.join(SDK_DIR, 'bin', 'x86_x64', 'exitlagsdk.exe');
const SDK_DLL = path.join(SDK_DIR, 'lib', 'x86_64', 'exitlag.dll');
// A apikey padrao e a mesma distribuida no client oficial do RubinOT (rubinot_dx.exe).
// Pode ser sobrescrita via variavel de ambiente: set EXITLAG_APIKEY=<chave>
const SDK_APIKEY = process.env.EXITLAG_APIKEY || 'cc697e10-2ebb-41bf-8028-a56302c54c40';
if (!SDK_APIKEY)
  console.log(`${ts()} AVISO: EXITLAG_APIKEY nao definida -- o tunel do ExitLag (mundo BR) nao vai subir`);
const AUTOLAUNCH = process.env.NO_AUTOLAUNCH !== '1';
const AUTOLAUNCH_TIMEOUT = parseInt(process.env.AUTOLAUNCH_TIMEOUT || '90000', 10);
let launching = null;

function sdkRunning() {
  try {
    const tl = execSync('tasklist /FI "IMAGENAME eq exitlagsdk.exe" /FO CSV /NH', { encoding: 'latin1' });
    return /"exitlagsdk\.exe"/i.test(tl);
  } catch (e) { return false; }
}

// Devolve a porta do tunel, subindo o client oficial se preciso. Uma unica
// tentativa de subida por vez: varias conexoes simultaneas compartilham a mesma
// promessa em vez de abrir varios clients.
function ensureExitlagPort() {
  const found = findExitlagPort(true);
  if (found) return Promise.resolve(found);
  if (!AUTOLAUNCH) return Promise.resolve(null);
  if (launching) return launching;

  launching = (async () => {
    if (!fs.existsSync(SDK_EXE) || !fs.existsSync(SDK_DLL)) {
      console.log(`${ts()} autolaunch: SDK do ExitLag nao encontrado em "${SDK_DIR}" ` +
                  `(ajuste com EXITLAG_SDK_DIR=...)`);
      return null;
    }
    if (!sdkRunning()) {
      console.log(`${ts()} autolaunch: subindo o exitlagsdk.exe (modo hook) -- ~30s ate o tunel abrir`);
      try {
        spawn(SDK_EXE, ['--dll', SDK_DLL, '--apikey', SDK_APIKEY,
                        '--mode', 'hook', '--console-log', 'true'],
              { cwd: SDK_DIR, detached: true, stdio: 'ignore' }).unref();
      } catch (e) {
        console.log(`${ts()} autolaunch falhou: ${e.message}`);
        return null;
      }
    } else {
      console.log(`${ts()} autolaunch: exitlagsdk.exe ja esta rodando, aguardando o tunel subir`);
    }
    const deadline = Date.now() + AUTOLAUNCH_TIMEOUT;
    while (Date.now() < deadline) {
      await new Promise(r => setTimeout(r, 700));
      const p = findExitlagPort(true);
      if (p) {
        console.log(`${ts()} autolaunch: tunel pronto em 127.0.0.1:${p}`);
        return p;
      }
    }
    console.log(`${ts()} autolaunch: o tunel nao apareceu em ${Math.round(AUTOLAUNCH_TIMEOUT / 1000)}s`);
    return null;
  })().finally(() => { launching = null; });

  return launching;
}

// Captura do socket de jogo: grava os primeiros frames de cada direcao em hex
// para comparar o pacote que o C++ (GameRubinotProtocol) monta com o do
// test_cellenium_v4.js, que loga de verdade. WIRE_LOG=0 desliga.
const WIRE_LOG_PATH = 'C:/dev/cellenium_wire.log';
const WIRE_LOG = process.env.WIRE_LOG !== '0';
const WIRE_MAX_C2S = 3000;       // envios do client: loga tudo (sao pequenos)
// Recebidos: normalmente so o inicio, senao explode. Subido para investigar a
// troca de andar (0xBE/0xBF), que precisa de mensagens do meio da sessao.
const WIRE_MAX_S2C = parseInt(process.env.WIRE_MAX_S2C || '40', 10);
const WIRE_MAX_BYTES = 512;      // hex truncado neste tamanho

// WIRE_RAW=1 grava tambem os bytes CRUS de cada direcao em dois .bin. O log de
// texto trunca em 512B, o que serve para olhar a olho mas nao para remontar o
// stream e decifrar (XTEA + inflate precisam da mensagem inteira). Os .bin sao
// a fonte para C:/dev/analyze_floorchange.js.
const WIRE_RAW = process.env.WIRE_RAW === '1';
const WIRE_RAW_S2C = 'C:/dev/wire_s2c.bin';
const WIRE_RAW_C2S = 'C:/dev/wire_c2s.bin';
if (WIRE_RAW) {
  try { fs.unlinkSync(WIRE_RAW_S2C); } catch (e) {}
  try { fs.unlinkSync(WIRE_RAW_C2S); } catch (e) {}
  console.log(`${ts()} WIRE_RAW ligado -> ${WIRE_RAW_S2C} / ${WIRE_RAW_C2S}`);
}

function wire(tag, dir, buf, n) {
  if (WIRE_RAW) {
    try { fs.appendFileSync(dir === 'C->S' ? WIRE_RAW_C2S : WIRE_RAW_S2C, buf); } catch (e) {}
  }
  if (!WIRE_LOG || n > (dir === 'C->S' ? WIRE_MAX_C2S : WIRE_MAX_S2C)) return;
  const hex = buf.slice(0, WIRE_MAX_BYTES).toString('hex');
  const more = buf.length > WIRE_MAX_BYTES ? ` ...+${buf.length - WIRE_MAX_BYTES}B` : '';
  fs.appendFileSync(WIRE_LOG_PATH,
    `${ts()} ${tag} ${dir} #${n} ${buf.length}B ${hex}${more}\n`);
}

const MIME = {
  '.html': 'text/html', '.js': 'application/javascript', '.wasm': 'application/wasm',
  '.data': 'application/octet-stream', '.css': 'text/css', '.json': 'application/json',
  '.png': 'image/png', '.map': 'application/json'
};
function ts() { return new Date().toISOString(); }

// ---------- WebSocket frame helpers ----------
const GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';
function acceptKey(key) { return crypto.createHash('sha1').update(key + GUID).digest('base64'); }
function sendFrame(sock, data, opcode) {
  opcode = opcode || 0x2;
  const len = data.length;
  let header;
  if (len < 126) header = Buffer.from([0x80 | opcode, len]);
  else if (len < 65536) { header = Buffer.alloc(4); header[0] = 0x80 | opcode; header[1] = 126; header.writeUInt16BE(len, 2); }
  else { header = Buffer.alloc(10); header[0] = 0x80 | opcode; header[1] = 127; header.writeBigUInt64BE(BigInt(len), 2); }
  sock.write(Buffer.concat([header, data]));
}
function parseFrames(buf, onFrame) {
  let offset = 0;
  while (offset + 2 <= buf.length) {
    const b1 = buf[offset + 1];
    const opcode = buf[offset] & 0x0f;
    const masked = (b1 & 0x80) !== 0;
    let len = b1 & 0x7f;
    let cur = offset + 2;
    if (len === 126) { if (cur + 2 > buf.length) break; len = buf.readUInt16BE(cur); cur += 2; }
    else if (len === 127) { if (cur + 8 > buf.length) break; len = Number(buf.readBigUInt64BE(cur)); cur += 8; }
    let mask = null;
    if (masked) { if (cur + 4 > buf.length) break; mask = buf.slice(cur, cur + 4); cur += 4; }
    if (cur + len > buf.length) break;
    let payload = buf.slice(cur, cur + len);
    if (masked) { const u = Buffer.alloc(len); for (let i = 0; i < len; i++) u[i] = payload[i] ^ mask[i & 3]; payload = u; }
    onFrame(opcode, payload);
    offset = cur + len;
  }
  return buf.slice(offset);
}

// ---------- Pagina de status ----------
const boundPorts = [];
const START_TIME = Date.now();

// PING DOS PROXIES (aperto de mao TCP).
//
// Por que sonda ATIVA e nao medicao de passagem: na rota 'tunel' quem abre a
// conexao com o proxy e o Proxifier, dentro do processo do SDK -- este processo
// nunca ve esse CONNECT e portanto nao tem o que cronometrar. A unica forma de
// ter o numero nas duas rotas e medir por fora.
//
// Medimos so o aperto de mao TCP e fechamos: nao ha CONNECT nem trafego de
// payload, entao isto NAO consome cota do Webshare (a cota conta bytes
// proxificados, e aqui nenhum byte atravessa). E o numero e exatamente o que
// interessa -- a latencia ate o proxy, que e a parcela que o desvio adiciona.
//
// So mede quem esta EM USO ou atribuido a alguma conexao viva: sondar os dez o
// tempo todo abriria conexao a toa em servidor de terceiro.
function medirPingProxy(pxy) {
  return new Promise(resolve => {
    const t0 = Date.now();
    const s = net.connect({ host: pxy.host, port: pxy.port });
    let fim = false;
    const acaba = (ms) => {
      if (fim) return; fim = true;
      try { s.destroy(); } catch (e) {}
      pxy.pingMs = ms; pxy.pingEm = Date.now();
      resolve(ms);
    };
    s.setTimeout(5000, () => acaba(null));
    s.on('connect', () => acaba(Date.now() - t0));
    s.on('error', () => acaba(null));
  });
}

const PING_INTERVALO = 30000;
function pingRodada() {
  const emUso = new Set();
  for (const c of liveConns.values()) {
    if (c.closedAt) continue;
    if (c.proxy) emUso.add(c.proxy.host + ':' + c.proxy.port);
    if (c.tunelProxy) emUso.add(c.tunelProxy.host + ':' + c.tunelProxy.port);
  }
  for (const p of PROXIES) {
    const k = p.host + ':' + p.port;
    if (p.live > 0 || emUso.has(k)) medirPingProxy(p);
  }
}
setInterval(pingRodada, PING_INTERVALO).unref?.();

// Uma rodada COMPLETA na subida. Sem ela a coluna fica "-" ate alguem conectar,
// porque a rodada periodica so mede proxy em uso -- e o numero mais util e
// justamente o comparativo entre todos, para escolher qual usar. Sao 10 apertos
// de mao uma unica vez, escalonados para nao abrir tudo no mesmo instante.
setTimeout(() => {
  PROXIES.forEach((p, i) => setTimeout(() => medirPingProxy(p), i * 300));
}, 1500);

function connView(c) {
  const now = Date.now();
  return {
    id: c.id,
    localPort: c.localPort,
    character: c.character || '',
    world: c.world || '',
    dest: c.dest,
    route: c.route,
    note: c.note,
    warn: !!c.warn,
    connected: !!c.connectedAt,
    // A rota 'tunel' tambem tem proxy -- so que aplicado pelo Proxifier, fora
    // deste processo. Mostrar em branco ali era o que fazia a tela parecer
    // dizer "voce esta sem proxy" justamente quando o BR estava com um.
    proxy: c.proxy ? `${c.proxy.host}:${c.proxy.port}`
         : (c.tunelProxy ? `${c.tunelProxy.host}:${c.tunelProxy.port}` : ''),
    proxyCountry: c.proxy ? c.proxy.country
                : (c.tunelProxy ? c.tunelProxy.country + ' · Proxifier' : ''),
    // Latencia ate o proxy que ESTA conexao usa (null enquanto nao mediu).
    proxyPingMs: c.proxy ? (c.proxy.pingMs ?? null)
               : (c.tunelProxy ? (c.tunelProxy.pingMs ?? null) : null),
    // Ha quanto tempo ESTA CONEXAO esta de pe.
    connAgeMs: (c.closedAt || now) - (c.connectedAt || c.openedAt),
    // Ha quanto tempo ESTE PROXY esta atribuido a esta porta (atravessa
    // reconexoes -- e este o relogio que precisa ficar longe das 48h).
    proxyAgeMs: c.proxySince ? (now - c.proxySince) : 0,
    // Quanto falta para os ~48h do Webshare derrubarem ESTE tunel. O relogio e
    // o do CONNECT, nao o da atribuicao: cada reconexao abre um CONNECT novo e
    // zera isto -- que e exatamente por que reconectar resolve o problema.
    // -1 = nao se aplica (conexao direta, tunel do ExitLag, ou ja encerrada).
    sessionLeftMs: (c.route === 'proxy' && c.connectedAt && !c.closedAt)
      ? Math.max(0, PROXY_SESSION_MAX_MS - (now - c.connectedAt)) : -1,
    up: c.up, down: c.down,
    closed: !!c.closedAt
  };
}

function statusSnapshot() {
  const now = Date.now();
  const conns = Array.from(liveConns.values()).map(connView)
    .sort((a, b) => a.localPort - b.localPort || a.id - b.id);
  const proxies = PROXIES.map(p => ({
    host: p.host, port: p.port, country: p.country,
    live: p.live, totalConns: p.totalConns, fails: p.fails,
    bytes: cota.porProxy[p.host + ':' + p.port] || 0,
    pingMs: p.pingMs ?? null,
    lastError: p.lastError,
    cooldownLeftMs: Math.max(0, p.cooldownUntil - now),
    state: p.live > 0 ? 'em uso' : (p.cooldownUntil > now ? 'falhou' : 'livre'),
    // Idade da atribuicao mais antiga deste proxy (o relogio das 48h).
    leaseAgeMs: Math.max(0, ...Array.from(leases.values())
      .filter(l => l.proxy.id === p.id).map(l => now - l.since), 0)
  }));
  const leaseRows = Array.from(leases.entries()).map(([port, l]) => ({
    localPort: port, proxy: `${l.proxy.host}:${l.proxy.port}`, country: l.proxy.country,
    ageMs: now - l.since, conns: l.conns,
    rotatesInMs: Math.max(0, PROXY_MAX_AGE_MS - (now - l.since))
  })).sort((a, b) => a.localPort - b.localPort);

  return {
    tunelInstancias: listarInstanciasExitlag(),
    proxifier: (() => {
      const st = proxifierEstado();
      return { rodando: st.rodando, perfil: st.perfil,
               apps: Array.from(st.porApp.entries()).map(([app, p]) =>
                 ({ app, proxy: `${p.host}:${p.port}`, rotulo: p.label })),
               erro: st.erro };
    })(),
    cota: cotaView(),
    now, uptimeMs: now - START_TIME,
    proxyEnabled: PROXY_ENABLED,
    maxAgeMs: PROXY_MAX_AGE_MS,
    cooldownMs: PROXY_FAIL_COOLDOWN_MS,
    connectTimeoutMs: PROXY_CONNECT_TIMEOUT_MS,
    ports: { configured: PORTS, bound: boundPorts.slice() },
    summary: {
      live: conns.length,
      viaProxy: conns.filter(c => c.route === 'proxy').length,
      direct: conns.filter(c => c.route === 'direta').length,
      tunnel: conns.filter(c => c.route === 'tunel').length,
      warnings: conns.filter(c => c.warn).length,
      proxiesTotal: proxies.length,
      proxiesInUse: proxies.filter(p => p.state === 'em uso').length,
      proxiesFailed: proxies.filter(p => p.state === 'falhou').length,
      proxiesFree: proxies.filter(p => p.state === 'livre').length
    },
    conns, proxies, leases: leaseRows,
    recent: recentConns.map(connView)
  };
}

const STATUS_HTML = `<!doctype html><html lang="pt-BR"><head>
<meta charset="utf-8"><title>cellenium-local-proxy — status</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
 body{background:#14161a;color:#dfe3e8;font:13px/1.5 Consolas,Menlo,monospace;margin:0;padding:18px}
 h1{font-size:16px;margin:0 0 4px}h2{font-size:13px;margin:22px 0 6px;color:#9fb4c7}
 .sub{color:#7e8a96;font-size:11px;margin-bottom:14px}
 .cards{display:flex;flex-wrap:wrap;gap:10px;margin-bottom:6px}
 .card{background:#1c2027;border:1px solid #2b323c;border-radius:6px;padding:8px 12px;min-width:104px}
 .card b{display:block;font-size:19px;color:#fff;font-weight:600}
 .card span{font-size:10px;color:#8d99a6;text-transform:uppercase;letter-spacing:.04em}
 .wrap{overflow-x:auto;border:1px solid #2b323c;border-radius:6px}
 table{border-collapse:collapse;width:100%;min-width:900px}
 th,td{padding:6px 9px;text-align:left;border-bottom:1px solid #262c35;white-space:nowrap}
 th{background:#1c2027;color:#9fb4c7;font-weight:600;font-size:11px;text-transform:uppercase}
 tr:last-child td{border-bottom:0}
 .pill{display:inline-block;padding:1px 7px;border-radius:9px;font-size:11px}
 .p-proxy{background:#123524;color:#65d99a}.p-direta{background:#3a2a12;color:#f0b357}
 .p-tunel{background:#122a3a;color:#5ab6e8}.p-pendente{background:#2a2a2a;color:#999}
 .warn{color:#ff9d7a}.muted{color:#7e8a96}.ok{color:#65d99a}
 .banner{background:#3a1c1c;border:1px solid #6b2f2f;color:#ffb3a0;padding:9px 12px;border-radius:6px;margin-bottom:12px}
 .note{font-size:11px}
 .btn{background:#204a33;color:#8ee0ad;border:1px solid #2f6b49;border-radius:4px;padding:5px 11px;cursor:pointer;font:inherit}
 .btn:hover{background:#2a5f42}
 .btn:disabled{opacity:.5;cursor:default}
 #cofre input,#cofre select{background:#1c2027;color:#dfe3e8;border:1px solid #2b323c;border-radius:4px;padding:6px 8px;font:inherit}
 .btn.danger{background:#4a2020;color:#ffb3a0;border-color:#6b2f2f}
 .btn.danger:hover{background:#5f2a2a}
 #conf{background:#1c2027;border:1px solid #6b2f2f;border-radius:6px;padding:10px 12px;margin:8px 0}
</style></head><body>
<h1>cellenium-local-proxy — status</h1>
<div class="sub" id="sub">carregando…</div>
<div id="banners"></div>
<div class="cards" id="cards"></div>
<div id="cotaCard" style="background:#1c2027;border:1px solid #2b323c;border-radius:6px;padding:10px 12px;margin:8px 0 4px"></div>
<h2>Conexoes ativas</h2><div class="wrap"><table id="conns"></table></div>
<h2>Atribuicao de proxy por porta (o relogio das 48h)</h2><div class="wrap"><table id="leases"></table></div>
<h2>Lista de proxies</h2><div class="wrap"><table id="proxies"></table></div>
<h2>Cofre de contas &mdash; <span class="muted note">cifrado em disco (AES-256-GCM + scrypt); a senha-mestra nunca e gravada</span></h2>
<div id="cofre" class="wrap" style="padding:10px">
  <div id="cofreTranca" style="display:flex;gap:8px;flex-wrap:wrap;align-items:center">
    <input id="mestra" type="password" placeholder="senha-mestra" autocomplete="new-password"
      style="background:#1c2027;color:#dfe3e8;border:1px solid #2b323c;border-radius:4px;padding:6px 9px;min-width:190px">
    <button class="btn" onclick="cofreAbrir()">Destrancar</button>
    <button class="btn" onclick="cofreFechar()">Trancar</button>
    <span id="cofremsg" class="muted note"></span>
  </div>
  <div id="cofreCorpo" style="display:none;margin-top:10px">
    <div style="display:flex;gap:6px;flex-wrap:wrap;align-items:center;margin-bottom:8px">
      <input id="cRotulo" placeholder="apelido" style="width:120px">
      <input id="cConta"  placeholder="conta / login" style="width:150px">
      <input id="cSenha"  type="password" placeholder="senha" autocomplete="new-password" style="width:130px">
      <input id="cEmail" list="emailsSug" placeholder="e-mail" style="width:190px" title="escolha um temporario ou digite qualquer e-mail">
      <datalist id="emailsSug"></datalist>
      <input id="cEmailSenha" type="password" placeholder="senha do e-mail" autocomplete="new-password" style="width:140px">
      <input id="cMundo"  placeholder="mundo" style="width:110px">
      <button class="btn" onclick="cofreSalvar()">Salvar conta</button>
      <span id="cofreedit" class="muted note"></span>
    </div>
    <div id="cofreconf"></div>
    <div class="wrap"><table id="contas"></table></div>
  </div>
</div>
<h2>Descartaveis (e-mail / telefone) &mdash; <span class="muted note">saem pelo SEU IP, nunca pelo pool de proxies</span></h2>
<div id="desc" class="wrap" style="padding:10px">
  <div style="display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:8px">
    <button class="btn" onclick="mailNovo()">Criar e-mail temporario</button>
    <select id="caixas" onchange="mailInbox()" style="background:#1c2027;color:#dfe3e8;border:1px solid #2b323c;border-radius:4px;padding:5px"></select>
    <button class="btn" onclick="mailInbox()">Atualizar caixa</button>
    <button class="btn danger" onclick="mailApagar()">Excluir caixa</button>
    <button class="btn" onclick="prepararCadastro()" title="gera a senha, guarda no cofre e deixa tudo pronto para colar no site">Preparar cadastro</button>
    <span id="mailmsg" class="muted note"></span>
  </div>
  <div id="confbox"></div>
  <div id="cadbox"></div>
  <div class="wrap"><table id="inbox"></table></div>
  <div id="corpo" class="note" style="margin-top:8px;white-space:pre-wrap;color:#b9c4cf;max-height:220px;overflow:auto"></div>
  <hr style="border:0;border-top:1px solid #2b323c;margin:14px 0">
  <div style="display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:8px">
    <button class="btn" onclick="smsNums()">Buscar numeros (crawler)</button>
    <select id="nums" onchange="smsCaixa()" style="background:#1c2027;color:#dfe3e8;border:1px solid #2b323c;border-radius:4px;padding:5px;max-width:220px"></select>
    <button class="btn" onclick="smsCaixa()">Ver SMS</button>
    <button class="btn" id="btnmon" onclick="smsMonitor()">Monitorar (auto)</button>
    <button class="btn" onclick="smsSites()">Outros sites</button>
    <span id="smsmsg" class="muted note"></span>
  </div>
  <div id="smsbox" class="note" style="white-space:pre-wrap;color:#b9c4cf;max-height:200px;overflow:auto"></div>
</div>
<h2>Ultimas encerradas</h2><div class="wrap"><table id="recent"></table></div>
<script>
function esc(s){return String(s==null?'':s).replace(/[&<>"]/g,function(c){
 return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c];});}
function pingTxt(ms){
 if(ms===null||ms===undefined)return ' <span class="muted">(ping: -)</span>';
 var cor=ms<150?'#4a9d6a':(ms<400?'#f0b357':'#e05a5a');
 return ' <b style="color:'+cor+'">'+ms+'ms</b>';}
function dur(ms){ms=Math.max(0,ms|0);var s=Math.floor(ms/1000);
 var d=Math.floor(s/86400),h=Math.floor(s%86400/3600),m=Math.floor(s%3600/60),x=s%60;
 if(d)return d+'d '+h+'h';if(h)return h+'h '+m+'m';if(m)return m+'m '+x+'s';return x+'s';}
function bytes(n){if(n<1024)return n+' B';if(n<1048576)return (n/1024).toFixed(1)+' KB';
 return (n/1048576).toFixed(1)+' MB';}
function tbl(el,cols,rows){var h='<tr>';for(var i=0;i<cols.length;i++)h+='<th>'+esc(cols[i])+'</th>';
 h+='</tr>';if(!rows.length){h+='<tr><td class="muted" colspan="'+cols.length+'">(vazio)</td></tr>';}
 for(var r=0;r<rows.length;r++){h+='<tr>';for(var c=0;c<rows[r].length;c++)h+='<td>'+rows[r][c]+'</td>';h+='</tr>';}
 document.getElementById(el).innerHTML=h;}
function routePill(r){return '<span class="pill p-'+esc(r)+'">'+esc(r)+'</span>';}
function charCell(c){return c.character?esc(c.character):'<span class="muted">(nao informado)</span>';}
function render(d){
 document.getElementById('sub').innerHTML='no ar ha '+dur(d.uptimeMs)+
  ' &middot; portas escutando: '+(d.ports.bound.join(', ')||'nenhuma')+
  ' &middot; rodizio proativo a cada '+dur(d.maxAgeMs)+
  ' &middot; atualiza sozinho a cada 2s'+
  (d.proxyEnabled?'':' &middot; <span class="warn">Webshare desativado (direto)</span>');
 var b='';
 var warned=d.conns.filter(function(c){return c.warn;});
 for(var i=0;i<warned.length;i++)
  b+='<div class="banner">porta '+warned[i].localPort+' — '+
     (warned[i].character?esc(warned[i].character):'personagem nao informado')+': '+esc(warned[i].note)+'</div>';
 document.getElementById('banners').innerHTML=b;
 var s=d.summary,cards=[['conexoes',s.live],['por proxy',s.viaProxy],['diretas',s.direct],
  ['via exitlag',s.tunnel],['proxies em uso',s.proxiesInUse],['livres',s.proxiesFree],
  ['falhos',s.proxiesFailed],['avisos',s.warnings]];
 var ch='';for(var i=0;i<cards.length;i++)
  ch+='<div class="card"><b'+(cards[i][0]==='avisos'&&cards[i][1]?' class="warn"':'')+'>'+
      cards[i][1]+'</b><span>'+cards[i][0]+'</span></div>';
 document.getElementById('cards').innerHTML=ch;
 tbl('conns',['porta','personagem','mundo','destino','rota','proxy (pais)','conectado ha',
   'proxy em uso ha','cai por idade em','enviado','recebido','observacao'],
  d.conns.map(function(c){return [c.localPort,charCell(c),esc(c.world||'-'),esc(c.dest),
   routePill(c.route),
   c.proxy?esc(c.proxy)+' <span class="muted">('+esc(c.proxyCountry)+')</span>'+pingTxt(c.proxyPingMs)
          :'<span class="muted">-</span>',
   c.connected?dur(c.connAgeMs):'<span class="muted">conectando…</span>',
   c.proxyAgeMs?dur(c.proxyAgeMs):'<span class="muted">-</span>',
   c.sessionLeftMs<0?'<span class="muted">-</span>'
    :'<span class="'+(c.sessionLeftMs<3600000?'warn':'muted')+'">'+dur(c.sessionLeftMs)+'</span>',
   bytes(c.up),bytes(c.down),
   '<span class="note '+(c.warn?'warn':'muted')+'">'+esc(c.note||'-')+'</span>'];}));
 tbl('leases',['porta','proxy','pais','em uso ha','conexoes','rodizio em'],
  d.leases.map(function(l){return [l.localPort,esc(l.proxy),esc(l.country),dur(l.ageMs),
   l.conns,dur(l.rotatesInMs)];}));
 (function(){var c=d.cota||{};var pct=Math.min(100,c.pct||0);
  var cor=c.alerta==='critico'?'#e05a5a':(c.alerta==='atencao'?'#f0b357':'#4a9d6a');
  var aviso=c.alerta==='critico'?' <span class="warn">— perto do limite, cuidado</span>'
           :(c.alerta==='atencao'?' <span class="warn">— mais de 70% usado</span>':'');
  document.getElementById('cotaCard').innerHTML=
   '<div style="display:flex;justify-content:space-between;flex-wrap:wrap;gap:8px;margin-bottom:6px">'+
    '<b style="color:#fff">Cota Webshare (soma de TODOS os proxies)</b>'+
    '<span>'+bytes(c.total||0)+' de '+bytes(c.limite||0)+' — <b style="color:'+cor+'">'+(c.pct||0)+'%</b>'+aviso+'</span></div>'+
   '<div style="height:9px;background:#0f1216;border-radius:5px;overflow:hidden">'+
    '<div style="height:100%;width:'+pct+'%;background:'+cor+'"></div></div>'+
   '<div class="note muted" style="margin-top:6px">restam '+bytes(c.restante||0)+
    ' · contando desde '+(c.desde?new Date(c.desde).toLocaleString():'-')+
    ' · NAO conta download do client, e-mail nem SMS · o login CONTA quando sai pelo proxy (poucos KB por tentativa)</div>';
 })();
 tbl('proxies',['proxy','pais','estado','uso','conexoes agora','total','falhas','em uso ha','quarentena','ultimo erro','credencial','client','ping'],
  d.proxies.map(function(p){return [esc(p.host+':'+p.port),esc(p.country),
   '<span class="'+(p.state==='falhou'?'warn':(p.state==='em uso'?'ok':'muted'))+'">'+esc(p.state)+'</span>',
   p.bytes?bytes(p.bytes):'<span class="muted">0</span>',
   pingTxt(p.pingMs),
   p.live,p.totalConns,p.fails,p.leaseAgeMs?dur(p.leaseAgeMs):'<span class="muted">-</span>',
   p.cooldownLeftMs?dur(p.cooldownLeftMs):'<span class="muted">-</span>',
   '<span class="note muted">'+esc(p.lastError||'-')+'</span>',
   '<select class="credSel" data-px="'+esc(p.host+':'+p.port)+'"></select>',
   '<button class="btn abrircli" data-px="'+esc(p.host+':'+p.port)+'">abrir client</button>'];}));
 preencheCredenciais();
 Array.prototype.forEach.call(document.querySelectorAll('.abrircli'),function(b){
  b.onclick=function(){abrirClient(b.getAttribute('data-px'));};});
 tbl('recent',['porta','personagem','destino','rota','proxy','durou','enviado','recebido','observacao'],
  d.recent.map(function(c){return [c.localPort,charCell(c),esc(c.dest),routePill(c.route),
   c.proxy?esc(c.proxy):'<span class="muted">-</span>',dur(c.connAgeMs),bytes(c.up),bytes(c.down),
   '<span class="note '+(c.warn?'warn':'muted')+'">'+esc(c.note||'-')+'</span>'];}));
}
function jf(u){return fetch(u,{cache:'no-store'}).then(function(r){return r.json();});}
function esc2(t){return String(t==null?'':t).replace(/[&<>]/g,function(c){return {'&':'&amp;','<':'&lt;','>':'&gt;'}[c];});}
var cofreCache=[];
function cofreEstadoUI(){return jf('/__cofre__/estado').then(function(e){
 document.getElementById('cofreCorpo').style.display=e.destrancado?'block':'none';
 if(!e.destrancado&&!e.existe)document.getElementById('cofremsg').textContent='nenhum cofre ainda - digite uma senha-mestra e destranque para criar';
 return e;});}
function jpost(u,body){return fetch(u,{method:'POST',headers:{'Content-Type':'application/json'},
 body:JSON.stringify(body||{})}).then(function(r){return r.json();});}
function cofreAbrir(){var el=document.getElementById('mestra');
 document.getElementById('cofremsg').textContent='abrindo...';
 jpost('/__cofre__/destrancar',{senha:el.value}).then(function(j){
  el.value='';
  if(j.erro){document.getElementById('cofremsg').innerHTML='<span class="warn">'+esc2(j.erro)+'</span>';return;}
  document.getElementById('cofremsg').innerHTML='<span class="ok">'+(j.criado?'cofre criado':'destrancado')+'</span>';
  document.getElementById('cofreCorpo').style.display='block';cofreLista();mailCaixas();});}
function cofreFechar(){jf('/__cofre__/trancar').then(function(){
 document.getElementById('cofreCorpo').style.display='none';
 document.getElementById('contas').innerHTML='';
 document.getElementById('cofremsg').innerHTML='<span class="muted">trancado</span>';});}
function cofreLista(){jf('/__cofre__/listar').then(function(j){
 var t=document.getElementById('contas');
 if(j.erro){t.innerHTML='<tr><td class="warn">'+esc2(j.erro)+'</td></tr>';return;}
 cofreCache=j.contas||[];
 t.innerHTML='<tr><th>Apelido</th><th>Conta</th><th>Senha</th><th>E-mail</th><th>Mundo</th><th></th></tr>'+
  (cofreCache.length?cofreCache.map(function(c){
   return '<tr><td>'+esc2(c.rotulo)+'</td><td>'+esc2(c.conta)+'</td>'+
    '<td><span class="muted">********</span> <button class="btn cps" data-id="'+c.id+'">copiar</button></td>'+
    '<td>'+esc2(c.email||'-')+(c.emailSenha?' <button class="btn cpe" data-id="'+c.id+'">senha</button>':'')+'</td>'+
    '<td>'+esc2(c.mundo||'-')+'</td>'+
    '<td><button class="btn ced" data-id="'+c.id+'">editar</button> '+
        '<button class="btn danger crm" data-id="'+c.id+'">excluir</button></td></tr>';}).join('')
   :'<tr><td class="muted">cofre vazio</td></tr>');
 Array.prototype.forEach.call(t.querySelectorAll('.cps'),function(b){b.onclick=function(){
  var c=cofreCache.filter(function(x){return x.id===b.getAttribute('data-id');})[0];if(!c)return;
  navigator.clipboard.writeText(c.senha);var v=b.textContent;b.textContent='copiado!';
  setTimeout(function(){b.textContent=v;},1400);};});
 Array.prototype.forEach.call(t.querySelectorAll('.cpe'),function(b){b.onclick=function(){
  var c=cofreCache.filter(function(x){return x.id===b.getAttribute('data-id');})[0];if(!c)return;
  navigator.clipboard.writeText(c.emailSenha);var v=b.textContent;b.textContent='copiado!';
  setTimeout(function(){b.textContent=v;},1400);};});
 Array.prototype.forEach.call(t.querySelectorAll('.ced'),function(b){b.onclick=function(){
  var c=cofreCache.filter(function(x){return x.id===b.getAttribute('data-id');})[0];if(!c)return;
  document.getElementById('cRotulo').value=c.rotulo;document.getElementById('cConta').value=c.conta;
  document.getElementById('cSenha').value=c.senha;document.getElementById('cMundo').value=c.mundo||'';
  document.getElementById('cEmail').value=c.email||'';document.getElementById('cEmailSenha').value=c.emailSenha||'';
  document.getElementById('cofreedit').textContent='editando '+c.conta;
  document.getElementById('cofreedit').setAttribute('data-id',c.id);};});
 Array.prototype.forEach.call(t.querySelectorAll('.crm'),function(b){b.onclick=function(){
  var c=cofreCache.filter(function(x){return x.id===b.getAttribute('data-id');})[0];if(!c)return;
  var d=document.getElementById('cofreconf');
  d.innerHTML='<div id="conf">Excluir a conta <b>'+esc2(c.conta)+'</b> do cofre? Nao ha como desfazer. '+
   '<button class="btn danger" id="kSim">Sim, excluir</button> <button class="btn" id="kNao">Cancelar</button></div>';
  document.getElementById('kNao').onclick=function(){d.innerHTML='';};
  document.getElementById('kSim').onclick=function(){d.innerHTML='';
   jpost('/__cofre__/remover',{id:c.id}).then(function(){cofreLista();});};};});});}
function cofreSalvar(){var ed=document.getElementById('cofreedit');
 var reg={id:ed.getAttribute('data-id')||'',rotulo:document.getElementById('cRotulo').value,
  conta:document.getElementById('cConta').value,senha:document.getElementById('cSenha').value,
  email:document.getElementById('cEmail').value,
  emailSenha:document.getElementById('cEmailSenha').value,
  mundo:document.getElementById('cMundo').value};
 if(!reg.conta){ed.innerHTML='<span class="warn">informe a conta</span>';return;}
 jpost('/__cofre__/salvar',reg).then(function(j){
  if(j.erro){ed.innerHTML='<span class="warn">'+esc2(j.erro)+'</span>';return;}
  ['cRotulo','cConta','cSenha','cMundo','cEmail','cEmailSenha'].forEach(function(i){document.getElementById(i).value='';});
  ed.textContent='';ed.removeAttribute('data-id');cofreLista();});}
function preencheCredenciais(){
 var sels=document.querySelectorAll('.credSel');if(!sels.length)return;
 jf('/__cofre__/listar').then(function(j){
  var op='<option value="">(sem login)</option>';
  if(!j.erro)op+=(j.contas||[]).map(function(c){
   return '<option value="'+c.id+'">'+esc2(c.rotulo||c.conta)+'</option>';}).join('');
  Array.prototype.forEach.call(sels,function(s){var v=s.value;s.innerHTML=op;if(v)s.value=v;});});}
function abrirClient(chave){
 var sel=document.querySelector('.credSel[data-px="'+chave+'"]');
 var credId=sel?sel.value:'';
 jpost('/__fixar__',{proxy:chave}).then(function(j){
  if(j.erro){alert(j.erro);return;}
  var base='http://localhost:'+j.porta;
  if(!credId){window.open(base,'_blank','noopener');return;}
  // Token de uso unico: a senha NAO vai na URL, so um identificador que morre
  // na primeira leitura e expira em 60s.
  jpost('/__cofre__/autologin',{id:credId}).then(function(t){
   if(t.erro){alert(t.erro);window.open(base,'_blank','noopener');return;}
   window.open(base+'/?login='+encodeURIComponent(t.token),'_blank','noopener');});});}
function mailNovo(){document.getElementById('mailmsg').textContent='criando...';
 jf('/__mail__/novo').then(function(j){
  if(j.erro){document.getElementById('mailmsg').innerHTML='<span class="warn">'+esc2(j.erro)+'</span>';return;}
  document.getElementById('mailmsg').innerHTML='<span class="ok">'+esc2(j.address)+'</span> (clique para copiar)';
  document.getElementById('mailmsg').onclick=function(){navigator.clipboard.writeText(j.address);};
  mailCaixas(j.address);}).catch(function(e){document.getElementById('mailmsg').textContent=e.message;});}
function mailCaixas(sel){jf('/__mail__/caixas').then(function(j){
  var s=document.getElementById('caixas');s.innerHTML='';
  (j.caixas||[]).forEach(function(c){var o=document.createElement('option');o.value=c.address;o.textContent=c.address;s.appendChild(o);});
  if(sel)s.value=sel; if(s.options.length)mailInbox();
  var dl=document.getElementById('emailsSug');
  if(dl){dl.innerHTML='';(j.caixas||[]).forEach(function(c){
   var o=document.createElement('option');o.value=c.address;dl.appendChild(o);});}});}
function mailInbox(){var a=document.getElementById('caixas').value;if(!a)return;
 jf('/__mail__/inbox?addr='+encodeURIComponent(a)).then(function(j){
  var t=document.getElementById('inbox');
  if(j.erro){t.innerHTML='<tr><td class="warn">'+esc2(j.erro)+'</td></tr>';return;}
  var ms=j.mensagens||[];
  t.innerHTML='<tr><th>De</th><th>Assunto</th><th>Quando</th><th></th></tr>'+(ms.length?ms.map(function(m){
   return '<tr><td>'+esc2(m.de)+'</td><td>'+esc2(m.assunto)+'</td><td class="muted">'+esc2((m.quando||'').replace('T',' ').slice(0,19))+'</td>'+
    '<td><button class="btn mailopen" data-id="'+m.id+'">abrir</button></td></tr>';}).join(''):'<tr><td class="muted">caixa vazia</td></tr>');
  Array.prototype.forEach.call(t.querySelectorAll('.mailopen'),function(b){b.onclick=function(){mailLer(b.getAttribute('data-id'));};});});}
function mailLer(id){var a=document.getElementById('caixas').value;
 jf('/__mail__/ler?addr='+encodeURIComponent(a)+'&id='+encodeURIComponent(id)).then(function(j){
  document.getElementById('corpo').textContent=(j.assunto||'')+String.fromCharCode(10,10)+(j.texto||j.html||'').replace(/<[^>]+>/g,' ');});}
function mailApagar(){var a=document.getElementById('caixas').value;
 if(!a){document.getElementById('mailmsg').textContent='nenhuma caixa selecionada';return;}
 var d=document.getElementById('confbox');
 d.innerHTML='<div id="conf">Excluir <b>'+esc2(a)+'</b> definitivamente? A caixa e as mensagens dela somem e nao ha como desfazer. '+
  '<button class="btn danger" id="cSim">Sim, excluir</button> <button class="btn" id="cNao">Cancelar</button></div>';
 document.getElementById('cNao').onclick=function(){d.innerHTML='';};
 document.getElementById('cSim').onclick=function(){d.innerHTML='';
  jf('/__mail__/apagar?addr='+encodeURIComponent(a)).then(function(j){
   if(j.erro){document.getElementById('mailmsg').innerHTML='<span class="warn">'+esc2(j.erro)+'</span>';return;}
   document.getElementById('mailmsg').innerHTML='<span class="ok">excluida: '+esc2(j.address)+(j.remoto?'':' (so local)')+'</span>';
   document.getElementById('inbox').innerHTML='';document.getElementById('corpo').textContent='';mailCaixas();});};}
var NANP_CA=['204','226','236','249','250','263','289','306','343','354','365','367','368','382','387','403','416','418','428','431','437','438','450','468','474','506','514','519','548','579','581','584','587','600','604','613','639','647','672','683','705','709','742','753','778','780','782','807','819','825','867','873','879','902','905'];
var NANP_OUT={'242':['bs','Bahamas'],'246':['bb','Barbados'],'264':['ai','Anguilla'],'268':['ag','Antigua'],'284':['vg','Ilhas Virgens Brit.'],'340':['vi','Ilhas Virgens EUA'],'345':['ky','Ilhas Cayman'],'441':['bm','Bermudas'],'473':['gd','Granada'],'649':['tc','Turks e Caicos'],'664':['ms','Montserrat'],'670':['mp','Marianas'],'671':['gu','Guam'],'684':['as','Samoa Amer.'],'721':['sx','Sint Maarten'],'758':['lc','Santa Lucia'],'767':['dm','Dominica'],'784':['vc','Sao Vicente'],'787':['pr','Porto Rico'],'809':['do','Rep. Dominicana'],'829':['do','Rep. Dominicana'],'849':['do','Rep. Dominicana'],'868':['tt','Trinidad e Tobago'],'869':['kn','Sao Cristovao'],'876':['jm','Jamaica'],'939':['pr','Porto Rico']};
var DDI=[['998','uz','Uzbequistao'],['996','kg','Quirguistao'],['995','ge','Georgia'],['994','az','Azerbaijao'],['993','tm','Turcomenistao'],['992','tj','Tajiquistao'],['977','np','Nepal'],['976','mn','Mongolia'],['974','qa','Catar'],['973','bh','Bahrein'],['972','il','Israel'],['971','ae','Emirados Arabes'],['968','om','Oma'],['966','sa','Arabia Saudita'],['965','kw','Kuwait'],['964','iq','Iraque'],['962','jo','Jordania'],['961','lb','Libano'],['886','tw','Taiwan'],['880','bd','Bangladesh'],['856','la','Laos'],['855','kh','Camboja'],['853','mo','Macau'],['852','hk','Hong Kong'],['850','kp','Coreia do Norte'],['421','sk','Eslovaquia'],['420','cz','Republica Tcheca'],['380','ua','Ucrania'],['375','by','Belarus'],['374','am','Armenia'],['373','md','Moldavia'],['372','ee','Estonia'],['371','lv','Letonia'],['370','lt','Lituania'],['359','bg','Bulgaria'],['358','fi','Finlandia'],['357','cy','Chipre'],['356','mt','Malta'],['355','al','Albania'],['354','is','Islandia'],['353','ie','Irlanda'],['352','lu','Luxemburgo'],['351','pt','Portugal'],['254','ke','Quenia'],['234','ng','Nigeria'],['233','gh','Gana'],['218','ly','Libia'],['216','tn','Tunisia'],['213','dz','Argelia'],['212','ma','Marrocos'],['98','ir','Ira'],['95','mm','Mianmar'],['94','lk','Sri Lanka'],['92','pk','Paquistao'],['91','in','India'],['90','tr','Turquia'],['86','cn','China'],['84','vn','Vietna'],['82','kr','Coreia do Sul'],['81','jp','Japao'],['66','th','Tailandia'],['65','sg','Singapura'],['64','nz','Nova Zelandia'],['63','ph','Filipinas'],['62','id','Indonesia'],['61','au','Australia'],['60','my','Malasia'],['58','ve','Venezuela'],['57','co','Colombia'],['56','cl','Chile'],['55','br','Brasil'],['54','ar','Argentina'],['52','mx','Mexico'],['51','pe','Peru'],['49','de','Alemanha'],['48','pl','Polonia'],['47','no','Noruega'],['46','se','Suecia'],['45','dk','Dinamarca'],['44','gb','Reino Unido'],['43','at','Austria'],['41','ch','Suica'],['40','ro','Romenia'],['39','it','Italia'],['36','hu','Hungria'],['34','es','Espanha'],['33','fr','Franca'],['32','be','Belgica'],['31','nl','Holanda'],['30','gr','Grecia'],['27','za','Africa do Sul'],['20','eg','Egito'],['7','ru','Russia/Cazaquistao']];
function paisDoNumero(num){var n=String(num||'').replace(/[^0-9]/g,'');
 if(n.charAt(0)==='1'&&n.length>=11){var a=n.substr(1,3);
  if(NANP_OUT[a])return{iso:NANP_OUT[a][0],nome:NANP_OUT[a][1]};
  if(NANP_CA.indexOf(a)>=0)return{iso:'ca',nome:'Canada'};
  return{iso:'us',nome:'Estados Unidos'};}
 for(var i=0;i<DDI.length;i++)if(n.indexOf(DDI[i][0])===0)return{iso:DDI[i][1],nome:DDI[i][2]};
 return{iso:'',nome:'pais desconhecido'};}
function bandeiraImg(iso,alt){if(!iso)return '';
 return '<img src="https://flagcdn.com/20x15/'+iso+'.png" alt="'+esc2(alt)+'" title="'+esc2(alt)+'" style="vertical-align:-2px;margin-right:5px;border-radius:2px">';}
function copiaNum(n){navigator.clipboard.writeText('+'+n).then(function(){
 var b=document.getElementById('btncopia');if(!b)return;var t=b.textContent;
 b.textContent='copiado!';setTimeout(function(){b.textContent=t;},1400);});}
function smsNums(){document.getElementById('smsmsg').textContent='buscando...';
 jf('/__sms__/numeros').then(function(j){
  if(j.erro){document.getElementById('smsmsg').innerHTML='<span class="warn">'+esc2(j.erro)+'</span>';return;}
  var s=document.getElementById('nums');s.innerHTML='';
  (j.numeros||[]).forEach(function(n){var p=paisDoNumero(n);var o=document.createElement('option');
   o.value=n;o.textContent='+'+n+'  -  '+p.nome;s.appendChild(o);});
  document.getElementById('smsmsg').innerHTML=j.aviso?('<span class="warn">'+esc2(j.aviso)+'</span>')
   :((j.numeros||[]).length+' numeros de '+esc2(j.fonte));
  if(s.options.length)smsCaixa();});}
var smsVistas={};var smsTimer=null;
function smsMonitor(){var b=document.getElementById('btnmon');
 if(smsTimer){clearInterval(smsTimer);smsTimer=null;b.textContent='Monitorar (auto)';
  document.getElementById('smsmsg').innerHTML='<span class="muted">monitoramento parado</span>';return;}
 b.textContent='Parar monitor';
 document.getElementById('smsmsg').innerHTML='<span class="ok">monitorando a cada 8s - o codigo aparece sozinho</span>';
 smsCaixa(true);smsTimer=setInterval(function(){smsCaixa(true);},8000);}
function smsCaixa(fresh){var n=document.getElementById('nums').value;if(!n)return;
 if(!fresh)document.getElementById('smsbox').textContent='lendo...';
 jf('/__sms__/caixa?num='+encodeURIComponent(n)+(fresh?'&fresh=1':'')).then(function(j){
  var el=document.getElementById('smsbox');
  if(j.erro){el.innerHTML='<span class="warn">'+esc2(j.erro)+'</span>';return;}
  var p=paisDoNumero(j.numero);
  var h='<div style="display:flex;align-items:center;gap:8px;margin-bottom:8px;flex-wrap:wrap">'+
   bandeiraImg(p.iso,p.nome)+'<b style="font-size:14px;color:#fff">+'+esc2(j.numero)+'</b>'+
   '<span class="muted">'+esc2(p.nome)+'</span>'+
   '<button class="btn" id="btncopia">copiar numero</button></div>';
  if(j.codigos&&j.codigos.length)h+='<div style="margin-bottom:6px">codigos: <b class="ok">'+j.codigos.map(esc2).join('</b> <b class="ok">')+'</b></div>';
  if(j.aviso)h+='<div class="warn">'+esc2(j.aviso)+'</div>';
  var chaveNum=j.numero;smsVistas[chaveNum]=smsVistas[chaveNum]||{};
  var novas=0;
  h+='<table style="min-width:auto"><tr><th>De</th><th>Quando</th><th>Mensagem</th></tr>'+
   (j.mensagens||[]).map(function(m){
    var k=m.de+'|'+m.texto;var nova=!smsVistas[chaveNum][k];smsVistas[chaveNum][k]=1;
    if(nova)novas++;
    return '<tr'+(nova?' style="background:#12301f"':'')+'><td>'+esc2(m.de)+'</td><td class="muted">'+
     esc2(m.quando)+'</td><td>'+esc2(m.texto)+(nova?' <span class="ok note">novo</span>':'')+'</td></tr>';}).join('')+'</table>';
  h+='<div style="margin-top:6px"><a href="'+j.link+'" target="_blank" rel="noopener" style="color:#5ab6e8">abrir no site</a></div>';
  el.innerHTML=h;
  var bc=document.getElementById('btncopia');if(bc)bc.onclick=function(){copiaNum(j.numero);};});}
function smsSites(){document.getElementById('smsmsg').textContent='';
 jf('/__sms__/sites').then(function(j){
  document.getElementById('smsmsg').innerHTML='<span class="warn">'+esc2(j.aviso)+'</span>';
  document.getElementById('smsbox').innerHTML=(j.sites||[]).map(function(x){
   return '<a href="'+x.url+'" target="_blank" rel="noopener" style="color:#5ab6e8">'+esc2(x.nome)+'</a>';}).join('  &middot;  ');});}
// PREPARAR CADASTRO -- encurtar as etapas manuais, nao automatizar o site.
//
// O formulario do RubinOT esta atras de Cloudflare Turnstile e manda
// X-Frame-Options: SAMEORIGIN, entao nem iframe nem preenchimento automatico
// sao possiveis -- e o desafio existe justamente para exigir uma pessoa. O que
// da para tirar do caminho e todo o resto: pensar numa senha, digitar duas
// vezes, e depois lembrar de anotar a conta em algum lugar.
//
// Aqui a senha e sorteada, o par ja entra no cofre cifrado, o e-mail vai para a
// area de transferencia e a pagina abre. Sobra colar, marcar as duas caixas e
// resolver o Turnstile.
function senhaForte(n){
 var abc='abcdefghijkmnopqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789';
 var sim='!@#%&*?';
 var out=[],a=new Uint32Array(n);crypto.getRandomValues(a);
 for(var i=0;i<n;i++)out.push(abc.charAt(a[i]%abc.length));
 // Garante ao menos um simbolo, caso o site exija.
 var b=new Uint32Array(2);crypto.getRandomValues(b);
 out[b[0]%n]=sim.charAt(b[1]%sim.length);
 return out.join('');}
function cadCopiar(botao,alvo){
 var t=document.getElementById(alvo).textContent;
 navigator.clipboard.writeText(t);
 var o=botao.textContent;botao.textContent='copiado!';
 setTimeout(function(){botao.textContent=o;},1200);}
function prepararCadastro(){
 var em=document.getElementById('caixas').value;
 var box=document.getElementById('cadbox');
 if(!em){box.innerHTML='<div class="warn note">crie ou selecione um e-mail temporario primeiro</div>';return;}
 var pw=senhaForte(16);
 box.innerHTML='<div style="border:1px solid #2b323c;border-radius:5px;padding:9px;margin-top:8px">'+
  '<b style="color:#fff">Cadastro preparado</b>'+
  '<div style="margin-top:6px">e-mail: <b class="ok" id="cadEm">'+esc2(em)+'</b> '+
   '<button class="btn cadcp" data-alvo="cadEm">copiar</button></div>'+
  '<div style="margin-top:4px">senha: <b class="ok" id="cadPw">'+esc2(pw)+'</b> '+
   '<button class="btn cadcp" data-alvo="cadPw">copiar</button> '+
   '<span class="muted note">a mesma vai nos dois campos de senha</span></div>'+
  '<div style="margin-top:8px"><button class="btn" id="cadAbrir">Abrir pagina de cadastro</button> '+
   '<span class="muted note" id="cadmsg">salvando no cofre...</span></div></div>';
 Array.prototype.forEach.call(box.querySelectorAll('.cadcp'),function(b){
  b.onclick=function(){cadCopiar(b,b.getAttribute('data-alvo'));};});
 document.getElementById('cadAbrir').onclick=function(){
  navigator.clipboard.writeText(em);
  window.open('https://rubinot.com.br/register','_blank','noopener');};
 // O cofre precisa estar destrancado; se nao estiver, o erro aparece na propria
 // linha em vez de sumir -- senha sorteada e nao guardada seria pior que nada.
 jpost('/__cofre__/salvar',{id:'',rotulo:em.split('@')[0],conta:em,senha:pw,
   email:em,emailSenha:'',mundo:''}).then(function(j){
  var m=document.getElementById('cadmsg');if(!m)return;
  if(j.erro){m.innerHTML='<span class="warn">NAO salvou no cofre ('+esc2(j.erro)+') - copie a senha antes de sair</span>';return;}
  m.innerHTML='<span class="ok">salvo no cofre</span>';cofreLista();});}
function tick(){ cofreEstadoUI();fetch('/__status__?json=1',{cache:'no-store'}).then(function(r){return r.json();})
 .then(render).catch(function(e){document.getElementById('sub').innerHTML=
  '<span class="warn">sem contato com o proxy: '+esc(e.message)+'</span>';});}
tick();setInterval(tick,2000);
</script></body></html>`;

// =====================================================================
// TEMP-MAIL / TEMP-SMS  (descartaveis para cadastro de conta em OT)
//
// SAI SEMPRE DIRETO, NUNCA PELO POOL WEBSHARE. Os proxies de saida sao um
// recurso escasso e "grudento" (1 por porta/personagem, rodizio de 40h): gastar
// um deles com trafego de e-mail descartavel queimaria o IP que o personagem
// usa para jogar, e e justamente o que nao se quer. Aqui e https.request()
// direto, ou seja, sai pelo IP da maquina -- que e o pedido do usuario.
//
// E-mail: api.mail.tm. Sem chave, sem cadastro, 8 req/s por IP. O fluxo e
// 3 passos (dominios -> conta -> token) e a caixa fica viva enquanto a conta
// existir, entao guardamos a sessao em memoria para o /inbox nao repetir login.
//
// SMS: NAO existe API publica gratuita e sem chave que preste (verificado em
// 06/08/2026: as opcoes ou pedem chave, ou sao wrappers pagos de scraping). O
// que da para fazer honestamente e raspar receive-smss.com, que publica numeros
// e caixas abertas. E FRAGIL POR CONSTRUCAO: qualquer mudanca no HTML deles
// quebra. Por isso o endpoint devolve `fonte` e `aviso` no JSON e a UI mostra o
// link para abrir o site na mao quando a raspagem falhar.
// =====================================================================
const MAIL_API = 'api.mail.tm';
const mailSessions = new Map();   // address -> { password, token, criadoEm }

function httpsJson(host, pathname, method, body, token) {
  return new Promise((resolve, reject) => {
    const payload = body ? Buffer.from(JSON.stringify(body)) : null;
    const headers = { 'Accept': 'application/json', 'User-Agent': 'Mozilla/5.0' };
    if (payload) { headers['Content-Type'] = 'application/json'; headers['Content-Length'] = payload.length; }
    if (token) headers['Authorization'] = 'Bearer ' + token;
    const req = https.request({ hostname: host, port: 443, path: pathname, method, headers }, r => {
      const cs = [];
      r.on('data', c => cs.push(c));
      r.on('end', () => {
        const txt = Buffer.concat(cs).toString('utf8');
        let json = null;
        try { json = JSON.parse(txt); } catch (e) { /* pode ser HTML de erro */ }
        resolve({ status: r.statusCode, json, txt });
      });
    });
    req.on('error', reject);
    req.setTimeout(15000, () => { req.destroy(new Error('timeout')); });
    if (payload) req.write(payload);
    req.end();
  });
}

function httpsText(host, pathname) {
  return new Promise((resolve, reject) => {
    const req = https.request({ hostname: host, port: 443, path: pathname, method: 'GET',
      headers: { 'User-Agent': 'Mozilla/5.0 (Windows NT 10.0; Win64; x64)', 'Accept': 'text/html' } }, r => {
      const cs = [];
      r.on('data', c => cs.push(c));
      r.on('end', () => resolve({ status: r.statusCode, txt: Buffer.concat(cs).toString('utf8') }));
    });
    req.on('error', reject);
    req.setTimeout(15000, () => { req.destroy(new Error('timeout')); });
    req.end();
  });
}

// Cria caixa nova: dominio -> conta -> token. Devolve o endereco pronto.
async function mailNovo() {
  const d = await httpsJson(MAIL_API, '/domains?page=1', 'GET');
  const dom = d.json && (d.json['hydra:member'] || d.json)[0];
  if (!dom || !dom.domain) throw new Error('mail.tm nao devolveu dominio (status ' + d.status + ')');
  const user = 'ot' + crypto.randomBytes(4).toString('hex');
  const address = `${user}@${dom.domain}`;
  const password = crypto.randomBytes(9).toString('base64url');
  const acc = await httpsJson(MAIL_API, '/accounts', 'POST', { address, password });
  if (acc.status >= 300) throw new Error('conta recusada (' + acc.status + '): ' + acc.txt.slice(0, 120));
  const tok = await httpsJson(MAIL_API, '/token', 'POST', { address, password });
  if (!tok.json || !tok.json.token) throw new Error('token recusado (' + tok.status + ')');
  // O id da conta e obrigatorio para o DELETE /accounts/{id} depois.
  mailSessions.set(address, { password, token: tok.json.token, criadoEm: Date.now(),
                              accountId: (acc.json && acc.json.id) || null });
  console.log(`${ts()} temp-mail criado: ${address}`);
  return { address, criadoEm: Date.now() };
}

async function mailInbox(address) {
  const sess = mailSessions.get(address);
  if (!sess) throw new Error('caixa desconhecida nesta sessao do proxy');
  const r = await httpsJson(MAIL_API, '/messages?page=1', 'GET', null, sess.token);
  const arr = (r.json && (r.json['hydra:member'] || r.json)) || [];
  return arr.map(m => ({
    id: m.id, de: (m.from && (m.from.address || m.from.name)) || '?',
    assunto: m.subject || '(sem assunto)', trecho: m.intro || '',
    lido: !!m.seen, quando: m.createdAt
  }));
}

async function mailLer(address, id) {
  const sess = mailSessions.get(address);
  if (!sess) throw new Error('caixa desconhecida nesta sessao do proxy');
  const r = await httpsJson(MAIL_API, '/messages/' + encodeURIComponent(id), 'GET', null, sess.token);
  const m = r.json || {};
  return { assunto: m.subject || '', de: (m.from && m.from.address) || '',
           texto: m.text || '', html: Array.isArray(m.html) ? m.html.join('\n') : (m.html || '') };
}

// Exclui a caixa de verdade no mail.tm (DELETE /accounts/{id}) e some da lista
// local. A CONFIRMACAO e da UI -- aqui e ponto de nao-retorno: o endereco morre
// e as mensagens dele vao junto.
async function mailApagar(address) {
  const sess = mailSessions.get(address);
  if (!sess) throw new Error('caixa desconhecida nesta sessao do proxy');
  if (!sess.accountId) { mailSessions.delete(address); return { address, remoto: false, nota: 'sem id da conta: removida so da lista local' }; }
  const r = await httpsJson(MAIL_API, '/accounts/' + encodeURIComponent(sess.accountId), 'DELETE', null, sess.token);
  mailSessions.delete(address);
  console.log(`${ts()} temp-mail excluido: ${address} (status ${r.status})`);
  return { address, remoto: r.status < 300, status: r.status };
}

// ---------------------------------------------------------------------------
// CRAWLER DE SMS -- www.receivesmsonline.net
//
// POR QUE ESTE SITE E NAO OS OUTROS: sondei oito em 06/08/2026 com um
// User-Agent honesto ("cellenium-local-proxy/1.0"). Sete responderam 403 com
// desafio anti-bot da Cloudflare (receive-smss, sms24, temp-number,
// receive-sms-free, sms-online, smstome, receive-sms.cc). Da para arrancar o
// HTML deles forjando um UA de navegador -- funcionou no teste -- mas isso e
// contornar detecao de bot e nao entra aqui.
//
// O receivesmsonline.net atende normalmente a requisicao honesta (200, HTML
// completo) e tem robots.txt VAZIO, ou seja, sem restricao. Entao crawlear e
// so buscar uma pagina publica, sem enganar ninguem. Se um dia ele passar a
// desafiar, o crawler devolve o aviso e o link em vez de tentar furar.
//
// Educacao de crawler: cache curto e intervalo minimo entre requisicoes, para
// nao martelar um site gratuito.
const SMS_HOST = 'www.receivesmsonline.net';
const smsCache = new Map();          // chave -> { quando, dados }
// TTL curto de proposito. O cache existe para nao martelar um site gratuito,
// mas 60s era tempo demais no unico momento que importa: esperando um codigo de
// verificacao chegar. Quem esta aguardando SMS quer ver em segundos, nao no
// proximo minuto. A lista de numeros muda raramente e mantem TTL maior.
const SMS_TTL_MS = 12000;            // caixa: 12s
const SMS_TTL_LISTA_MS = 300000;     // lista de numeros: 5 min
let smsUltimaReq = 0;
const SMS_MIN_GAP_MS = 1200;         // no maximo ~1 req por 1,2s

async function smsFetch(pathname) {
  const espera = Math.max(0, smsUltimaReq + SMS_MIN_GAP_MS - Date.now());
  if (espera) await new Promise(r => setTimeout(r, espera));
  smsUltimaReq = Date.now();
  const r = await httpsText(SMS_HOST, pathname);
  // Deteccao PRECISA de desafio. A primeira versao procurava a string
  // "challenge-platform" no corpo e dava falso positivo: a pagina normal (200,
  // conteudo completo) carrega /cdn-cgi/challenge-platform/scripts/jsd/main.js
  // como telemetria passiva da Cloudflare, sem bloquear nada. O que caracteriza
  // bloqueio de verdade e o STATUS (403) ou o titulo da interstitial.
  if (r.status === 403 || /<title>\s*(Just a moment|Attention Required)/i.test(r.txt))
    throw new Error('o site passou a exigir desafio anti-bot -- este crawler nao contorna isso');
  return r.txt;
}

function cacheado(chave, fn, ttl, forcar) {
  const c = smsCache.get(chave);
  if (!forcar && c && Date.now() - c.quando < (ttl || SMS_TTL_MS)) return Promise.resolve(c.dados);
  return fn().then(d => { smsCache.set(chave, { quando: Date.now(), dados: d }); return d; });
}

// Lista os numeros disponiveis: os links sao /receive-sms-online-<numero>.html
async function smsNumeros(forcar) {
  return cacheado('numeros', async () => {
    const t = await smsFetch('/');
    const vistos = [];
    const re = /receive-sms-online-(\d{7,15})\.html/g;
    let m;
    while ((m = re.exec(t)) && vistos.length < 60)
      if (!vistos.includes(m[1])) vistos.push(m[1]);
    return { fonte: SMS_HOST, numeros: vistos,
             aviso: vistos.length ? null : 'nenhum numero extraido -- o HTML do site mudou' };
  }, SMS_TTL_LISTA_MS, forcar);
}

// Caixa de um numero: tabela com "De | Quando | Mensagem".
async function smsCaixa(numero, forcar) {
  if (!/^\d{7,15}$/.test(String(numero || ''))) throw new Error('numero invalido');
  return cacheado('caixa:' + numero, async () => {
    const t = await smsFetch('/receive-sms-online-' + numero + '.html');
    const msgs = [];
    const linhas = t.match(/<tr[\s\S]*?<\/tr>/g) || [];
    for (const tr of linhas) {
      const tds = (tr.match(/<td[\s\S]*?<\/td>/g) || [])
        .map(x => x.replace(/<[^>]+>/g, ' ').replace(/&nbsp;/g, ' ').replace(/\s+/g, ' ').trim());
      if (tds.length >= 3 && !/^from/i.test(tds[0]) && tds[2])
        msgs.push({ de: tds[0], quando: tds[1], texto: tds[2] });
      if (msgs.length >= 25) break;
    }
    // Codigos de verificacao mais provaveis, para leitura rapida.
    const codigos = [];
    for (const m of msgs)
      for (const c of (m.texto.match(/[0-9]{4,8}/g) || []))
        if (!codigos.includes(c) && codigos.length < 8) codigos.push(c);
    return { fonte: SMS_HOST, numero, mensagens: msgs, codigos,
             link: 'https://' + SMS_HOST + '/receive-sms-online-' + numero + '.html',
             lidoEm: Date.now(),
             aviso: msgs.length ? null : 'nenhuma mensagem extraida -- abra o link' };
  }, SMS_TTL_MS, forcar);
}

// SMS descartavel: SEM RASPAGEM, de proposito.
//
// Verificado em 06/08/2026: os sites de SMS publico (receive-smss.com e
// similares) estao atras de desafio anti-bot da Cloudflare -- responderam 403
// com "Cf-Mitigated: challenge" a toda requisicao do Node. Da para arrancar a
// pagina forjando um User-Agent de navegador completo, e funcionou no teste,
// mas isso e contornar detecao de bot: nao entra neste projeto.
//
// E nao ha alternativa honesta e gratuita: as APIs de SMS temporario ou pedem
// chave/cadastro, ou sao wrappers pagos de raspagem. Entao o proxy nao promete o
// que nao pode cumprir -- devolve os LINKS e voce abre no navegador, resolve o
// desafio como humano (que e o uso pretendido do site) e le o SMS ali.
//
// Se um dia quiser SMS programatico de verdade, o caminho e um servico com API
// propria e chave (5sim, sms-activate e afins), que sao pagos por numero. Ai o
// endpoint aqui vira um cliente dessa API, sem contornar nada.
const SMS_SITES = [
  { nome: 'receive-smss.com',   url: 'https://receive-smss.com/' },
  { nome: 'sms24.me',           url: 'https://sms24.me/en' },
  { nome: 'receive-sms-free.cc',url: 'https://receive-sms-free.cc/' },
  { nome: 'temp-number.com',    url: 'https://temp-number.com/' },
  { nome: 'quackr.io',          url: 'https://quackr.io/' }
];

async function smsSites() {
  return {
    modo: 'links',
    aviso: 'Sem API: estes sites usam desafio anti-bot da Cloudflare e este proxy NAO o contorna. '
         + 'Abra o link, resolva o desafio como humano e leia o SMS na pagina.',
    sites: SMS_SITES
  };
}

// =====================================================================
// COFRE DE CONTAS
//
// POR QUE CIFRADO E NAO JSON SIMPLES: um arquivo com conta e senha em texto
// puro no disco e lido por qualquer coisa que rode nesta maquina -- script,
// extensao, backup na nuvem, malware bobo. Como o objetivo aqui e comodidade
// (nao ter que digitar login toda hora), a comodidade tem que caber DENTRO de
// algo seguro, senao ela vira o problema.
//
// COMO FUNCIONA: uma senha-mestra que voce digita UMA vez (quando destranca).
// Dela sai a chave via scrypt (custo alto de proposito: forca bruta fica cara)
// e o conteudo e cifrado com AES-256-GCM, que alem de cifrar AUTENTICA -- se
// alguem adulterar o arquivo, a decifragem falha em vez de devolver lixo.
//
// A senha-mestra NAO e gravada em lugar nenhum: some quando o proxy reinicia,
// e ai voce destranca de novo. O arquivo sozinho nao vale nada sem ela.
//
// ESCOPO HONESTO DO QUE ISSO PROTEGE: protege o arquivo em repouso. Enquanto
// destrancado, as senhas ficam na memoria do proxy e trafegam para a pagina em
// http://127.0.0.1 -- que nao sai da maquina (o listen e so em 127.0.0.1), mas
// tambem nao e magica: se a maquina estiver comprometida com o cofre aberto,
// nao ha cofre que resolva. Tranque quando terminar.
const COFRE_ARQ = process.env.COFRE_ARQ || 'C:/dev/contas.local.json';
let cofreChave = null;    // Buffer da chave derivada; null = trancado
let cofreDados = null;    // { contas: [...] } em memoria enquanto destrancado

function cofreDeriva(senha, saltB64) {
  const salt = Buffer.from(saltB64, 'base64');
  // N=2^15 deixa cada tentativa cara o suficiente para forca bruta doer, sem
  // travar o destrancar (leva ~100ms aqui).
  return crypto.scryptSync(String(senha), salt, 32, { N: 32768, r: 8, p: 1, maxmem: 64 * 1024 * 1024 });
}

function cofreLeArquivo() {
  try { return JSON.parse(fs.readFileSync(COFRE_ARQ, 'utf8')); } catch (e) { return null; }
}

function cofreGrava() {
  if (!cofreChave || !cofreDados) throw new Error('cofre trancado');
  const arq = cofreLeArquivo();
  const salt = arq && arq.salt ? arq.salt : crypto.randomBytes(16).toString('base64');
  const iv = crypto.randomBytes(12);
  const c = crypto.createCipheriv('aes-256-gcm', cofreChave, iv);
  const dados = Buffer.concat([c.update(Buffer.from(JSON.stringify(cofreDados), 'utf8')), c.final()]);
  const tmp = COFRE_ARQ + '.tmp';
  fs.writeFileSync(tmp, JSON.stringify({
    v: 1, salt, iv: iv.toString('base64'),
    tag: c.getAuthTag().toString('base64'), dados: dados.toString('base64')
  }));
  fs.renameSync(tmp, COFRE_ARQ);
}

function cofreDestranca(senha) {
  if (!senha) throw new Error('senha-mestra vazia');
  const arq = cofreLeArquivo();
  if (!arq) {   // primeira vez: cria cofre novo com esta senha
    const salt = crypto.randomBytes(16).toString('base64');
    cofreChave = cofreDeriva(senha, salt);
    cofreDados = { contas: [] };
    fs.writeFileSync(COFRE_ARQ, JSON.stringify({ v: 1, salt, iv: '', tag: '', dados: '' }));
    cofreGrava();
    console.log(`${ts()} cofre criado em ${COFRE_ARQ}`);
    return { criado: true, contas: 0 };
  }
  const chave = cofreDeriva(senha, arq.salt);
  try {
    const d = crypto.createDecipheriv('aes-256-gcm', chave, Buffer.from(arq.iv, 'base64'));
    d.setAuthTag(Buffer.from(arq.tag, 'base64'));
    const txt = Buffer.concat([d.update(Buffer.from(arq.dados, 'base64')), d.final()]).toString('utf8');
    cofreDados = JSON.parse(txt);
    cofreChave = chave;
  } catch (e) {
    // GCM falhando aqui significa senha errada OU arquivo adulterado. Nao da
    // para distinguir os dois, e e melhor assim: nao vaza informacao.
    throw new Error('senha-mestra incorreta (ou arquivo corrompido)');
  }
  console.log(`${ts()} cofre destrancado: ${(cofreDados.contas || []).length} conta(s)`);
  return { criado: false, contas: (cofreDados.contas || []).length };
}

function cofreTranca() { cofreChave = null; cofreDados = null; return { trancado: true }; }

function cofreEstado() {
  return { existe: !!cofreLeArquivo(), destrancado: !!cofreChave,
           contas: cofreChave && cofreDados ? (cofreDados.contas || []).length : 0 };
}

function cofreListar() {
  if (!cofreChave) throw new Error('cofre trancado');
  return { contas: cofreDados.contas || [] };
}

function cofreSalvar(item) {
  if (!cofreChave) throw new Error('cofre trancado');
  if (!item || !item.conta) throw new Error('conta obrigatoria');
  cofreDados.contas = cofreDados.contas || [];
  const i = cofreDados.contas.findIndex(c => c.id === item.id);
  const reg = {
    id: item.id || crypto.randomBytes(6).toString('hex'),
    rotulo: item.rotulo || '', conta: item.conta, senha: item.senha || '',
    email: item.email || '', emailSenha: item.emailSenha || '',
    mundo: item.mundo || '', nota: item.nota || '',
    criadoEm: (i >= 0 && cofreDados.contas[i].criadoEm) || Date.now()
  };
  if (i >= 0) cofreDados.contas[i] = reg; else cofreDados.contas.push(reg);
  cofreGrava();
  return reg;
}

function cofreRemover(id) {
  if (!cofreChave) throw new Error('cofre trancado');
  const antes = (cofreDados.contas || []).length;
  cofreDados.contas = (cofreDados.contas || []).filter(c => c.id !== id);
  cofreGrava();
  return { removidas: antes - cofreDados.contas.length };
}

// AUTOLOGIN POR TOKEN DE USO UNICO.
//
// A tentacao seria abrir o client com ?conta=X&senha=Y na URL. Nao: query
// string entra no historico do navegador, em log de servidor e fica visivel na
// barra de endereco -- senha em texto claro em tres lugares que sobrevivem a
// sessao.
//
// Aqui a pagina pede um TOKEN opaco, valido por 60s e para UMA leitura so. A URL
// carrega apenas o token; o client troca o token pela credencial numa chamada ao
// proxy local e o token morre no ato. Se alguem pegar a URL depois, ela nao vale
// mais nada.
const autologins = new Map();   // token -> { conta, senha, expiraEm }
const AUTOLOGIN_TTL_MS = 60000;

function autologinCriar(id) {
  if (!cofreChave) throw new Error('cofre trancado');
  const c = (cofreDados.contas || []).find(x => x.id === id);
  if (!c) throw new Error('credencial nao encontrada');
  const token = crypto.randomBytes(18).toString('base64url');
  autologins.set(token, { conta: c.conta, senha: c.senha, expiraEm: Date.now() + AUTOLOGIN_TTL_MS });
  // Faxina preguicosa: sem isso tokens expirados ficariam na memoria para sempre.
  for (const [t, v] of autologins) if (v.expiraEm < Date.now()) autologins.delete(t);
  return { token, expiraEmMs: AUTOLOGIN_TTL_MS };
}

function autologinConsumir(token) {
  const v = autologins.get(token);
  autologins.delete(token);          // uso unico: some mesmo se estiver expirado
  if (!v) throw new Error('token invalido ou ja usado');
  if (v.expiraEm < Date.now()) throw new Error('token expirado');
  return { conta: v.conta, senha: v.senha };
}

// Fixa um proxy numa porta livre e devolve a porta, para o botao "abrir client"
// da linha do proxy. Sem isso o botao seria mentira: a atribuicao normal e
// automatica (round-robin grudento por porta) e nao da para escolher o IP.
function fixarProxyEmPorta(chave) {
  const p = PROXIES.find(x => (x.host + ':' + x.port) === chave);
  if (!p) throw new Error('proxy desconhecido: ' + chave);
  const jaTem = Array.from(leases.entries()).find(([, l]) => l.proxy.id === p.id);
  if (jaTem) return { porta: jaTem[0], reaproveitada: true, proxy: chave };
  const livre = boundPorts.find(pt => !leases.has(pt));
  const porta = livre !== undefined ? livre : boundPorts[0];
  if (porta === undefined) throw new Error('nenhuma porta escutando');
  leases.set(porta, { proxy: p, since: Date.now(), conns: 0 });
  console.log(`${ts()} porta ${porta} fixada manualmente no proxy ${chave}`);
  return { porta, reaproveitada: false, proxy: chave };
}

// =====================================================================
// OTMM v1: parse / merge / serialize
//
// Layout conferido byte a byte contra data/minimap.otmm e contra
// Minimap::saveOtmm (otcv8-dev/src/client/minimap.cpp:379):
//   off 0  u32 sig = 0x4D4D544F ('OTMM')
//   off 4  u16 start = 22
//   off 6  u16 version = 1
//   off 8  u32 flags = 0
//   off 12 u16 len = 8 + "OTMM 1.0"
//   off 22 N x { u16 x, u16 y, u8 z, u16 len, u8[len] zlib de 64*64*3 }
//   fim    FF FF FF FF FF   (Position() = 65535,65535,255)
// Tudo little-endian.
// =====================================================================
const MM_SIG = 0x4d4d544f, MM_START = 22, MM_DESC = 'OTMM 1.0';
const MM_BLOCK_BYTES = 64 * 64 * 3;   // MinimapTile e packed {u8 flags, u8 color, u8 speed}
const MM_CHUNK = 64;                  // blocos por tick do event loop

let mmMaster = null;   // Map<chave, Buffer zlib>

const mmKey = (x, y, z) => z * 4294967296 + y * 65536 + x;

function mmParse(buf, estrito) {
  if (buf.length < MM_START || buf.readUInt32LE(0) !== MM_SIG) throw new Error('nao e um OTMM');
  if (buf.readUInt16LE(6) !== 1) throw new Error('OTMM versao != 1');
  const blocos = new Map();
  let p = buf.readUInt16LE(4) || MM_START;
  let fim = false;
  while (p + 5 <= buf.length) {
    const x = buf.readUInt16LE(p), y = buf.readUInt16LE(p + 2), z = buf[p + 4];
    if (x === 65535 && y === 65535 && z === 255) { fim = true; break; }
    if (z > 15) break;                       // MAX_Z: arquivo corrompido
    p += 5;
    if (p + 2 > buf.length) break;
    const len = buf.readUInt16LE(p); p += 2;
    if (p + len > buf.length) break;
    blocos.set(mmKey(x, y, z), buf.subarray(p, p + len));
    p += len;
  }
  // Corpo de POST truncado NAO pode virar master: o cliente escreve em .tmp e so
  // renomeia no fim, entao um arquivo sem terminador significa leitura parcial.
  if (estrito && !fim) throw new Error('OTMM truncado (sem terminador)');
  return blocos;
}

function mmSerialize(blocos) {
  const cab = Buffer.alloc(MM_START);
  cab.writeUInt32LE(MM_SIG, 0);
  cab.writeUInt16LE(MM_START, 4);
  cab.writeUInt16LE(1, 6);
  cab.writeUInt32LE(0, 8);
  cab.writeUInt16LE(MM_DESC.length, 12);
  cab.write(MM_DESC, 14, 'latin1');
  const partes = [cab];
  for (const [k, blob] of blocos) {
    const x = k % 65536, y = Math.floor(k / 65536) % 65536, z = Math.floor(k / 4294967296);
    const h = Buffer.alloc(7);
    h.writeUInt16LE(x, 0); h.writeUInt16LE(y, 2); h[4] = z; h.writeUInt16LE(blob.length, 5);
    partes.push(h, blob);
  }
  partes.push(Buffer.from([0xff, 0xff, 0xff, 0xff, 0xff]));
  return Buffer.concat(partes);
}

// Uniao tile a tile. Devolve Buffer novo se mudou, ou null se nao mudou nada.
// O criterio de "tile conhecido" e "diferente do MinimapTile() default"
// (flags 0, color 255, speed 10) -- o MESMO que Minimap::updateTile usa
// (minimap.cpp:204). NAO testar so o bit WasSeen: tile vazio tem flags=8 sem
// WasSeen e e o que o A* do cavebot usa para bloquear no (map.cpp:1531).
function mmMergeBlock(aZ, bZ) {
  const A = zlib.inflateSync(aZ), B = zlib.inflateSync(bZ);
  if (A.length !== MM_BLOCK_BYTES || B.length !== MM_BLOCK_BYTES) return null;
  let mudou = false;
  for (let i = 0; i < MM_BLOCK_BYTES; i += 3) {
    if (A[i] !== 0 || A[i + 1] !== 255 || A[i + 2] !== 10) continue;  // destino ja sabe
    if (B[i] === 0 && B[i + 1] === 255 && B[i + 2] === 10) continue;  // origem nao sabe
    A[i] = B[i]; A[i + 1] = B[i + 1]; A[i + 2] = B[i + 2];
    mudou = true;
  }
  return mudou ? zlib.deflateSync(A, { level: 3 }) : null;
}

function mmLoad() {
  if (mmMaster) return mmMaster;
  // NASCE VAZIO de proposito: o client ja carrega o /data/minimap.otmm do bundle
  // como camada de base em todo boot. Semear o master com o mesmo conteudo faria
  // o boot inflar 44 MB DUAS vezes e amarraria o proxy ao build.
  try {
    mmMaster = mmParse(fs.readFileSync(MINIMAP_FILE), false);
    console.log(`${ts()} minimapa: master carregado, ${mmMaster.size} blocos`);
  } catch (e) {
    mmMaster = new Map();
    console.log(`${ts()} minimapa: sem master ainda, comecando vazio`);
  }
  return mmMaster;
}

function mmSave() {
  fs.mkdirSync(MINIMAP_DIR, { recursive: true });
  const out = mmSerialize(mmMaster);
  // .tmp + rename: um GET concorrente nunca ve meio arquivo.
  fs.writeFileSync(MINIMAP_FILE + '.tmp', out);
  fs.renameSync(MINIMAP_FILE + '.tmp', MINIMAP_FILE);
  return out.length;
}

// Merge FATIADO em setImmediate. Este processo tambem faz a ponte WS<->TCP do
// jogo dos 6 personagens: um merge sincrono de centenas de blocos e dezenas de
// ms de event loop parado, ou seja, lag no jogo de todo mundo. Em fatias de 64
// blocos cada tick custa poucos ms.
function mmMergeAsync(buf, done) {
  let inc;
  try { inc = mmParse(buf, true); } catch (e) { done(e); return; }
  mmLoad();
  const keys = Array.from(inc.keys());
  let i = 0, novos = 0, fundidos = 0, mudou = false;
  const step = () => {
    const fim = Math.min(i + MM_CHUNK, keys.length);
    for (; i < fim; i++) {
      const k = keys[i], blob = inc.get(k), cur = mmMaster.get(k);
      // Buffer.from: subarray compartilha memoria com o corpo do POST inteiro.
      if (!cur) { mmMaster.set(k, Buffer.from(blob)); novos++; mudou = true; continue; }
      if (cur.length === blob.length && cur.equals(blob)) continue;   // atalho barato
      let m = null;
      try { m = mmMergeBlock(cur, blob); } catch (e) { continue; }
      if (m) { mmMaster.set(k, m); fundidos++; mudou = true; }
    }
    if (i < keys.length) { setImmediate(step); return; }
    let bytes = 0;
    if (mudou) { try { bytes = mmSave(); } catch (e) { done(e); return; } }
    done(null, { recebidos: inc.size, novos, fundidos, master: mmMaster.size, bytes });
  };
  setImmediate(step);
}

// Serializa POSTs concorrentes (6 portas podem postar juntas).
let mmFila = Promise.resolve();
function mmMergeQueued(buf) {
  const p = mmFila.then(() => new Promise((resolve) => {
    mmMergeAsync(buf, (e, r) => resolve(e ? { erro: e.message } : r));
  }));
  mmFila = p.catch(() => {});
  return p;
}

// ---------- MARKET: varredura de precos vinda do bot ----------
// O bot (vBot_4.8/vBot/market_scan.lua) varre o market item a item e posta os
// resultados em lotes aqui. Este bloco so RECEBE, guarda e mostra -- nao manda
// nada para o servidor de jogo.
//
// Em disco e nao no navegador pelo MESMO motivo do minimapa: o armazenamento do
// browser e por ORIGEM e a origem inclui a PORTA, entao com as 6 portas deste
// processo cada personagem teria uma tabela de precos isolada. Preco de market
// e conhecimento compartilhado; o unico ponto comum e este processo.
const MARKET_ARQ = process.env.MARKET_ARQ || 'C:/dev/market_scan.json';
// Um lote de 40 itens da ~30 KB com as descricoes cruas juntas. 8 MB e folga de
// sobra e ainda protege contra um bot em loop mandando o mundo inteiro de uma vez.
const MARKET_POST_MAX = 8 * 1024 * 1024;

// mundo -> { itens: { "id:tier": registro }, progresso, versao }
// Preco de market e POR MUNDO. Fundir mundos daria uma media que nao existe em
// lugar nenhum -- e o erro seria silencioso, que e o pior tipo.
let marketDb = { v: 1, mundos: {} };
let marketSujo = false;

try {
  const j = JSON.parse(fs.readFileSync(MARKET_ARQ, 'utf8'));
  if (j && j.mundos) {
    marketDb = j;
    const n = Object.keys(j.mundos).reduce((a, k) => a + Object.keys(j.mundos[k].itens || {}).length, 0);
    console.log(`${ts()} market: ${n} itens carregados de ${MARKET_ARQ}`);
  }
} catch (e) { /* primeira execucao: comeca vazio */ }

// Gravacao ATOMICA (tmp + rename), igual COTA_ARQ/COFRE_ARQ: uma varredura leva
// perto de uma hora e um Ctrl+C no meio de um writeFileSync deixaria JSON
// truncado -- perder a varredura inteira no encerramento seria caro.
function marketGravaAgora() {
  if (!marketSujo) return;
  try {
    const tmp = MARKET_ARQ + '.tmp';
    fs.writeFileSync(tmp, JSON.stringify(marketDb));
    fs.renameSync(tmp, MARKET_ARQ);
    marketSujo = false;
  } catch (e) {
    console.log(`${ts()} market: falha ao gravar ${MARKET_ARQ}: ${e.message}`);
  }
}
// Debounce: os lotes chegam a cada poucos segundos. Gravar o arquivo inteiro a
// cada lote seria centenas de writes por varredura sem ganho nenhum; 2s depois
// do ultimo lote cobre qualquer queda real.
let marketTimer = null;
function marketAgendaGrava() {
  marketSujo = true;
  if (marketTimer) return;
  marketTimer = setTimeout(() => { marketTimer = null; marketGravaAgora(); }, 2000);
}
process.on('exit', marketGravaAgora);

function marketMundo(nome) {
  const k = String(nome || 'desconhecido');
  if (!marketDb.mundos[k]) marketDb.mundos[k] = { itens: {}, progresso: null, versao: 0 };
  if (marketDb.mundos[k].versao == null) marketDb.mundos[k].versao = 0;
  return marketDb.mundos[k];
}

// n = quantas ofertas, min/max = preco unitario, qtd = soma das quantidades.
// "melhor compra" (maior bid) e "melhor venda" (menor ask) sao DERIVADOS na
// pagina a partir de max/min -- guardar derivado so cria chance de divergir.
function marketLado(o) {
  o = o || {};
  const n = parseInt(o.n, 10) || 0;
  if (!n) return { n: 0, min: null, max: null, qtd: 0 };
  return { n, min: Number(o.min) || 0, max: Number(o.max) || 0, qtd: parseInt(o.qtd, 10) || 0 };
}

function marketIngest(body, portaLocal) {
  // O mundo vem do bot; se faltar, tentamos deduzir pela conexao viva NESTA
  // porta. Deduzir e melhor que gravar em "desconhecido", mas o bot mandando e
  // o caminho certo.
  let mundo = body.mundo;
  if (!mundo) {
    for (const c of liveConns.values())
      if (c.localPort === portaLocal && c.world) { mundo = c.world; break; }
  }
  const m = marketMundo(mundo);
  const agora = Date.now();
  const lista = Array.isArray(body.itens) ? body.itens : [];
  let novos = 0, atualizados = 0;

  for (const it of lista) {
    const id = parseInt(it.id, 10);
    if (!id || id <= 0) continue;
    const tier = parseInt(it.tier, 10) || 0;
    const chave = id + ':' + tier;
    if (m.itens[chave]) atualizados++; else novos++;
    m.itens[chave] = {
      id, tier,
      nome: String(it.nome || ''),
      cat: parseInt(it.cat, 10) || 0,
      // Tri-estado de proposito: true = tem slot de imbuimento, false = nao tem,
      // null = o detalhe do item nunca chegou. Gravar null como false faria
      // "nao sei" virar "nao" e a coluna mentiria.
      imbu: (it.imbu === true || it.imbu === false) ? it.imbu : null,
      imbuTxt: String(it.imbuTxt || ''),
      c: marketLado(it.compra),
      v: marketLado(it.venda),
      // As 25 strings cruas do MarketDetail. Ficam AQUI e nao na pagina: se um
      // dia se descobrir que o indice 17 nao e "Imbuement Slots", da para
      // remapear em cima do que ja foi coletado em vez de revarrer 5430 itens.
      det: Array.isArray(it.det) ? it.det : null,
      em: agora
    };
  }

  m.progresso = {
    sessao: String(body.sessao || ''),
    personagem: String(body.personagem || ''),
    feitos: parseInt(body.feitos, 10) || 0,
    total: parseInt(body.total, 10) || 0,
    fim: !!body.fim,
    em: agora
  };
  // Contador de versao: a pagina pesquisa /progresso (uns 200 B) de 3 em 3s e so
  // rebaixa o /dados inteiro quando ESTE numero muda. Sem isso, com ~5 mil itens
  // o snapshot passa de 1 MB e a pagina ficaria puxando 1 MB a cada ciclo.
  m.versao++;
  marketAgendaGrava();
  return { ok: true, mundo: mundo || 'desconhecido', recebidos: lista.length,
           novos, atualizados, itens: Object.keys(m.itens).length };
}

// O bot pergunta o que ja existe para RETOMAR uma varredura interrompida sem
// repetir browse -- e repetir browse e exatamente o que inunda o servidor.
// E POST, nao GET, porque no WASM o g_http.get nao funciona (Http::poll nunca e
// chamado e o corpo do get esta dentro de #ifndef __EMSCRIPTEN__).
function marketEstado(body) {
  const m = marketMundo(body && body.mundo);
  const maxIdade = parseInt(body && body.idadeMaxMs, 10) || 0;
  const agora = Date.now();
  const chaves = [];
  for (const k of Object.keys(m.itens)) {
    if (maxIdade && (agora - m.itens[k].em) > maxIdade) continue;
    chaves.push(k);
  }
  return { ok: true, mundo: (body && body.mundo) || '', chaves,
           total: Object.keys(m.itens).length, progresso: m.progresso };
}

function marketLimpar(body) {
  const nome = String((body && body.mundo) || '');
  if (!nome) return { erro: 'informe o mundo' };
  delete marketDb.mundos[nome];
  marketAgendaGrava();
  return { ok: true, mundo: nome };
}

function marketAlvo(mundo) {
  const nomes = Object.keys(marketDb.mundos).sort();
  const alvo = (mundo && marketDb.mundos[mundo]) ? mundo : (nomes[0] || '');
  const m = alvo ? marketDb.mundos[alvo] : { itens: {}, progresso: null, versao: 0 };
  return { nomes, alvo, m };
}

// Leve (uns 200 B): e o que a pagina pesquisa de 3 em 3s.
function marketProgresso(mundo) {
  const { nomes, alvo, m } = marketAlvo(mundo);
  return { mundos: nomes, mundo: alvo, versao: m.versao || 0,
           total: Object.keys(m.itens).length, progresso: m.progresso };
}

// Pesado: so quando `versao` mudou. Sai SEM o `det` -- as 25 strings por item
// triplicariam o corpo e a pagina nao usa nenhuma delas.
function marketSnapshot(mundo) {
  const { nomes, alvo, m } = marketAlvo(mundo);
  const itens = Object.keys(m.itens).map(k => {
    const it = m.itens[k];
    return { id: it.id, tier: it.tier, nome: it.nome, cat: it.cat,
             imbu: it.imbu, imbuTxt: it.imbuTxt, c: it.c, v: it.v, em: it.em };
  });
  return { mundos: nomes, mundo: alvo, versao: m.versao || 0, progresso: m.progresso, itens };
}

// As strings cruas de UM item, para conferir a olho o que e cada indice do
// MarketDetail antes de confiar no 17 como "Imbuement Slots".
function marketDetalhes(mundo, id, tier) {
  const { alvo, m } = marketAlvo(mundo);
  const it = m.itens[parseInt(id, 10) + ':' + (parseInt(tier, 10) || 0)];
  if (!it) return { erro: 'item nao coletado neste mundo' };
  return { ok: true, mundo: alvo, id: it.id, nome: it.nome, det: it.det || [] };
}

function marketCsv(mundo) {
  const s = marketSnapshot(mundo);
  const asp = v => '"' + String(v == null ? '' : v).split('"').join('""') + '"';
  const linhas = [['id', 'tier', 'nome', 'categoria', 'aceita_imbuimento', 'imbu_texto',
                   'compra_ofertas', 'compra_min', 'compra_max',
                   'venda_ofertas', 'venda_min', 'venda_max',
                   'coletado_em'].join(',')];
  for (const it of s.itens)
    linhas.push([it.id, it.tier, asp(it.nome), it.cat,
      it.imbu === null ? '' : (it.imbu ? 'sim' : 'nao'), asp(it.imbuTxt),
      it.c.n, it.c.min == null ? '' : it.c.min, it.c.max == null ? '' : it.c.max,
      it.v.n, it.v.min == null ? '' : it.v.min, it.v.max == null ? '' : it.v.max,
      new Date(it.em).toISOString()].join(','));
  return linhas.join(String.fromCharCode(10));
}

// REGRA DURA deste template literal (a mesma do STATUS_HTML, ja quebrada uma
// vez): NENHUMA barra invertida, NENHUM "${", NENHUMA crase aqui dentro. Dentro
// de crases uma barra invertida colapsa (o "n" de escape vira quebra de linha
// REAL) e "${" vira interpolacao -- os dois quebram o script no load, o HTML
// aparece normal, a tabela fica vazia e nada aponta para a causa. Na pratica:
//   - sem regex com \d \s \. -> use [0-9], indexOf, split
//   - sem escape de nova linha em string -> use String.fromCharCode(10)
//   - concatene com +, nunca interpole
// A trava automatica esta em marketAutoTeste(), chamada na subida do proxy.
const MARKET_HTML = `<!doctype html><html lang="pt-BR"><head>
<meta charset="utf-8"><title>market — varredura de precos</title>
<meta name="viewport" content="width=device-width,initial-scale=1">
<style>
 body{background:#14161a;color:#dfe3e8;font:13px/1.5 Consolas,Menlo,monospace;margin:0;padding:18px}
 h1{font-size:16px;margin:0 0 4px}
 .sub{color:#7e8a96;font-size:11px;margin-bottom:12px}
 .aviso{color:#7e8a96;font-size:11px;margin:0 0 10px;border-left:2px solid #2b323c;padding-left:8px}
 .barra{display:flex;gap:8px;flex-wrap:wrap;align-items:center;margin-bottom:10px}
 input,select{background:#1c2027;color:#dfe3e8;border:1px solid #2b323c;border-radius:4px;padding:6px 9px;font:inherit}
 .btn{background:#204a33;color:#8ee0ad;border:1px solid #2f6b49;border-radius:4px;padding:6px 11px;cursor:pointer;font:inherit;text-decoration:none}
 .btn:hover{background:#2a5f42}
 .wrap{overflow-x:auto;border:1px solid #2b323c;border-radius:6px}
 table{border-collapse:collapse;width:100%;min-width:900px}
 th,td{padding:6px 9px;text-align:left;border-bottom:1px solid #262c35;white-space:nowrap}
 th{background:#1c2027;color:#9fb4c7;font-weight:600;font-size:11px;text-transform:uppercase;cursor:pointer;user-select:none}
 th.on{color:#8ee0ad}
 tr:last-child td{border-bottom:0}
 td.num{text-align:right}
 .muted{color:#7e8a96}.ok{color:#65d99a}.warn{color:#ff9d7a}
 .pill{display:inline-block;padding:1px 7px;border-radius:9px;font-size:11px}
 .p-sim{background:#123524;color:#65d99a}.p-nao{background:#2a2a2a;color:#8d99a6}
 .p-que{background:#3a2a12;color:#f0b357}
 #prog{height:9px;background:#0f1216;border-radius:5px;overflow:hidden;margin:6px 0 12px}
 #progIn{height:100%;width:0;background:#4a9d6a}
</style></head><body>
<h1>market — varredura de precos</h1>
<div class="sub" id="sub">carregando...</div>
<div id="prog"><div id="progIn"></div></div>
<div class="aviso">
 compra = quem quer COMPRAR (bid): a compra max e o que voce recebe vendendo agora.
 venda = quem esta vendendo (ask): a venda min e o que voce paga comprando agora.
 A coluna imbuimento diz se o item ACEITA imbuimento (tem slot) — dado do servidor,
 campo 17 do detalhe. Nao diz se o item e ingrediente de imbuimento: isso o market
 nao informa.
</div>
<div class="barra">
 <select id="mundo" onchange="recarrega()"></select>
 <input id="busca" placeholder="buscar por nome ou id" oninput="pinta()" style="min-width:230px">
 <label class="muted"><input type="checkbox" id="soImbu" onchange="pinta()"> so imbuimento</label>
 <label class="muted"><input type="checkbox" id="soOfertas" onchange="pinta()" checked> so com oferta</label>
 <a class="btn" id="csv" href="/__market__/dados.csv">baixar CSV</a>
 <span class="muted" id="cont"></span>
</div>
<div class="wrap"><table id="tab"></table></div>
<script>
var DADOS=[],ORD='vmin',ASC=true,TETO=400,VERSAO=-1,MUNDO='';
function esc(s){return String(s==null?'':s).replace(/[&<>"]/g,function(c){
 return {'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;'}[c];});}
// Separador de milhar na mao: a versao com regex precisaria de barra invertida
// nas classes de digito, e barra invertida e proibida dentro deste template --
// ver o comentario no fonte do proxy.
function num(n){if(n==null)return '<span class="muted">-</span>';
 var s=String(Math.round(n)),o='',c=0;
 for(var i=s.length-1;i>=0;i--){o=s.charAt(i)+o;c++;if(c%3===0&&i>0)o='.'+o;}
 return o;}
function quando(ms){if(!ms)return '<span class="muted">-</span>';
 var d=Math.floor((Date.now()-ms)/1000);
 if(d<90)return d+'s atras';if(d<5400)return Math.floor(d/60)+'min atras';
 if(d<172800)return Math.floor(d/3600)+'h atras';return Math.floor(d/86400)+'d atras';}
function imbuPill(v){if(v===true)return '<span class="pill p-sim">sim</span>';
 if(v===false)return '<span class="pill p-nao">nao</span>';
 return '<span class="pill p-que" title="o detalhe do item nunca chegou">?</span>';}
var COLS=[['nome','nome'],['id','id'],['imbu','imbuimento'],
 ['cn','ofertas compra'],['cmin','compra min'],['cmax','compra max (melhor bid)'],
 ['vn','ofertas venda'],['vmin','venda min (melhor ask)'],['vmax','venda max'],
 ['em','coletado']];
function val(it,k){
 if(k==='nome')return it.nome;if(k==='id')return it.id;
 if(k==='imbu')return it.imbu===true?2:(it.imbu===false?1:0);
 if(k==='cn')return it.c.n;if(k==='cmin')return it.c.min;if(k==='cmax')return it.c.max;
 if(k==='vn')return it.v.n;if(k==='vmin')return it.v.min;if(k==='vmax')return it.v.max;
 return it.em;}
function pinta(){
 var q=document.getElementById('busca').value.toLowerCase();
 var soI=document.getElementById('soImbu').checked;
 var soO=document.getElementById('soOfertas').checked;
 var f=DADOS.filter(function(it){
  if(soI&&it.imbu!==true)return false;
  if(soO&&it.c.n===0&&it.v.n===0)return false;
  if(!q)return true;
  return it.nome.toLowerCase().indexOf(q)>=0||String(it.id).indexOf(q)>=0;});
 f.sort(function(a,b){var x=val(a,ORD),y=val(b,ORD);
  // Nulo sempre no fim, nos DOIS sentidos: item sem oferta no topo do "mais
  // barato" seria ruido puro.
  if(x==null&&y==null)return 0;if(x==null)return 1;if(y==null)return -1;
  if(typeof x==='string')return ASC?x.localeCompare(y):y.localeCompare(x);
  return ASC?x-y:y-x;});
 var h='<tr>';
 for(var i=0;i<COLS.length;i++)
  h+='<th class="'+(COLS[i][0]===ORD?'on':'')+'" data-k="'+COLS[i][0]+'">'+esc(COLS[i][1])+
     (COLS[i][0]===ORD?(ASC?' ^':' v'):'')+'</th>';
 h+='</tr>';
 if(!f.length)h+='<tr><td class="muted" colspan="'+COLS.length+'">(nada aqui — a varredura ja rodou neste mundo?)</td></tr>';
 // Teto de linhas: 5430 <tr> por ciclo travaria a aba justamente durante a
 // varredura, que e quando o usuario esta olhando.
 var mostra=f.slice(0,TETO);
 for(var r=0;r<mostra.length;r++){var it=mostra[r];
  h+='<tr><td>'+esc(it.nome)+(it.tier?' <span class="muted">t'+it.tier+'</span>':'')+'</td>'+
     '<td class="num muted">'+it.id+'</td><td>'+imbuPill(it.imbu)+'</td>'+
     '<td class="num muted">'+it.c.n+'</td><td class="num">'+num(it.c.min)+'</td>'+
     '<td class="num ok">'+num(it.c.max)+'</td>'+
     '<td class="num muted">'+it.v.n+'</td><td class="num ok">'+num(it.v.min)+'</td>'+
     '<td class="num">'+num(it.v.max)+'</td>'+
     '<td class="muted">'+quando(it.em)+'</td></tr>';}
 document.getElementById('tab').innerHTML=h;
 document.getElementById('cont').textContent=
  'mostrando '+mostra.length+' de '+f.length+' (total coletado: '+DADOS.length+')';
 Array.prototype.forEach.call(document.querySelectorAll('th'),function(th){
  th.onclick=function(){var k=th.getAttribute('data-k');
   if(k===ORD)ASC=!ASC;else{ORD=k;ASC=(k==='nome');}pinta();};});}
function cabecalho(d){
 var sel=document.getElementById('mundo');
 if(sel.options.length!==d.mundos.length){var o='';
  for(var i=0;i<d.mundos.length;i++)o+='<option>'+esc(d.mundos[i])+'</option>';
  sel.innerHTML=o;sel.value=d.mundo;}
 document.getElementById('csv').href='/__market__/dados.csv?mundo='+encodeURIComponent(d.mundo||'');
 var p=d.progresso||{};
 var pct=p.total?Math.min(100,Math.round(100*p.feitos/p.total)):0;
 document.getElementById('progIn').style.width=pct+'%';
 document.getElementById('sub').innerHTML= p.em?
  ('varredura '+(p.fim?'<span class="ok">concluida</span>':'<span class="warn">em andamento</span>')+
   ' — '+p.feitos+' de '+p.total+' itens ('+pct+'%) · '+esc(p.personagem||'?')+
   ' · ultimo lote '+quando(p.em))
  :'nenhuma varredura registrada neste mundo ainda';}
// Duas rotas de proposito: /progresso e curto e roda sempre; /dados so quando a
// versao muda. Puxar o snapshot inteiro a cada ciclo travaria a aba durante a
// varredura, que e justamente quando o usuario esta olhando.
function baixaDados(m){
 return fetch('/__market__/dados?mundo='+encodeURIComponent(m),{cache:'no-store'})
  .then(function(r){return r.json();}).then(function(d){
   VERSAO=d.versao;DADOS=d.itens;cabecalho(d);pinta();});}
function recarrega(){
 var m=document.getElementById('mundo').value||'';
 if(m!==MUNDO){MUNDO=m;VERSAO=-1;}
 return fetch('/__market__/progresso?mundo='+encodeURIComponent(m),{cache:'no-store'})
  .then(function(r){return r.json();}).then(function(d){
   if(!MUNDO)MUNDO=d.mundo;
   cabecalho(d);
   if(d.versao!==VERSAO)return baixaDados(d.mundo||'');})
  .catch(function(e){document.getElementById('sub').innerHTML=
   '<span class="warn">sem contato com o proxy: '+esc(e.message)+'</span>';});}
recarrega();setInterval(recarrega,3000);
</script></body></html>`;

// TRAVA AUTOMATICA do template acima. Compila (sem executar) cada bloco <script>
// da pagina na SUBIDA do proxy. Sem isto, um escape colapsado so apareceria como
// tabela vazia no navegador, horas depois, sem pista nenhuma. Compilar basta:
// referencias a document/fetch nao atrapalham porque nada roda.
function marketAutoTeste() {
  const blocos = MARKET_HTML.match(/<script[^>]*>([\s\S]*?)<\/script>/g) || [];
  for (const b of blocos) {
    const src = b.replace(/^<script[^>]*>/, '').replace(/<\/script>$/, '');
    if (!src.trim()) continue;
    try { new Function(src); }
    catch (e) {
      console.log(`${ts()} MARKET_HTML QUEBRADA: ${e.message} -- a pagina ` +
                  `/__market__ vai carregar sem script. Procure uma barra ` +
                  `invertida ou um "$` + `{" dentro do template literal.`);
      return false;
    }
  }
  return true;
}

// Roteamento. Devolve true quando tratou a requisicao.
// =====================================================================
// BLOCO PARA COLAR EM tools/cellenium-local-proxy.js
// Entra INTEIRO entre a linha 2386 (o "}" que fecha marketRota) e a linha 2388
// ("// ---------- HTTP: arquivos estaticos + proxy de login ----------").
// Nao depende de nada que nao ja esteja no topo do arquivo: fs, path, crypto e
// ts() ja existem (require nas linhas 12-14, ts() na linha 806).
// =====================================================================

// ---------- SCRIPTS GLOBAIS: um mesmo .lua valendo em todas as portas ----------
// Pelo MESMO motivo do minimapa e do market: o armazenamento do navegador e por
// ORIGEM e a origem inclui a PORTA. O bot persiste no write dir, que no WASM e
// IDBFS (src/shell.html, bloco "Persistencia do write dir (IDBFS)"): com 6
// portas sao 6 silos isolados e NADA que o client grave atravessa de uma porta
// para a outra. Script que tem de valer para todo personagem so pode morar aqui,
// no unico ponto comum -- este processo, em disco, fora do navegador.
//
// Um arquivo .lua POR SCRIPT (e nao um JSON com tudo dentro, como o market) de
// proposito:
//   - da para abrir a pasta no editor e mexer no script fora do jogo;
//   - da para versionar a pasta com git;
//   - o listar sai de um readdir, entao um .lua largado na pasta na mao aparece
//     no dropdown sozinho -- nao existe indice para dessincronizar do disco.
//
// NAO fica em BUILD_DIR: aquilo e saida de build e some no proximo rebuild.
const GSCRIPTS_DIR  = process.env.GSCRIPTS_DIR || 'C:/dev/global-scripts';
// Sobrescrever e apagar nunca somem com o texto: a versao anterior vai para ca.
const GSCRIPTS_LIXO = path.join(GSCRIPTS_DIR, '_lixeira');
// Script de bot de verdade tem alguns KB. 2 MB e ~100x de folga e ainda impede
// que um loop no client despeje o mundo aqui dentro.
const GS_POST_MAX   = 2 * 1024 * 1024;
const GS_MAX_NOME   = 64;
// As rotas de ESCRITA gravam Lua que o bot vai executar. O servidor so escuta em
// 127.0.0.1 (ver srv.listen la embaixo), mas qualquer site aberto no navegador
// consegue POSTar para localhost. Aceitamos requisicao sem Origin (curl, teste
// manual) e Origin das nossas proprias portas; o resto leva recusa.
// GSCRIPTS_ORIGEM_LIVRE=1 desliga a checagem -- valvula de escape caso algum
// navegador nao mande o header como esperado.
const GS_ORIGEM_LIVRE = process.env.GSCRIPTS_ORIGEM_LIVRE === '1';

// Nomes reservados do Windows. "CON.lua" NAO e um arquivo: resolve para o
// dispositivo CON. A gravacao "da certo" e some, e a leitura trava.
const GS_RESERVADOS = /^(con|prn|aux|nul|com[1-9]|lpt[1-9])$/i;

let gsSeq = 0;

// A mensagem carrega a propria cura: se algum dia um navegador mandar um Origin
// que nao previmos, o salvar falha VISIVEL e ja dizendo como destravar, em vez
// de virar um "nao salva e ninguem sabe por que".
function gsErroOrigem(req) {
  return `origem nao autorizada (${req.headers['origin']}) -- se isto for o seu ` +
         `proprio client, suba o proxy com GSCRIPTS_ORIGEM_LIVRE=1`;
}

// UNICO lugar do bloco que monta caminho dentro de GSCRIPTS_DIR.
// Devolve { arq, base } ou { erro }.
function gsCaminho(nome) {
  if (typeof nome !== 'string') return { erro: 'nome ausente' };
  // normalize('NFC'): "poção" digitado com c-cedilha composto e com cedilha
  // combinante sao a MESMA palavra na tela e DOIS arquivos diferentes no disco.
  // O trim resolve o espaco sobrando -- e o certo aqui e normalizar e nao
  // recusar: "loot " e "loot" viram a mesma chave, sem duplicata no dropdown.
  let base = nome.normalize('NFC').trim();
  // O client manda o nome SEM extensao; aceitar com ".lua" tambem evita
  // "loot.lua.lua" quando alguem copia o nome do arquivo da pasta.
  if (/\.lua$/i.test(base)) base = base.slice(0, -4).trim();
  if (!base) return { erro: 'nome vazio' };
  if (base.length > GS_MAX_NOME)
    return { erro: `nome longo demais (${base.length} > ${GS_MAX_NOME})` };
  // Separador, curinga e caractere de controle. E daqui que sai path traversal:
  // sem "/" e sem "\" um ".." nao consegue subir de pasta nenhuma.
  if (/[\\/:*?"<>|]/.test(base) || /[\x00-\x1f\x7f]/.test(base))
    return { erro: 'nome com caractere proibido (\\ / : * ? " < > | ou controle)' };
  if (/^\.+$/.test(base)) return { erro: 'nome invalido' };
  // O Windows APAGA ponto no fim do nome sozinho, entao "loot." e "loot" seriam
  // o MESMO arquivo com duas chaves diferentes no dropdown. (O espaco no fim ja
  // caiu no trim la em cima; so o ponto chega ate aqui.)
  if (/\.$/.test(base)) return { erro: 'nome nao pode terminar em ponto' };
  if (GS_RESERVADOS.test(base)) return { erro: `"${base}" e nome reservado do Windows` };
  const arq = path.join(GSCRIPTS_DIR, base + '.lua');
  // Cinto e suspensorio: mesmo com tudo acima, so aceita o que resolveu DENTRO
  // da pasta. O path.sep no fim importa -- sem ele "C:/dev/global-scripts-x"
  // passaria pelo startsWith.
  if (!path.resolve(arq).startsWith(path.resolve(GSCRIPTS_DIR) + path.sep))
    return { erro: 'nome invalido' };
  return { arq, base };
}

// Versao = hash do CONTEUDO, nao mtime. Sobrevive a edicao por fora (editor de
// texto), nao depende de relogio nem da resolucao de mtime do NTFS, e dois saves
// com o mesmo texto dao a mesma versao -- que e o certo: nao ha conflito ali.
function gsVersao(txt) {
  return crypto.createHash('sha1').update(txt, 'utf8').digest('hex').slice(0, 12);
}
function gsLe(arq) {
  try { return fs.readFileSync(arq, 'utf8'); } catch (e) { return null; }
}

// Cache de hash por arquivo. Este processo TAMBEM faz a ponte WS<->TCP do jogo
// dos 6 personagens (mesma preocupacao do comentario do mmMergeAsync): reler e
// re-hashear a pasta inteira a cada listar seria event loop parado a toa se a
// UI resolver listar num timer. Chave = tamanho + mtime, entao edicao por fora
// invalida a entrada sozinha.
const gsCache = new Map();   // arq -> { chave, versao }
function gsVersaoDe(arq, st) {
  const chave = st.size + ':' + st.mtimeMs;
  const c = gsCache.get(arq);
  if (c && c.chave === chave) return c.versao;
  const txt = gsLe(arq);
  if (txt === null) return null;
  const versao = gsVersao(txt);
  gsCache.set(arq, { chave, versao });
  return versao;
}

// A LISTA SAI DO DISCO, sempre. Sem indice = sem indice para dessincronizar.
function gsListar() {
  fs.mkdirSync(GSCRIPTS_DIR, { recursive: true });
  const out = [];
  for (const e of fs.readdirSync(GSCRIPTS_DIR, { withFileTypes: true })) {
    // isFile() pula _lixeira/; o filtro de extensao pula os .tmp-<pid>-<n> que
    // um Ctrl+C no meio de um salvar possa ter deixado para tras.
    if (!e.isFile() || !/\.lua$/i.test(e.name)) continue;
    const arq = path.join(GSCRIPTS_DIR, e.name);
    let st; try { st = fs.statSync(arq); } catch (err) { continue; }
    const versao = gsVersaoDe(arq, st);
    if (versao === null) continue;
    out.push({ nome: e.name.slice(0, -4), bytes: st.size,
               mtime: Math.round(st.mtimeMs), versao });
  }
  out.sort((a, b) => a.nome.localeCompare(b.nome));
  return { ok: true, dir: GSCRIPTS_DIR, scripts: out };
}

function gsCarregar(body) {
  const c = gsCaminho(body && body.nome);
  if (c.erro) return { erro: c.erro };
  const txt = gsLe(c.arq);
  if (txt === null) return { erro: 'nao existe: ' + c.base };
  return { ok: true, nome: c.base, codigo: txt, versao: gsVersao(txt),
           bytes: Buffer.byteLength(txt, 'utf8') };
}

// Nunca somem com texto de script de vez: a versao anterior vai para _lixeira/
// com carimbo de hora. Custa uma copia e ja salvou o dia mais de uma vez numa
// pasta compartilhada por 6 personagens.
function gsParaLixeira(arq, base, motivo) {
  try {
    fs.mkdirSync(GSCRIPTS_LIXO, { recursive: true });
    const carimbo = new Date().toISOString().replace(/[:.]/g, '-');
    fs.copyFileSync(arq, path.join(GSCRIPTS_LIXO, `${base}--${carimbo}--${motivo}.lua`));
  } catch (e) {
    console.log(`${ts()} gscripts: backup de "${base}" falhou: ${e.message}`);
  }
}

// CONCORRENCIA -- leia isto antes de mexer.
//
// As 6 portas sao LISTENERS DO MESMO PROCESSO (ver o comentario "Uma instancia
// so, varios listeners"), entao dois salvar NAO correm em paralelo: o par
// writeFileSync + renameSync abaixo e sincrono e roda inteiro num unico turno do
// event loop. Escrita truncada por concorrencia entre portas nao e possivel.
//
// O tmp + rename continua sendo necessario por OUTROS dois motivos: um carregar
// concorrente (ou o editor do usuario) nunca ve meio arquivo, e um Ctrl+C no
// meio nao deixa .lua pela metade. Mesmo padrao do mmSave, do marketGravaAgora,
// do COTA_ARQ e do COFRE_ARQ.
//
// O que de fato precisa de tratamento e PERDA DE EDICAO: dois personagens abrem
// o mesmo script, os dois salvam, e o segundo apaga o trabalho do primeiro em
// silencio. O minimapa resolve fundindo (merge associativo e comutativo), mas
// texto de Lua nao funde -- fundir daria um arquivo que nao compila. Entao aqui
// e versao otimista: quem salva diz de qual versao partiu, e divergencia vira
// RECUSA com o texto atual junto, nunca sobrescrita silenciosa.
function gsSalvar(body) {
  const c = gsCaminho(body && body.nome);
  if (c.erro) return { erro: c.erro };
  const codigo = body.codigo;
  if (typeof codigo !== 'string') return { erro: 'codigo ausente' };
  const bytes = Buffer.byteLength(codigo, 'utf8');
  if (bytes > GS_POST_MAX) return { erro: `script grande demais (${bytes}B)` };

  fs.mkdirSync(GSCRIPTS_DIR, { recursive: true });
  const atual = gsLe(c.arq);                          // null = arquivo novo
  const versaoAtual = atual === null ? '' : gsVersao(atual);
  const versaoNova  = gsVersao(codigo);

  // Salvar exatamente o que ja esta la nao e conflito nem escrita: sai fora
  // antes de tocar no disco. Cobre o caso do usuario apertar salvar duas vezes.
  if (versaoAtual === versaoNova)
    return { ok: true, nome: c.base, versao: versaoNova, bytes, semMudanca: true };

  // versaoBase ausente/vazia = grava sem checar. E o caminho do script NOVO e o
  // do "salvar assim mesmo" depois de o usuario ver o conflito na tela.
  const vBase = body.versaoBase;
  if (typeof vBase === 'string' && vBase !== '' && vBase !== versaoAtual)
    return { erro: 'conflito', nome: c.base, versao: versaoAtual,
             codigo: atual === null ? '' : atual };

  if (atual !== null) gsParaLixeira(c.arq, c.base, 'sobrescrito');
  // tmp com pid + contador em vez de ".tmp" fixo: hoje o par write+rename e
  // sincrono e um nome fixo bastaria, mas no dia em que alguem trocar isto por
  // fs.promises um tmp compartilhado vira corrupcao silenciosa.
  const tmp = c.arq + '.tmp-' + process.pid + '-' + (gsSeq++);
  try {
    fs.writeFileSync(tmp, codigo, 'utf8');
    fs.renameSync(tmp, c.arq);
  } catch (e) {
    try { fs.unlinkSync(tmp); } catch (e2) { /* tmp ja sumiu: nada a fazer */ }
    return { erro: 'falha ao gravar: ' + e.message };
  }
  gsCache.delete(c.arq);
  return { ok: true, nome: c.base, versao: versaoNova, bytes };
}

function gsApagar(body) {
  const c = gsCaminho(body && body.nome);
  if (c.erro) return { erro: c.erro };
  if (gsLe(c.arq) === null) return { erro: 'nao existe: ' + c.base };
  try {
    fs.mkdirSync(GSCRIPTS_LIXO, { recursive: true });
    const carimbo = new Date().toISOString().replace(/[:.]/g, '-');
    // rename e nao unlink: da para desfazer copiando de volta de _lixeira/.
    fs.renameSync(c.arq, path.join(GSCRIPTS_LIXO, `${c.base}--${carimbo}--apagado.lua`));
  } catch (e) { return { erro: 'falha ao apagar: ' + e.message }; }
  gsCache.delete(c.arq);
  return { ok: true, nome: c.base };
}

// Roteamento. Devolve true quando tratou a requisicao -- mesmo desenho do
// marketRota: prefixo proprio, corpo JSON, e SEMPRE 200.
function gsRota(req, res, url) {
  if (url !== '/__globalscripts__' && url.indexOf('/__globalscripts__/') !== 0) return false;

  const envia = (obj) => {
    // SEMPRE 200, com o erro no CORPO -- pelo mesmo motivo do market: no WASM o
    // POST do Lua e um fetch() que so faz r.text() e nem consulta r.ok
    // (src/framework/http/http.cpp:153), entao um 4xx chegaria no callback do
    // Lua como SUCESSO com um corpo estranho. Nao "arrumar" isto para 4xx.
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8',
                         'Access-Control-Allow-Origin': '*', 'Cache-Control': 'no-store' });
    res.end(JSON.stringify(obj));
  };
  const comCorpo = (fn) => {
    const cs = []; let n = 0;
    req.on('data', d => { n += d.length; if (n <= GS_POST_MAX) cs.push(d); });
    req.on('end', () => {
      if (n > GS_POST_MAX) { envia({ erro: 'corpo grande demais (' + n + 'B)' }); return; }
      let body = {};
      try { body = JSON.parse(Buffer.concat(cs).toString('utf8') || '{}'); }
      catch (e) { envia({ erro: 'json invalido: ' + e.message }); return; }
      try { envia(fn(body)); } catch (e) { envia({ erro: e.message }); }
    });
  };
  // Escrita so da propria origem. O client posta com URL RELATIVA, entao o
  // Origin e sempre http://localhost:<porta desta aba> (o navegador manda Origin
  // em todo POST, ate same-origin). Sem Origin = curl/teste manual, liberado.
  const origemOk = () => {
    if (GS_ORIGEM_LIVRE) return true;
    const o = req.headers['origin'];
    if (!o) return true;
    return /^http:\/\/(localhost|127\.0\.0\.1):\d+$/.test(o);
  };
  const rotulo = (b) => String((b && b.nome) || '').slice(0, 80);

  if (req.method === 'POST') {
    if (url === '/__globalscripts__/listar')   { comCorpo(() => gsListar());   return true; }
    if (url === '/__globalscripts__/carregar') { comCorpo(b => gsCarregar(b)); return true; }
    if (url === '/__globalscripts__/salvar') {
      if (!origemOk()) { envia({ erro: gsErroOrigem(req) }); return true; }
      comCorpo(b => {
        const r = gsSalvar(b);
        console.log(`${ts()} gscripts <- porta ${req.socket.localPort}: salvar "${rotulo(b)}" -> ` +
                    (r.erro ? `RECUSADO (${r.erro})`
                            : r.semMudanca ? 'sem mudanca'
                                           : `${r.bytes}B, versao ${r.versao}`));
        return r;
      });
      return true;
    }
    if (url === '/__globalscripts__/apagar') {
      if (!origemOk()) { envia({ erro: gsErroOrigem(req) }); return true; }
      comCorpo(b => {
        const r = gsApagar(b);
        console.log(`${ts()} gscripts <- porta ${req.socket.localPort}: apagar "${rotulo(b)}" -> ` +
                    (r.erro ? `RECUSADO (${r.erro})` : 'movido para _lixeira'));
        return r;
      });
      return true;
    }
    envia({ erro: 'rota desconhecida' }); return true;
  }

  // GET so para LEITURA, e so para o humano conferir pela barra do navegador.
  // O client nunca usa GET: no WASM o Http::get nunca completa (nao existe ramo
  // emscripten dentro dele -- src/framework/http/http.cpp:93-118), so o POST
  // funciona. Por isso ate o listar tem versao POST.
  if (url === '/__globalscripts__' || url === '/__globalscripts__/listar') {
    envia(gsListar()); return true;
  }
  if (url === '/__globalscripts__/carregar') {
    const qs = ((req.url || '').split('?')[1] || '');
    const q = {};
    for (const kv of qs.split('&')) {
      if (!kv) continue;
      const i = kv.indexOf('=');
      q[i < 0 ? kv : kv.slice(0, i)] = decodeURIComponent(i < 0 ? '' : kv.slice(i + 1));
    }
    envia(gsCarregar({ nome: q.nome })); return true;
  }
  envia({ erro: 'rota desconhecida' }); return true;
}

// ---------- Configs de cavebot e targetbot compartilhados entre TODAS as portas ----------
//
// Gemeo do bloco /__globalscripts__/ logo acima, e pelo MESMO motivo: o write dir
// do client WASM e IDBFS, e IDBFS e isolado POR ORIGEM -- e cada porta e uma
// origem. O cavebot que o char da :8778 gravou nao existe para o da :8779, e nao
// ha como um silo ler o outro de dentro do navegador. O unico ponto comum entre
// as portas e este processo, em disco.
//
// ACERVO SEPARADO do de scripts, de proposito. Script e config sao coisas
// diferentes, e como gsListar e um readdir cru da pasta (ver "A LISTA SAI DO
// DISCO" la em cima), dividir pasta faria os .cfg/.json aparecerem no dropdown do
// editor de scripts.
//
// Um arquivo por config, no mesmo formato que o client ja usa -- entao da para
// abrir a pasta no editor, versionar com git, e um arquivo largado na mao aparece
// na lista sozinho. No client eles moram em:
//   <configDir>/cavebot_configs/<nome>.cfg    texto stringPairList
//                                             (modules/corelib/table.lua:239)
//   <configDir>/targetbot_configs/<nome>.json json
//                                             (modules/game_bot/functions/config.lua:107)
// Aqui viram <BOTCFG_DIR>/cave/<nome>.cfg e <BOTCFG_DIR>/target/<nome>.json.
//
// NAO fica em BUILD_DIR: aquilo e saida de build e some no proximo rebuild.
const BOTCFG_DIR  = process.env.BOTCFG_DIR || 'C:/dev/bot-configs';
// Sobrescrever e apagar nunca somem com a config: a versao anterior vem para ca.
// Fica na RAIZ do acervo, irma de cave/ e target/, para que as pastas de tipo so
// tenham config de verdade dentro.
const BOTCFG_LIXO = path.join(BOTCFG_DIR, '_lixeira');

// O TIPO E LISTA FIXA, NUNCA CONCATENADO CRU NO CAMINHO. O tipo chega de JSON
// vindo do navegador; se ele virasse pedaco de path, "../.." resolveria fora do
// acervo. Aqui ele so serve de CHAVE para esta tabela -- o que nao esta na tabela
// nao vira caminho nenhum.
//
// Object.create(null) e nao {}: num objeto comum, BC_TIPOS["constructor"] devolve
// uma funcao em vez de undefined. O hasOwnProperty abaixo ja resolveria sozinho,
// mas prototipo nulo tira a pegadinha da mesa de vez.
const BC_TIPOS = Object.assign(Object.create(null), {
  cave:   { pasta: 'cave',   ext: '.cfg',  re: /\.cfg$/i,  pastaCliente: 'cavebot_configs'   },
  target: { pasta: 'target', ext: '.json', re: /\.json$/i, pastaCliente: 'targetbot_configs' },
});
const BC_TIPOS_LISTA = Object.keys(BC_TIPOS);

// Config de cavebot cheia de waypoint chega a algumas centenas de KB; 2 MB e
// muita folga e ainda impede que um loop no client despeje o mundo aqui dentro.
const BC_CFG_MAX  = 2 * 1024 * 1024;
// O corpo inteiro (o lote cabe aqui dentro).
const BC_POST_MAX = 8 * 1024 * 1024;
const BC_LOTE_MAX = 200;
// O client so deixa criar nome com menos de 30 (config.lua:188), mas arquivo
// posto na pasta na mao pode ser maior -- e recusar um nome que JA EXISTE no
// disco deixaria aquela config presa, sem como sincronizar. 64 e folgado de
// proposito.
const BC_MAX_NOME = 64;

// Mesma preocupacao do bloco de scripts: o servidor so escuta em 127.0.0.1, mas
// qualquer site aberto no navegador consegue POSTar para localhost. Aceita sem
// Origin (curl, teste manual) e Origin das nossas portas; o resto leva recusa.
// Honra tambem GSCRIPTS_ORIGEM_LIVRE: quem ja precisou da valvula de escape para
// os scripts nao vai querer descobrir a mesma parede duas vezes.
const BC_ORIGEM_LIVRE = process.env.BOTCFG_ORIGEM_LIVRE === '1' || GS_ORIGEM_LIVRE;

// Nomes reservados do Windows. "CON.cfg" NAO e um arquivo: resolve para o
// dispositivo CON. A gravacao "da certo" e some, e a leitura trava.
const BC_RESERVADOS = /^(con|prn|aux|nul|com[1-9]|lpt[1-9])$/i;

let bcSeq = 0;

function bcErroOrigem(req) {
  return `origem nao autorizada (${req.headers['origin']}) -- se isto for o seu ` +
         `proprio client, suba o proxy com BOTCFG_ORIGEM_LIVRE=1`;
}

// UNICO lugar do bloco que monta caminho dentro de BOTCFG_DIR.
//
// Gemeo proposital de gsCaminho: as regras de nome sao as mesmas, so mudam a
// extensao e a raiz. Preferi repetir vinte linhas a generalizar gsCaminho, porque
// mexer no bloco de scripts -- que ja esta testado e ja esta guardando trabalho do
// usuario -- para servir a um bloco novo e trocar risco por elegancia.
//
// Devolve { arq, dir, base, tipo, t } ou { erro }.
function bcCaminho(tipo, nome) {
  if (typeof tipo !== 'string' || !Object.prototype.hasOwnProperty.call(BC_TIPOS, tipo))
    return { erro: `tipo invalido (use ${BC_TIPOS_LISTA.join(' ou ')})` };
  const t = BC_TIPOS[tipo];
  if (typeof nome !== 'string') return { erro: 'nome ausente' };
  // normalize('NFC'): "poção" digitado com c-cedilha composto e com cedilha
  // combinante sao a MESMA palavra na tela e DOIS arquivos diferentes no disco.
  let base = nome.normalize('NFC').trim();
  // O client manda o nome SEM extensao (Config.list corta ".cfg"/".json" --
  // modules/game_bot/functions/config.lua:28). Aceitar com extensao evita
  // "loot.json.json" quando alguem copia o nome do arquivo direto da pasta.
  if (t.re.test(base)) base = base.slice(0, -t.ext.length).trim();
  if (!base) return { erro: 'nome vazio' };
  if (base.length > BC_MAX_NOME)
    return { erro: `nome longo demais (${base.length} > ${BC_MAX_NOME})` };
  // Separador, curinga e caractere de controle. E daqui que sai path traversal:
  // sem "/" e sem "\" um ".." nao consegue subir de pasta nenhuma.
  if (/[\\/:*?"<>|]/.test(base) || /[\x00-\x1f\x7f]/.test(base))
    return { erro: 'nome com caractere proibido (\\ / : * ? " < > | ou controle)' };
  if (/^\.+$/.test(base)) return { erro: 'nome invalido' };
  // O Windows APAGA ponto no fim do nome sozinho, entao "loot." e "loot" seriam o
  // MESMO arquivo com duas chaves diferentes na lista.
  if (/\.$/.test(base)) return { erro: 'nome nao pode terminar em ponto' };
  if (BC_RESERVADOS.test(base)) return { erro: `"${base}" e nome reservado do Windows` };
  const dir = path.join(BOTCFG_DIR, t.pasta);
  const arq = path.join(dir, base + t.ext);
  // Cinto e suspensorio: mesmo com tudo acima, so aceita o que resolveu DENTRO da
  // pasta do tipo. O path.sep no fim importa -- sem ele "C:/dev/bot-configs/cave-x"
  // passaria pelo startsWith.
  if (!path.resolve(arq).startsWith(path.resolve(dir) + path.sep))
    return { erro: 'nome invalido' };
  return { arq, dir, base, tipo, t };
}

// =====================================================================
// COMPARACAO DE CONTEUDO -- por que NAO e byte a byte
// =====================================================================
// Byte a byte daria FALSO CONFLITO em dois casos que acontecem sozinhos, sem
// ninguem ter mudado nada. E falso conflito aqui e quase tao ruim quanto perder
// dado: o usuario ve "ja existe com conteudo diferente" em cima de duas configs
// identicas e nao tem o que fazer para resolver.
//
// 1) FIM DE LINHA E BOM. O client sempre grava LF: table.encodeStringPairList
//    concatena "\n" (modules/corelib/table.lua:243-245) e o writeFileContents do
//    C++ despeja os bytes crus, sem traducao (resourcemanager.cpp:490-493). Mas a
//    graca de o acervo ser uma pasta e poder abrir o .cfg no editor -- e editor de
//    Windows devolve CRLF, e o PowerShell ainda prefixa BOM. Depois de uma
//    espiada dessas, o MESMO waypoint viraria "conteudo diferente" para sempre.
//
// 2) ORDEM DE CHAVE DO JSON. O targetbot grava com json.encode (config.lua:107) e
//    o encoder percorre `pairs(val)` SEM ordenar (modules/corelib/json.lua:105).
//    pairs() e ordem de hash: a MESMA tabela salva em duas portas pode sair com as
//    chaves em ordens diferentes. Byte a byte isso e um conflito eterno.
//
// Entao a comparacao e por FORMA CANONICA:
//   - texto:  tira BOM, troca CRLF/CR por LF, ignora linha em branco no FIM.
//   - target: alem disso, faz parse do json e re-serializa com as chaves
//             ORDENADAS recursivamente.
//
// O QUE NAO E NORMALIZADO, DE PROPOSITO:
//   - ordem das linhas do .cfg e ordem de array no json. Waypoint de cavebot e
//     SEQUENCIA e lista de alvo do targetbot e PRIORIDADE: mesma lista noutra
//     ordem e outra caverna e outro comportamento. Ordenar "para comparar" acharia
//     iguais duas configs que fazem coisas diferentes.
//   - espaco no meio e no fim de linha. Normalizar demais e perigoso na direcao
//     CONTRARIA: duas configs consideradas iguais nao sao gravadas, entao um falso
//     "igual" tambem perde trabalho -- e esse perde em silencio, sem nem avisar.
//
// A forma canonica so serve para COMPARAR. O que vai para o disco e o texto do
// client, intacto.
function bcTextoCanon(txt) {
  return txt.replace(/^\uFEFF/, '')   // BOM do Bloco de Notas / Out-File
            .replace(/\r\n?/g, '\n')  // CRLF e CR sozinho (Mac antigo)
            .replace(/\n+$/, '');     // linha em branco sobrando no fim
}

// Serializa com chave ordenada, recursivo, sem espaco. Array MANTEM a ordem.
function bcJsonEstavel(v) {
  if (v === null || typeof v !== 'object') return JSON.stringify(v);
  if (Array.isArray(v)) return '[' + v.map(bcJsonEstavel).join(',') + ']';
  return '{' + Object.keys(v).sort().map(
    k => JSON.stringify(k) + ':' + bcJsonEstavel(v[k])).join(',') + '}';
}

// Devolve { canon, modo }. O `modo` vai junto na resposta e no log: quando uma
// recusa acontecer, da para saber por qual criterio o servidor comparou.
function bcCanon(tipo, txt) {
  const base = bcTextoCanon(txt);
  // Arquivo vazio e valido para os dois lados: o Config.setup cria .cfg com "" e
  // o Config.load trata conteudo com menos de 2 caracteres como tabela vazia
  // (config.lua:59 e 198). Sem este ramo, um .json vazio cairia como "json
  // invalido" logo abaixo e seria recusado a toa.
  if (base.trim() === '') return { canon: '', modo: 'vazio' };
  if (tipo === 'target') {
    try {
      return { canon: bcJsonEstavel(JSON.parse(base)), modo: 'json' };
    } catch (e) {
      // json quebrado (editado na mao pela metade, gravacao antiga truncada): cai
      // para comparacao de texto em vez de explodir. Conservador de proposito --
      // e o modo aparece na resposta, entao nao e um silencio.
      return { canon: base, modo: 'texto(json invalido)' };
    }
  }
  return { canon: base, modo: 'texto' };
}

// Versao = hash da FORMA CANONICA. Sobrevive a edicao por fora, nao depende de
// relogio nem da resolucao de mtime do NTFS, e -- diferente do bloco de scripts --
// tambem nao muda quando um editor so trocou o fim de linha.
function bcVersaoDoCanon(canon) {
  return crypto.createHash('sha1').update(canon, 'utf8').digest('hex').slice(0, 12);
}
function bcLe(arq) {
  try { return fs.readFileSync(arq, 'utf8'); } catch (e) { return null; }
}

// Cache de versao por arquivo. Este processo TAMBEM faz a ponte WS<->TCP do jogo
// dos personagens: reler, canonizar e re-hashear a pasta inteira a cada listar
// seria event loop parado a toa se a UI resolver listar num timer. Aqui pesa mais
// que no bloco de scripts, porque canonizar json e parse + sort, nao so hash.
// Chave = tamanho + mtime, entao edicao por fora invalida a entrada sozinha.
const bcCache = new Map();   // arq -> { chave, versao, modo }
function bcVersaoDe(tipo, arq, st) {
  const chave = st.size + ':' + st.mtimeMs;
  const c = bcCache.get(arq);
  if (c && c.chave === chave) return c;
  const txt = bcLe(arq);
  if (txt === null) return null;
  const k = bcCanon(tipo, txt);
  const v = { chave, versao: bcVersaoDoCanon(k.canon), modo: k.modo };
  bcCache.set(arq, v);
  return v;
}

// A LISTA SAI DO DISCO, sempre. Sem indice = sem indice para dessincronizar.
function bcListarTipo(tipo) {
  const t = BC_TIPOS[tipo];
  const dir = path.join(BOTCFG_DIR, t.pasta);
  fs.mkdirSync(dir, { recursive: true });
  const out = [];
  for (const e of fs.readdirSync(dir, { withFileTypes: true })) {
    // O filtro de extensao pula os .tmp-<pid>-<n> que um Ctrl+C no meio de um
    // salvar possa ter deixado para tras.
    if (!e.isFile() || !t.re.test(e.name)) continue;
    const arq = path.join(dir, e.name);
    let st; try { st = fs.statSync(arq); } catch (err) { continue; }
    const v = bcVersaoDe(tipo, arq, st);
    if (v === null) continue;
    out.push({ nome: e.name.slice(0, -t.ext.length), bytes: st.size,
               mtime: Math.round(st.mtimeMs), versao: v.versao, modo: v.modo });
  }
  out.sort((a, b) => a.nome.localeCompare(b.nome));
  return out;
}

// Sem `tipo` lista os dois -- uma ida so para montar a tela inteira. Isso importa
// no WASM: cada POST e um fetch cujo callback chega DEPOIS, e duas chamadas
// viram duas ordens de chegada para a UI ter de tratar.
// A resposta carrega pastaCliente/ext para o lado Lua nao ter de repetir de cor
// os nomes "cavebot_configs"/"targetbot_configs".
function bcListar(body) {
  const pedido = body && body.tipo;
  let tipos = BC_TIPOS_LISTA;
  if (typeof pedido === 'string' && pedido !== '') {
    if (!Object.prototype.hasOwnProperty.call(BC_TIPOS, pedido))
      return { erro: `tipo invalido (use ${BC_TIPOS_LISTA.join(' ou ')})` };
    tipos = [pedido];
  }
  const r = { ok: true, dir: BOTCFG_DIR, tipos: {} };
  for (const tipo of tipos) {
    r.tipos[tipo] = { pastaCliente: BC_TIPOS[tipo].pastaCliente,
                      ext: BC_TIPOS[tipo].ext,
                      configs: bcListarTipo(tipo) };
  }
  return r;
}

function bcCarregar(body) {
  const c = bcCaminho(body && body.tipo, body && body.nome);
  if (c.erro) return { erro: c.erro };
  const txt = bcLe(c.arq);
  if (txt === null) return { erro: `nao existe: ${c.tipo}/${c.base}` };
  const k = bcCanon(c.tipo, txt);
  return { ok: true, tipo: c.tipo, nome: c.base, conteudo: txt,
           versao: bcVersaoDoCanon(k.canon), modo: k.modo,
           bytes: Buffer.byteLength(txt, 'utf8') };
}

// Nunca somem com a config de vez: a versao anterior vai para _lixeira/ com
// carimbo de hora. Custa uma copia e ja salvou o dia mais de uma vez.
function bcParaLixeira(c, motivo) {
  try {
    fs.mkdirSync(BOTCFG_LIXO, { recursive: true });
    const carimbo = new Date().toISOString().replace(/[:.]/g, '-');
    fs.copyFileSync(c.arq, path.join(BOTCFG_LIXO,
      `${c.tipo}--${c.base}--${carimbo}--${motivo}${c.t.ext}`));
  } catch (e) {
    console.log(`${ts()} botconfigs: backup de "${c.tipo}/${c.base}" falhou: ${e.message}`);
  }
}

function bcGrava(c, conteudo) {
  // tmp + rename pelos mesmos motivos do bloco de scripts: um carregar concorrente
  // (ou o editor do usuario) nunca ve meio arquivo, e um Ctrl+C no meio nao deixa
  // config pela metade. O par write+rename e sincrono e roda inteiro num turno do
  // event loop, entao duas portas nao se atropelam -- as portas sao listeners do
  // MESMO processo.
  const tmp = c.arq + '.tmp-' + process.pid + '-' + (bcSeq++);
  try {
    fs.writeFileSync(tmp, conteudo, 'utf8');
    fs.renameSync(tmp, c.arq);
  } catch (e) {
    try { fs.unlinkSync(tmp); } catch (e2) { /* tmp ja sumiu: nada a fazer */ }
    return { erro: 'falha ao gravar: ' + e.message };
  }
  bcCache.delete(c.arq);
  return null;
}

// =====================================================================
// A REGRA DE RECUSA -- e por que existe um jeito de forcar, item a item
// =====================================================================
// A decisao do usuario e "recusa e avisa": se o nome ja existe do outro lado com
// conteudo DIFERENTE, nao sobrescreve. Recusa aquele item, diz qual foi, e segue
// com os demais. Nada de ultima gravacao vence, nada de renomear sozinho.
//
// Mas recusar PARA SEMPRE tambem nao serve. Dois personagens tem cada um o seu
// "config_name", com conteudos diferentes -- isso ja aconteceu nesta casa. Sem
// nenhuma saida, o nome fica travado, e a saida que sobra e apagar pela rota
// /apagar e salvar por cima: isso e forcar SEM ver o que se perde. Ou seja, nao
// ter override nao evita a sobrescrita -- so empurra o usuario para o caminho
// mais perigoso, o que nao mostra o outro lado antes.
//
// Por isso o override existe, mas NAO e um `forcar: true`. Booleano e exatamente
// o que permite o lote silencioso que o usuario proibiu: ligado uma vez no loop,
// vale para os trinta itens. Aqui o campo e:
//
//     substituir: "<versao que o servidor devolveu na recusa>"
//
// que e o hash da forma canonica do conteudo que ESTAVA no servidor quando o
// usuario olhou e decidiu. Tres consequencias, todas de proposito:
//   - E POR ITEM: cada nome tem hash diferente, entao nao existe um valor unico
//     que sirva para o lote inteiro. Nao da nem para escrever o "forcar tudo".
//   - So pode ter vindo de uma resposta anterior deste servidor (listar, carregar
//     ou a propria recusa), entao pressupoe que alguem VIU o outro lado.
//   - Se o arquivo mudou entre o aviso e a confirmacao, o hash nao bate mais e a
//     recusa volta com o conteudo novo. Uma janela de confirmacao esquecida aberta
//     nao apaga uma terceira versao que chegou no meio.
// E mesmo autorizado, o conteudo anterior vai para _lixeira/ ANTES de gravar.
function bcSalvar(item) {
  const rot = (x) => String(x === undefined || x === null ? '' : x).slice(0, 80);
  const eco = { tipo: rot(item && item.tipo), nome: rot(item && item.nome) };
  const c = bcCaminho(item && item.tipo, item && item.nome);
  if (c.erro) return Object.assign({ erro: c.erro }, eco);
  eco.tipo = c.tipo; eco.nome = c.base;

  const conteudo = item.conteudo;
  if (typeof conteudo !== 'string') return Object.assign({ erro: 'conteudo ausente' }, eco);
  const bytes = Buffer.byteLength(conteudo, 'utf8');
  if (bytes > BC_CFG_MAX) return Object.assign({ erro: `config grande demais (${bytes}B)` }, eco);

  const novo = bcCanon(c.tipo, conteudo);
  // Config quebrada NAO entra no acervo. Se entrar, quem descobre e o outro
  // personagem, horas depois, com um erro dentro do jogo -- e este e o unico ponto
  // que ve o arquivo antes de ele viajar para as outras portas.
  if (c.tipo === 'target' && novo.modo === 'texto(json invalido)')
    return Object.assign({ erro: 'json invalido -- nao gravo config que o client nao consegue ler' }, eco);
  // Tipo trocado: mandar o .json do targetbot na rota do cavebot. Um .cfg de
  // waypoint comeca com "goto:", "label:"...; comecar com { ou [ E fazer parse de
  // json completo nao acontece por acaso.
  if (c.tipo === 'cave' && novo.modo === 'texto' && /^[[{]/.test(novo.canon)) {
    try { JSON.parse(novo.canon);
      return Object.assign({ erro: 'isto parece json -- tipo trocado? cavebot e .cfg (stringPairList)' }, eco);
    } catch (e) { /* nao e json: segue, e .cfg mesmo */ }
  }

  fs.mkdirSync(c.dir, { recursive: true });
  const atual = bcLe(c.arq);

  if (atual === null) {                     // nome livre: grava e pronto
    const err = bcGrava(c, conteudo);
    if (err) return Object.assign(err, eco);
    return Object.assign({ ok: true, criado: true, versao: bcVersaoDoCanon(novo.canon),
                           bytes, modo: novo.modo }, eco);
  }

  const velho = bcCanon(c.tipo, atual);
  const versaoAtual = bcVersaoDoCanon(velho.canon);
  // Mesmo conteudo (a menos de fim de linha e ordem de chave): nao e conflito e
  // nao e escrita. Sai antes de tocar no disco -- cobre tanto o "salvar duas
  // vezes" quanto o caso comum de as duas portas ja estarem em dia.
  if (versaoAtual === bcVersaoDoCanon(novo.canon))
    return Object.assign({ ok: true, semMudanca: true, versao: versaoAtual,
                           bytes, modo: velho.modo }, eco);

  const sub = item.substituir;
  if (typeof sub !== 'string' || sub === '') {
    // A RECUSA. Vai junto o conteudo atual do servidor para o client conseguir
    // MOSTRAR o que ha do outro lado -- e a versao, que e o token que autoriza a
    // substituicao daquele item se o usuario decidir por ela.
    return Object.assign({ erro: 'ja existe com conteudo diferente', versao: versaoAtual,
                           conteudo: atual, bytes: Buffer.byteLength(atual, 'utf8'),
                           modo: velho.modo }, eco);
  }
  if (sub !== versaoAtual) {
    return Object.assign({ erro: 'mudou enquanto voce decidia -- confira de novo',
                           versao: versaoAtual, conteudo: atual,
                           bytes: Buffer.byteLength(atual, 'utf8'), modo: velho.modo }, eco);
  }

  bcParaLixeira(c, 'sobrescrito');
  const err = bcGrava(c, conteudo);
  if (err) return Object.assign(err, eco);
  return Object.assign({ ok: true, substituido: true, versaoAnterior: versaoAtual,
                         versao: bcVersaoDoCanon(novo.canon), bytes, modo: novo.modo }, eco);
}

// Lote: e a forma natural do que o usuario pediu -- "recusa aquele item, avisa
// quais recusou, e segue com os demais". Cada item traz o SEU proprio
// `substituir`, entao o lote nao abre brecha para forcar tudo de uma vez.
//
// Repare no ok:true mesmo com item recusado: quem deu certo foi a ROTA. Quem
// chamar tem de olhar `recusados` / `resultados`, nunca so o ok.
//
// A recusa de UM item devolve junto o conteudo que esta no servidor, para a tela
// de comparacao. Num LOTE isso nao cabe: 200 itens de 200 KB seriam 40 MB de
// resposta para um fetch() do WASM engolir. Entao aqui o texto sai fora e fica o
// aviso -- quem for abrir a comparacao daquele item pede o texto no /carregar,
// que e uma chamada so, do item que o usuario de fato quis olhar. A versao
// continua vindo: e ela que autoriza a substituicao depois.
function bcSalvarLote(body) {
  const itens = body && body.itens;
  if (!Array.isArray(itens)) return { erro: 'itens ausente (esperado uma lista)' };
  if (itens.length > BC_LOTE_MAX)
    return { erro: `lote grande demais (${itens.length} > ${BC_LOTE_MAX})` };
  const resultados = itens.map(i => {
    const r = bcSalvar(i);
    if (typeof r.conteudo === 'string') { delete r.conteudo; r.conteudoOmitido = true; }
    return r;
  });
  const conta = (f) => resultados.filter(f).length;
  return { ok: true, total: resultados.length,
           gravados:   conta(r => r.ok && (r.criado || r.substituido)),
           semMudanca: conta(r => r.ok && r.semMudanca),
           recusados:  conta(r => !!r.erro),
           resultados };
}

function bcApagar(body) {
  const c = bcCaminho(body && body.tipo, body && body.nome);
  if (c.erro) return { erro: c.erro };
  if (bcLe(c.arq) === null) return { erro: `nao existe: ${c.tipo}/${c.base}` };
  try {
    fs.mkdirSync(BOTCFG_LIXO, { recursive: true });
    const carimbo = new Date().toISOString().replace(/[:.]/g, '-');
    // rename e nao unlink: da para desfazer copiando de volta de _lixeira/.
    fs.renameSync(c.arq, path.join(BOTCFG_LIXO,
      `${c.tipo}--${c.base}--${carimbo}--apagado${c.t.ext}`));
  } catch (e) { return { erro: 'falha ao apagar: ' + e.message }; }
  bcCache.delete(c.arq);
  return { ok: true, tipo: c.tipo, nome: c.base };
}

// Roteamento. Devolve true quando tratou a requisicao -- mesmo desenho do gsRota:
// prefixo proprio, corpo JSON, e SEMPRE 200.

// ===========================================================================
// PERFIL POR PERSONAGEM
// ===========================================================================
// Os ARQUIVOS de script (cave, target, global scripts) sao compartilhados por
// todos -- isso ja existia. O que nao existia e o ESTADO: qual cave estava
// selecionado, qual target, quais scripts ligados, ajustes de HP. Isso e por
// PERSONAGEM, nao por porta: o mesmo char abre em qualquer porta e reencontra
// o que estava valendo no ultimo login.
const PERFIS_DIR = process.env.PERFIS_DIR || 'C:/dev/bot-perfis';
const PERFIL_MAX = 512 * 1024;

function perfilArq(personagem) {
  const nome = String(personagem || '').trim();
  if (!nome) throw new Error('personagem vazio');
  // Mesma regra dos outros: nada de separador nem "..", para o nome nao
  // escapar da pasta.
  if (/[\/:*?"<>|]/.test(nome) || nome.includes('..')) throw new Error('nome invalido');
  return path.join(PERFIS_DIR, nome.replace(/\s+/g, '_') + '.json');
}

function perfilCarregar(b) {
  const arq = perfilArq(b && b.personagem);
  if (!fs.existsSync(arq)) return { ok: true, novo: true, dados: {} };
  try { return { ok: true, dados: JSON.parse(fs.readFileSync(arq, 'utf8') || '{}') }; }
  catch (e) { return { erro: 'perfil corrompido: ' + e.message }; }
}

function perfilSalvar(b) {
  const arq = perfilArq(b && b.personagem);
  const dados = (b && b.dados) || {};
  const txt = JSON.stringify(dados, null, 2);
  if (txt.length > PERFIL_MAX) return { erro: 'perfil grande demais' };
  fs.mkdirSync(PERFIS_DIR, { recursive: true });
  fs.writeFileSync(arq, txt, 'utf8');
  return { ok: true, bytes: txt.length };
}

function perfilListar() {
  fs.mkdirSync(PERFIS_DIR, { recursive: true });
  const out = [];
  for (const f of fs.readdirSync(PERFIS_DIR)) {
    if (!f.endsWith('.json')) continue;
    const st = fs.statSync(path.join(PERFIS_DIR, f));
    let dados = {};
    try { dados = JSON.parse(fs.readFileSync(path.join(PERFIS_DIR, f), 'utf8') || '{}'); } catch (e) {}
    out.push({ nome: f.replace(/\.json$/, ''), atualizado: st.mtime.toISOString(),
               bytes: st.size, dados });
  }
  out.sort((a, b2) => a.nome.localeCompare(b2.nome));
  return { ok: true, perfis: out };
}


// Pagina de gerencia do bot, servida em /bot (e /painel). O HTML fica em
// tools/painel-bot.html, lado a lado com este arquivo -- editar a pagina nao
// exige mexer no proxy nem reinicia-lo, basta recarregar o navegador.
function painelRota(req, res, url) {
  const u = url.split('?')[0];
  if (u !== '/bot' && u !== '/bot/' && u !== '/painel' && u !== '/painel/') return false;
  const arq = path.join(__dirname, 'painel-bot.html');
  fs.readFile(arq, (err, buf) => {
    if (err) {
      res.writeHead(500, { 'Content-Type': 'text/plain; charset=utf-8' });
      res.end('painel-bot.html nao encontrado em ' + arq);
      return;
    }
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8',
                         'Cache-Control': 'no-store' });
    res.end(buf);
  });
  return true;
}

function perfilRota(req, res, url) {
  if (url !== '/__perfil__' && url.indexOf('/__perfil__/') !== 0) return false;
  const envia = (obj) => {
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8',
                         'Access-Control-Allow-Origin': '*', 'Cache-Control': 'no-store' });
    res.end(JSON.stringify(obj));
  };
  const comCorpo = (fn) => {
    const cs = []; let n = 0;
    req.on('data', d => { n += d.length; if (n <= PERFIL_MAX * 2) cs.push(d); });
    req.on('end', () => {
      let body = {};
      try { body = JSON.parse(Buffer.concat(cs).toString('utf8') || '{}'); }
      catch (e) { envia({ erro: 'json invalido: ' + e.message }); return; }
      try { envia(fn(body)); } catch (e) { envia({ erro: e.message }); }
    });
  };
  if (req.method === 'POST') {
    if (url === '/__perfil__/carregar') { comCorpo(b => perfilCarregar(b)); return true; }
    if (url === '/__perfil__/salvar')   { comCorpo(b => perfilSalvar(b));   return true; }
    if (url === '/__perfil__/listar')   { comCorpo(() => perfilListar());   return true; }
  }
  if (req.method === 'GET' && (url === '/__perfil__' || url === '/__perfil__/listar')) {
    envia(perfilListar()); return true;
  }
  envia({ erro: 'rota desconhecida: ' + url });
  return true;
}

function bcRota(req, res, url) {
  if (url !== '/__botconfigs__' && url.indexOf('/__botconfigs__/') !== 0) return false;

  const envia = (obj) => {
    // SEMPRE 200, com o erro no CORPO. No WASM o POST do Lua e um fetch() que so
    // faz r.text() e nem consulta r.ok (src/framework/http/http.cpp:153-155):
    // um 4xx chegaria no callback do Lua como SUCESSO, com um corpo estranho.
    // Aqui isso seria pior que no bloco de scripts -- uma recusa de colisao lida
    // como sucesso e exatamente o "achei que salvou" que estamos evitando.
    // Nao "arrumar" isto para 4xx.
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8',
                         'Access-Control-Allow-Origin': '*', 'Cache-Control': 'no-store' });
    res.end(JSON.stringify(obj));
  };
  const comCorpo = (fn) => {
    const cs = []; let n = 0;
    req.on('data', d => { n += d.length; if (n <= BC_POST_MAX) cs.push(d); });
    req.on('end', () => {
      if (n > BC_POST_MAX) { envia({ erro: 'corpo grande demais (' + n + 'B)' }); return; }
      let body = {};
      try { body = JSON.parse(Buffer.concat(cs).toString('utf8') || '{}'); }
      catch (e) { envia({ erro: 'json invalido: ' + e.message }); return; }
      try { envia(fn(body)); } catch (e) { envia({ erro: e.message }); }
    });
  };
  // Escrita so da propria origem. O client posta com URL RELATIVA, entao o Origin
  // e sempre http://localhost:<porta desta aba>. Sem Origin = curl, liberado.
  const origemOk = () => {
    if (BC_ORIGEM_LIVRE) return true;
    const o = req.headers['origin'];
    if (!o) return true;
    return /^http:\/\/(localhost|127\.0\.0\.1):\d+$/.test(o);
  };
  const rotulo = (b) => `${String((b && b.tipo) || '?')}/${String((b && b.nome) || '')}`.slice(0, 90);
  const porta = req.socket.localPort;

  if (req.method === 'POST') {
    if (url === '/__botconfigs__/listar')   { comCorpo(b => bcListar(b));   return true; }
    if (url === '/__botconfigs__/carregar') { comCorpo(b => bcCarregar(b)); return true; }
    if (url === '/__botconfigs__/salvar') {
      if (!origemOk()) { envia({ erro: bcErroOrigem(req) }); return true; }
      comCorpo(b => {
        const r = bcSalvar(b);
        console.log(`${ts()} botconfigs <- porta ${porta}: salvar "${rotulo(b)}" -> ` +
                    (r.erro ? `RECUSADO (${r.erro})`
                            : r.semMudanca ? 'sem mudanca'
                            : r.substituido ? `SUBSTITUIDO (anterior ${r.versaoAnterior} foi para _lixeira), ${r.bytes}B`
                                            : `${r.bytes}B, versao ${r.versao}`));
        return r;
      });
      return true;
    }
    if (url === '/__botconfigs__/salvar-lote') {
      if (!origemOk()) { envia({ erro: bcErroOrigem(req) }); return true; }
      comCorpo(b => {
        const r = bcSalvarLote(b);
        if (r.erro) {
          console.log(`${ts()} botconfigs <- porta ${porta}: lote RECUSADO (${r.erro})`);
          return r;
        }
        console.log(`${ts()} botconfigs <- porta ${porta}: lote de ${r.total} -> ` +
                    `${r.gravados} gravados, ${r.semMudanca} sem mudanca, ${r.recusados} recusados`);
        // Recusa item a item no log tambem: o "avisa quais recusou" tem de estar
        // no console do proxy, nao so na tela do client.
        for (const x of r.resultados)
          if (x.erro) console.log(`${ts()} botconfigs   recusado ${x.tipo}/${x.nome}: ${x.erro}`);
        return r;
      });
      return true;
    }
    if (url === '/__botconfigs__/apagar') {
      if (!origemOk()) { envia({ erro: bcErroOrigem(req) }); return true; }
      comCorpo(b => {
        const r = bcApagar(b);
        console.log(`${ts()} botconfigs <- porta ${porta}: apagar "${rotulo(b)}" -> ` +
                    (r.erro ? `RECUSADO (${r.erro})` : 'movido para _lixeira'));
        return r;
      });
      return true;
    }
    envia({ erro: 'rota desconhecida' }); return true;
  }

  // GET so para LEITURA, e so para o humano conferir pela barra do navegador.
  // O client nunca usa GET: no WASM o Http::get nunca completa -- o corpo dele
  // esta inteiro sob #ifndef __EMSCRIPTEN__ e o boost::asio::post cai num io_service
  // que ninguem bombeia (src/framework/http/http.cpp:93-121). So o POST tem ramo
  // proprio de emscripten. Por isso ate o listar tem versao POST.
  const q = {};
  for (const kv of ((req.url || '').split('?')[1] || '').split('&')) {
    if (!kv) continue;
    const i = kv.indexOf('=');
    q[i < 0 ? kv : kv.slice(0, i)] = decodeURIComponent(i < 0 ? '' : kv.slice(i + 1));
  }
  if (url === '/__botconfigs__' || url === '/__botconfigs__/listar') {
    envia(bcListar({ tipo: q.tipo })); return true;
  }
  if (url === '/__botconfigs__/carregar') {
    envia(bcCarregar({ tipo: q.tipo, nome: q.nome })); return true;
  }
  envia({ erro: 'rota desconhecida' }); return true;
}

function marketRota(req, res, url) {
  if (url !== '/__market__' && url.indexOf('/__market__/') !== 0) return false;

  const qs = ((req.url || '').split('?')[1] || '');
  const q = {};
  for (const kv of qs.split('&')) {
    if (!kv) continue;
    const i = kv.indexOf('=');
    q[i < 0 ? kv : kv.slice(0, i)] = decodeURIComponent(i < 0 ? '' : kv.slice(i + 1));
  }
  const envia = (obj) => {
    // SEMPRE 200, com o erro no CORPO. No WASM o POST do client e um fetch() do
    // navegador e fetch so REJEITA em falha de rede: um 400 chegaria no Lua como
    // SUCESSO e o bot seguiria varrendo achando que gravou. Erro no corpo o bot
    // consegue ver. Nao "arrumar" isto para 4xx.
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8',
                         'Access-Control-Allow-Origin': '*', 'Cache-Control': 'no-store' });
    res.end(JSON.stringify(obj));
  };
  const comCorpo = (fn) => {
    const cs = []; let n = 0;
    req.on('data', d => { n += d.length; if (n <= MARKET_POST_MAX) cs.push(d); });
    req.on('end', () => {
      if (n > MARKET_POST_MAX) { envia({ erro: 'lote grande demais (' + n + 'B)' }); return; }
      let body = {};
      try { body = JSON.parse(Buffer.concat(cs).toString('utf8') || '{}'); }
      catch (e) { envia({ erro: 'json invalido: ' + e.message }); return; }
      try { envia(fn(body)); } catch (e) { envia({ erro: e.message }); }
    });
  };

  if (req.method === 'POST') {
    if (url === '/__market__/ingest') {
      comCorpo(b => {
        const r = marketIngest(b, req.socket.localPort);
        console.log(`${ts()} market <- ${r.mundo}: ${r.recebidos} itens ` +
                    `(${r.novos} novos, ${r.atualizados} atualizados) -> ${r.itens} no total`);
        return r;
      });
      return true;
    }
    if (url === '/__market__/estado') { comCorpo(b => marketEstado(b)); return true; }
    if (url === '/__market__/limpar') { comCorpo(b => marketLimpar(b)); return true; }
    envia({ erro: 'rota desconhecida' }); return true;
  }

  if (url === '/__market__') {
    res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8', 'Cache-Control': 'no-store' });
    res.end(MARKET_HTML); return true;
  }
  if (url === '/__market__/progresso') { envia(marketProgresso(q.mundo)); return true; }
  if (url === '/__market__/dados') { envia(marketSnapshot(q.mundo)); return true; }
  if (url === '/__market__/detalhes') { envia(marketDetalhes(q.mundo, q.id, q.tier)); return true; }
  if (url === '/__market__/dados.csv') {
    res.writeHead(200, { 'Content-Type': 'text/csv; charset=utf-8',
      'Content-Disposition': 'attachment; filename="market.csv"',
      'Access-Control-Allow-Origin': '*' });
    res.end(marketCsv(q.mundo)); return true;
  }
  envia({ erro: 'rota desconhecida' }); return true;
}

// ---------- HTTP: arquivos estaticos + proxy de login ----------
const handleRequest = (req, res) => {
  const url = (req.url || '/').split('?')[0];

  // Preflight CORS. Um POST com Content-Type: application/json nao e requisicao
  // "simples": o navegador manda um OPTIONS antes. Sem resposta a esse OPTIONS o
  // fetch morre com "TypeError: Failed to fetch" e o client so mostra
  // "Login Error", sem pista nenhuma. So aparecia ao rodar uma SEGUNDA instancia
  // noutra porta (para um segundo personagem): a pagina em :8779 postando o
  // login em :8778 e cross-origin, enquanto na porta unica tudo era same-origin
  // e nunca havia preflight.
  if (req.method === 'OPTIONS') {
    res.writeHead(204, {
      'Access-Control-Allow-Origin': '*',
      'Access-Control-Allow-Methods': 'GET, POST, OPTIONS',
      'Access-Control-Allow-Headers': 'Content-Type',
      'Access-Control-Max-Age': '86400'
    });
    res.end();
    return;
  }

  // Rotas de descartaveis. Todas respondem JSON e saem DIRETO (ver bloco
  // TEMP-MAIL / TEMP-SMS): nenhuma toca o pool Webshare.
  if (url.indexOf('/__cofre__/') === 0 || url === '/__fixar__') {
    const envia = (obj, code) => {
      res.writeHead(code || 200, { 'Content-Type': 'application/json; charset=utf-8', 'Access-Control-Allow-Origin': '*' });
      res.end(JSON.stringify(obj));
    };
    const falha = e => envia({ erro: e.message }, 400);
    // Senha-mestra e senhas de conta vao no CORPO, nunca na URL: query string
    // aparece em log de servidor, historico e barra de endereco.
    const comCorpo = fn => {
      const cs = [];
      req.on('data', d => cs.push(d));
      req.on('end', () => {
        let body = {};
        try { body = JSON.parse(Buffer.concat(cs).toString('utf8') || '{}'); } catch (e) {}
        try { envia(fn(body)); } catch (e) { falha(e); }
      });
    };
    try {
      if (url === '/__cofre__/estado')     { envia(cofreEstado()); return; }
      if (url === '/__cofre__/destrancar') { comCorpo(b => cofreDestranca(b.senha)); return; }
      if (url === '/__cofre__/trancar')    { envia(cofreTranca()); return; }
      if (url === '/__cofre__/listar')     { envia(cofreListar()); return; }
      if (url === '/__cofre__/salvar')     { comCorpo(b => cofreSalvar(b)); return; }
      if (url === '/__cofre__/remover')    { comCorpo(b => cofreRemover(b.id)); return; }
      if (url === '/__fixar__')            { comCorpo(b => fixarProxyEmPorta(b.proxy)); return; }
      if (url === '/__cofre__/autologin')  { comCorpo(b => autologinCriar(b.id)); return; }
    } catch (e) { falha(e); return; }
    envia({ erro: 'rota desconhecida' }, 404); return;
  }

  if (url === '/__autologin__') {
    // Chamada PELO CLIENT (shell.html) para trocar o token pela credencial.
    const t = (req.url.split('?')[1] || '').replace(/^.*\bt=/, '').split('&')[0];
    res.writeHead(200, { 'Content-Type': 'application/json; charset=utf-8',
                         'Access-Control-Allow-Origin': '*', 'Cache-Control': 'no-store' });
    try { res.end(JSON.stringify(autologinConsumir(decodeURIComponent(t)))); }
    catch (e) { res.end(JSON.stringify({ erro: e.message })); }
    return;
  }

  if (url.indexOf('/__mail__/') === 0 || url.indexOf('/__sms__/') === 0) {
    const q = {};
    const qs = (req.url.split('?')[1] || '');
    for (const kv of qs.split('&')) { if (!kv) continue; const [k, v] = kv.split('='); q[k] = decodeURIComponent(v || ''); }
    const envia = (obj, code) => {
      res.writeHead(code || 200, { 'Content-Type': 'application/json; charset=utf-8', 'Access-Control-Allow-Origin': '*' });
      res.end(JSON.stringify(obj));
    };
    const falha = e => { console.log(`${ts()} descartavel: ${e.message}`); envia({ erro: e.message }, 502); };
    if (url === '/__mail__/novo')    { mailNovo().then(envia).catch(falha); return; }
    if (url === '/__mail__/inbox')   { mailInbox(q.addr).then(l => envia({ mensagens: l })).catch(falha); return; }
    if (url === '/__mail__/ler')     { mailLer(q.addr, q.id).then(envia).catch(falha); return; }
    if (url === '/__mail__/caixas')  { envia({ caixas: Array.from(mailSessions.entries()).map(([a, v]) => ({ address: a, criadoEm: v.criadoEm })) }); return; }
    if (url === '/__mail__/apagar')  { mailApagar(q.addr).then(envia).catch(falha); return; }
    if (url === '/__sms__/numeros')  { smsNumeros(q.fresh === '1').then(envia).catch(falha); return; }
    if (url === '/__sms__/caixa')    { smsCaixa(q.num, q.fresh === '1').then(envia).catch(falha); return; }
    if (url === '/__sms__/sites')    { smsSites().then(envia).catch(falha); return; }
    envia({ erro: 'rota desconhecida' }, 404); return;
  }

  // Pagina de status: quem esta logado, por qual proxy, ha quanto tempo.
  // GET /__status__       -> HTML (auto-atualiza sozinho, sem CDN nenhum)
  // GET /__status__?json=1 -> o mesmo estado em JSON (o HTML consome isto)
  if (url === '/__status__') {
    if (/[?&]json=1/.test(req.url || '')) {
      res.writeHead(200, { 'Content-Type': 'application/json', 'Access-Control-Allow-Origin': '*' });
      res.end(JSON.stringify(statusSnapshot()));
    } else {
      res.writeHead(200, { 'Content-Type': 'text/html; charset=utf-8' });
      res.end(STATUS_HTML);
    }
    return;
  }

  // Log do client: a pagina posta o log interno aqui e gravamos em disco, para
  // dar visibilidade do parse rodando no browser do usuario.
  if (req.method === 'POST' && url === '/__log__') {
    const chunks = [];
    req.on('data', d => chunks.push(d));
    req.on('end', () => {
      fs.appendFileSync(process.env.CLIENT_LOG || 'C:/dev/client_log.txt', Buffer.concat(chunks).toString() + '\n');
      res.writeHead(204, { 'Access-Control-Allow-Origin': '*' });
      res.end();
    });
    return;
  }

  if (req.method === 'POST' && url.indexOf('/__login__/') === 0) {
    // `url` ja veio SEM query string (cortada la em cima, no split('?')[0]),
    // entao /__login__/rubinot-br?proxy=1 continua produzindo a tag
    // "rubinot-br" limpa. Nao ha nada a ajustar aqui -- e proposital, nao
    // esquecimento: a query se le de req.url logo abaixo.
    const tag = url.slice('/__login__/'.length).replace(/\/+$/, '');
    const ep = LOGIN_ENDPOINTS[tag] || LOGIN_ENDPOINTS[DEFAULT_LOGIN];
    if (!LOGIN_ENDPOINTS[tag]) console.log(`${ts()} login tag "${tag}" desconhecida -> usando ${DEFAULT_LOGIN}`);
    const LOGIN_HOST = ep.host, LOGIN_PATH = ep.path;

    // Intencao do client, mesma convencao da conexao de jogo (?proxy=1|0, que o
    // connection.cpp monta). AUSENTE nao e o mesmo que 0: significa client
    // antigo, sem o campo -- e o log diz isso em vez de fingir escolha do
    // usuario. Vai por query e nao no corpo porque o corpo e repassado VERBATIM
    // ao RubinOT (fwd.write(body) abaixo): campo nosso ali viraria anomalia no
    // log deles. E nao vai por cabecalho porque o HTTP.postJSON do client nao
    // aceita cabecalho -- no WASM eles sao literais dentro de um EM_ASM.
    const lq = new URLSearchParams((req.url || '').split('?')[1] || '');
    const proxyFlag = lq.get('proxy');                 // '1' | '0' | null
    const wantProxy = proxyFlag === '1';
    // Mesma chave que o lease do jogo usa (la e sock.localPort no upgrade), o
    // que faz o login sair pelo MESMO IP da sessao que vem depois.
    const localPort = req.socket.localPort || 0;

    const chunks = [];
    req.on('data', d => chunks.push(d));
    req.on('end', () => {
      const body = Buffer.concat(chunks);

      // Resposta e erro sao IDENTICOS nos dois caminhos (direto e por proxy).
      // Ficam aqui fora justamente para nao existir um segundo caminho de
      // resposta que possa divergir do primeiro com o tempo.
      const onRes = fres => {
        const rc = [];
        fres.on('data', c => rc.push(c));
        fres.on('end', () => {
          const out = Buffer.concat(rc);
          console.log(`${ts()} login reply ${fres.statusCode} (${out.length}B)`);
          learnWorlds(out);
          // O RubinOT DIZ quais features quer: a resposta do login traz um mapa
          // "features" que o client oficial aplica em parseFeatures()
          // (modules/client_login/entergame.lua:120 e :387 do Lua decifrado).
          // O nosso fork ignora isso e usa uma escada fixa em
          // cellenium-hybrid/modules/game_features/features.lua -- ou seja,
          // estamos adivinhando um contrato que vem pronto. Grava em disco para
          // poder comparar feature a feature.
          //
          // Grava tambem a resposta INTEIRA (sem os campos de credencial). Em
          // 11/08 o servidor passou a recusar o login do jogo com "Your client
          // version is too old" -- o RubinOT atualizou o rubinot_dx.exe no
          // mesmo dia. O numero que o servidor confere vai DENTRO do bloco RSA
          // (ver RUBINOT_RSA_TAIL em protocolgamesend.cpp), entao captura de
          // rede nao mostra. Se a API de login declarar a versao exigida em
          // algum campo, sai de graca por aqui -- e barato conferir antes de
          // partir para instrumentar o client oficial.
          try {
            const data = JSON.parse(out.toString('utf8'));
            if (data && data.features) {
              fs.writeFileSync('C:\\dev\\rubinot-login-features.json',
                               JSON.stringify(data.features, null, 2));
              console.log(`${ts()} login features gravadas (${Object.keys(data.features).length} entradas) -> C:\\dev\\rubinot-login-features.json`);
            } else {
              console.log(`${ts()} login reply SEM campo "features"`);
            }
            const limpo = JSON.parse(JSON.stringify(data));
            if (limpo.session) {
              for (const k of ['sessionkey', 'sessionKey', 'token', 'password']) delete limpo.session[k];
            }
            fs.writeFileSync('C:\\dev\\rubinot-login-reply.json', JSON.stringify(limpo, null, 2));
            const chaves = Object.keys(data).join(', ');
            console.log(`${ts()} resposta completa -> C:\\dev\\rubinot-login-reply.json (campos: ${chaves})`);
          } catch (e) {
            console.log(`${ts()} nao consegui ler features do login: ${e.message}`);
          }
          res.writeHead(200, { 'Content-Type': 'application/json', 'Access-Control-Allow-Origin': '*' });
          res.end(out);
        });
      };
      // CORS tambem no erro: sem isso a falha real vira "Failed to fetch"
      // generico no client e a causa some. O client mostra data.errorMessage
      // numa caixa de erro (onHTTPResult -> onLoginError).
      const falha = msg => {
        console.log(`${ts()} login FALHOU: ${msg}`);
        res.writeHead(502, { 'Content-Type': 'application/json', 'Access-Control-Allow-Origin': '*' });
        res.end(JSON.stringify({ errorMessage: msg }));
      };

      // Caminho de sempre: TCP direto daqui, pelo IP desta maquina.
      const direto = (motivo) => {
        console.log(`${ts()} login POST (${body.length}B) -> https://${LOGIN_HOST}${LOGIN_PATH}` +
                    ` [porta ${localPort}, SAIDA DIRETA: ${motivo}]`);
        const fwd = https.request({
          hostname: LOGIN_HOST, port: 443, path: LOGIN_PATH, method: 'POST',
          headers: { 'Content-Type': 'application/json', 'Content-Length': body.length, 'User-Agent': 'Mozilla/5.0' }
        }, onRes);
        fwd.on('error', e => falha('login proxy error: ' + e.message));
        fwd.write(body); fwd.end();
      };

      // Caminho novo: sai pelo MESMO proxy que a porta usa no jogo.
      //
      // Por que o login tambem precisa disso: o RubinOT bloqueia por IP na hora
      // do login ("IP address blocked for 30 minutes"), e como o login era o
      // mesmo IP para as 6 portas, um bloqueio derrubava TODOS os personagens
      // de uma vez. Saindo pelo proxy da porta, cada personagem tem o proprio
      // IP no login -- e ele CASA com o IP da sessao de jogo, entao quem
      // correlacionar os dois nao ve incoerencia.
      const viaProxy = () => {
        const tried = new Set();
        const attempts = [];
        const attempt = () => {
          // pickProxy resolve as duas metades do pedido sozinho: devolve o proxy
          // ja amarrado a esta porta ou, se nao houver, sorteia e GRAVA o lease
          // exatamente como o jogo faria. Fonte da verdade unica -- login e jogo
          // nao tem como divergir.
          const p = tried.size >= LOGIN_MAX_TRIES ? null : pickProxy(localPort, tried);
          if (!p) {
            // NUNCA cair para direto aqui. Na rota de jogo isso e aceitavel (o
            // jogador ja esta dentro e ficaria com tela preta), mas no login
            // sair pelo IP da maquina e precisamente o dano que o usuario
            // marcou o checkbox para evitar: trocaria um login falho por 30min
            // de bloqueio em todas as portas.
            falha('proxy pedido no checkbox, mas nenhum saiu' +
                  (attempts.length ? ` (${attempts.join('; ')})` : ' -- nenhum proxy saudavel na lista') +
                  ' -- o login NAO foi enviado e NADA saiu pelo seu IP.' +
                  ' Tente de novo: o proxy que falhou ficou de molho e o proximo clique pega outro.');
            return;
          }
          tried.add(p.id);
          console.log(`${ts()} login POST (${body.length}B) -> https://${LOGIN_HOST}${LOGIN_PATH}` +
                      ` [porta ${localPort}, via ${p.host}:${p.port} ${p.country || ''}]`);
          loginRequestViaProxy(p, LOGIN_HOST, LOGIN_PATH, body,
            fres => {
              // RESPOSTA HTTP NAO E, POR SI SO, PROXY SAUDAVEL.
              //
              // Este ramo marcava ok para qualquer status -- inclusive 403 de
              // desafio da Cloudflare (que fica na frente do login.rubinot.net)
              // e inclusive o "IP address blocked", que e exatamente o problema
              // que rotear o login pelo proxy existe para resolver.
              //
              // O estrago nao e so cosmetico: markProxyOk zera fails e
              // cooldown, entao o pickProxy devolve O MESMO proxy na proxima
              // tentativa -- e como o lease e de 40h, o personagem ficaria
              // preso num IP que o servidor ja rejeitou, sem caminho de saida.
              //
              // 5xx e 403/429 sao do INTERMEDIARIO ou do anti-bot, nao da
              // aplicacao: contam como falha do proxy, que entra em quarentena e
              // libera outro IP. 401/403 vindos do proprio login (credencial
              // errada) chegam como 200 com errorCode no corpo neste servidor,
              // entao nao ha risco de confundir os dois.
              const st = fres.statusCode || 0;
              if (st === 403 || st === 429 || st >= 500) {
                markProxyFail(p, new Error('login HTTP ' + st));
                console.log(`${ts()} login via ${p.host}:${p.port} devolveu ${st}` +
                            ` -- proxy em quarentena, nao e falha de credencial`);
              } else {
                markProxyOk(p);
              }
              onRes(fres);
            },
            (e, fase) => {
              // So retenta quando NADA saiu para o RubinOT. Depois do
              // secureConnect o POST pode ter chegado, e repetir seria uma
              // SEGUNDA tentativa de login no contador deles -- ou seja, ajudar
              // a causar o proprio bloqueio que esta mudanca combate.
              if (fase !== 'tunel') {
                console.log(`${ts()} login por ${p.host}:${p.port} falhou DEPOIS de enviado (${e.message})` +
                            ` -- nao retento para nao contar tentativa em dobro no servidor`);
                falha(`o login saiu pelo proxy ${p.host}:${p.port} mas a resposta nao voltou (${e.message}).` +
                      ' Pode ter chegado no servidor -- espere alguns segundos antes de tentar de novo.');
                return;
              }
              // e.message ja comeca com "CONNECT <ip>:<porta>:", entao NAO
              // prefixar o endereco de novo -- sairia repetido na tela.
              attempts.push(e.message);
              // Falha na fase do tunel e culpa demonstravel do proxy: poe de
              // molho por 5 min e solta o lease, entao a proxima tentativa
              // (esta ou o proximo clique) ja pega outro IP sozinha.
              markProxyFail(p, e.message);
              const lease = leases.get(localPort);
              if (lease && lease.proxy.id === p.id) leases.delete(localPort);
              attempt();
            });
        };
        attempt();
      };

      if (!wantProxy) {
        direto(proxyFlag === null
          ? 'o client nao mandou o campo proxy (build antigo?)'
          : 'checkbox de proxy DESMARCADO no client, como pedido');
      } else if (!PROXY_ENABLED) {
        // Decisao deliberada do OPERADOR (PROXY_DISABLE=1 existe para comparar
        // com e sem proxy) e nesse modo o jogo tambem sai direto -- o IP ja
        // estaria exposto de qualquer jeito. Errar aqui so tornaria o login
        // impossivel nesse modo. Mas fica gritado no log, nao em silencio.
        direto('Webshare desativado por padrao (defina PROXY_ENABLE=1) -- SAIU DIRETO');
      } else if (!PROXIES.length) {
        direto('lista de proxies vazia -- o checkbox foi IGNORADO');
      } else {
        viaProxy();
      }
    });
    return;
  }

  // ---------- Minimapa compartilhado entre TODAS as portas ----------
  // GET  /__minimap__/master.otmm -> master fundido (o shell injeta no MEMFS no boot)
  // POST /__minimap__/master.otmm -> minimapa local de uma aba; funde tile a tile
  //
  // Por que aqui e nao so no IndexedDB: o armazenamento do navegador e por ORIGEM
  // e a origem inclui a PORTA. Com as 6 portas deste processo (uma por personagem)
  // o IDBFS da 6 minimapas isolados -- o que um char explora o outro nunca ve, e
  // nao existe como um silo ler o outro. O mapa do mundo e conhecimento
  // compartilhado, e o unico ponto comum entre as portas e este processo.
  // Bonus: a segunda aba de uma MESMA porta, que a trava de dono do shell.html
  // impede de gravar no IndexedDB, passa a contribuir por aqui.
  //
  // A operacao de merge e associativa e comutativa, entao a ordem em que as abas
  // postam nao importa e nenhuma sobrescreve a outra.
  if (url === '/__minimap__/master.otmm') {
    const jsonOut = (code, obj) => {
      res.writeHead(code, { 'Content-Type': 'application/json', 'Access-Control-Allow-Origin': '*' });
      res.end(JSON.stringify(obj));
    };

    if (req.method === 'GET') {
      try {
        mmLoad();
        const out = mmSerialize(mmMaster);
        res.writeHead(200, {
          'Content-Type': 'application/octet-stream',
          'Content-Length': out.length,
          'Cache-Control': 'no-store',
          'Access-Control-Allow-Origin': '*'
        });
        res.end(out);
        console.log(`${ts()} minimapa -> porta ${req.socket.localPort}: ` +
                    `${mmMaster.size} blocos, ${(out.length / 1024).toFixed(0)} KB`);
      } catch (e) {
        console.log(`${ts()} minimapa GET falhou: ${e.message}`);
        jsonOut(500, { erro: e.message });
      }
      return;
    }

    if (req.method === 'POST') {
      const cs = []; let n = 0;
      req.on('data', d => { n += d.length; if (n <= MM_POST_MAX) cs.push(d); });
      req.on('end', () => {
        if (n > MM_POST_MAX) { jsonOut(413, { erro: 'corpo grande demais' }); return; }
        const porta = req.socket.localPort;
        mmMergeQueued(Buffer.concat(cs)).then((r) => {
          if (r.erro) {
            console.log(`${ts()} minimapa POST falhou (porta ${porta}): ${r.erro}`);
            jsonOut(400, r);
            return;
          }
          console.log(`${ts()} minimapa <- porta ${porta}: ${r.recebidos} blocos ` +
                      `(${r.novos} novos, ${r.fundidos} fundidos) -> master ${r.master} blocos` +
                      (r.bytes ? `, ${(r.bytes / 1024).toFixed(0)} KB` : ', sem mudanca'));
          jsonOut(200, Object.assign({ ok: true }, r));
        });
      });
      return;
    }

    res.writeHead(405, { 'Access-Control-Allow-Origin': '*' }); res.end(); return;
  }

  // Varredura de precos do market (ver o bloco MARKET la em cima). Tem de vir
  // ANTES do fallback de arquivo estatico, senao /__market__ cai no fs.stat e
  // vira 404.
  if (marketRota(req, res, url)) return;
  if (gsRota(req, res, url)) return;
  if (bcRota(req, res, url)) return;
  if (perfilRota(req, res, url)) return;
  if (painelRota(req, res, url)) return;

  // /assets/* serve os assets decifrados do RubinOT (fora do bundle WASM)
  let root = BUILD_DIR, rel;
  if (url.indexOf('/assets/') === 0) { root = ASSETS_DIR; rel = url.slice('/assets/'.length); }
  else rel = (url === '/' ? '/otclient.html' : url).replace(/^\/+/, '');

  const fp = path.join(root, rel);
  if (!fp.startsWith(path.normalize(root))) { res.writeHead(403); res.end('forbidden'); return; }
  fs.stat(fp, (err, st) => {
    if (err || !st.isFile()) { res.writeHead(404); res.end('not found'); return; }
    const type = MIME[path.extname(fp)] || 'application/octet-stream';

    // Validacao por ETag em vez de no-store.
    //
    // O problema original: sem cabecalho nenhum o navegador aplica heuristica
    // propria e pode servir .js de um build com .wasm de outro -- em 16/08 o
    // log pegou tres instancias abortando com "missing Wasm export:
    // asyncify_start_unwind" mais um "Stack overflow", e cliente abortado
    // desenha tile preto e nao desenha o personagem.
    //
    // A primeira correcao foi no-store, que resolve a versao mas cobra caro:
    // o otclient.data tem 339 MB e passava a ser rebaixado A CADA reload, em
    // cada uma das 6 portas. "no-cache" (revalidar sempre) com ETag da a MESMA
    // garantia -- o navegador pergunta antes de usar -- mas responde 304 e nao
    // retransmite nada quando o build nao mudou. no-store e no-cache tem nomes
    // parecidos e efeitos bem diferentes: o primeiro proibe guardar, o segundo
    // exige revalidar.
    const ehArtefato = /^otclient\.(html|js|wasm|data)$/i.test(path.basename(fp));
    // mtimeMs e fracionario; sem o floor o ETag saia com ponto decimal.
    const etag = '"' + st.size.toString(16) + '-' + Math.floor(st.mtimeMs).toString(16) + '"';
    const validHdr = {
      'ETag': etag,
      'Last-Modified': st.mtime.toUTCString(),
      // As 6 portas sao 6 origens para o navegador. Os pesados (otclient.data
      // 339 MB, Rubinot.spr 957 MB) passam a ser buscados sempre de :8778 para
      // que as abas dividam UMA copia em cache -- e isso e cross-origin. Sao
      // GETs simples, entao basta liberar a origem; nao ha preflight.
      'Access-Control-Allow-Origin': '*',
      'Access-Control-Expose-Headers': 'Content-Length, Content-Range, Accept-Ranges, ETag',
      // Artefato revalida sempre; asset (/assets/*, ~957 MB de .spr) pode ser
      // reusado direto por um dia, que e o que evita rebaixar 1 GB por aba.
      // ARTEFATO revalida (no-cache + ETag -> 304 com 0 bytes, medido).
      //
      // ASSET nao leva cabecalho de cache nenhum, que era o comportamento
      // anterior. Tentei "max-age=86400" para as 6 abas dividirem o Rubinot.spr
      // e o resultado foi "ERRO: Tibia.spr nao carregou (Failed to fetch)": o
      // arquivo tem 957 MB e mandar o navegador guardar a resposta inteira
      // passa do limite por entrada do cache, e o fetch aborta. Aqui o
      // conservador vale mais que o rapido -- sem .spr o client desenha sprite
      // errado, que e pior que baixar de novo.
      // ASSET vai com no-store: 957 MB nao cabem no cache por entrada do
      // navegador, e uma entrada meio-gravada faz o client subir com o .spr
      // pequeno do bundle e desenhar tela preta. Nao tentar guardar e mais
      // seguro que tentar e falhar pela metade.
      'Cache-Control': ehArtefato ? 'no-cache, must-revalidate' : 'no-store',
    };
    const semCacheHdr = validHdr;

    // 304 quando o cliente ja tem a versao. Vale para GET e HEAD; nunca para
    // Range, que o emscripten usa para ler pedacos do .spr.
    const jaTem = req.headers['if-none-match'] === etag ||
      (req.headers['if-modified-since'] &&
       Date.parse(req.headers['if-modified-since']) >= Math.floor(st.mtimeMs / 1000) * 1000);
    if (jaTem && !req.headers['range']) {
      res.writeHead(304, validHdr);
      res.end();
      return;
    }

    // HEAD + Range: o FS.createLazyFile do emscripten faz HEAD para descobrir
    // o tamanho e depois GETs parciais. Sem isso ele baixaria o arquivo todo.
    if (req.method === 'HEAD') {
      res.writeHead(200, Object.assign(
        { 'Content-Type': type, 'Content-Length': st.size, 'Accept-Ranges': 'bytes' }, semCacheHdr));
      res.end();
      return;
    }
    const range = req.headers['range'];
    if (range) {
      const m = /bytes=(\d*)-(\d*)/.exec(range);
      if (m) {
        let start = m[1] ? parseInt(m[1], 10) : 0;
        let end = m[2] ? parseInt(m[2], 10) : st.size - 1;
        if (isNaN(start) || start < 0) start = 0;
        if (isNaN(end) || end >= st.size) end = st.size - 1;
        if (start > end) { res.writeHead(416, { 'Content-Range': `bytes */${st.size}` }); res.end(); return; }
        res.writeHead(206, Object.assign({
          'Content-Type': type,
          'Content-Length': end - start + 1,
          'Content-Range': `bytes ${start}-${end}/${st.size}`,
          'Accept-Ranges': 'bytes'
        }, semCacheHdr));
        fs.createReadStream(fp, { start, end }).pipe(res);
        return;
      }
    }
    // Artefato do client NUNCA pode vir de cache. Sem nenhum header de cache o
    // navegador aplica heuristica propria e pode reaproveitar o .wasm/.html
    // antigo mesmo depois de um rebuild -- e o sintoma disso e cruel, porque o
    // client roda normalmente, so que com o binario velho. Ja custou dois ciclos
    // de teste: o log trazia "[BUILD] ... 02:30:42" enquanto o disco tinha o de
    // 02:42:44, e eu quase li o silencio da correcao como "nao funcionou".
    // Os assets (/assets/*, ~1 GB de .spr) ficam de fora: aqueles mudam raramente
    // e rebaixa-los a no-store torraria a banda local a cada reload.
    const semCache = /^otclient\.(html|js|wasm|data)$/i.test(path.basename(fp));
    res.writeHead(200, Object.assign(
      { 'Content-Type': type, 'Content-Length': st.size, 'Accept-Ranges': 'bytes' },
      semCache ? { 'Cache-Control': 'no-store, no-cache, must-revalidate', 'Pragma': 'no-cache' } : {}));
    fs.createReadStream(fp).pipe(res);
  });
};

// ---------- WebSocket upgrade: ponte para TCP ----------

// =====================================================================
// RUBINOT WIRE COMPAT (rubinot32 u32<->u16 header + RSA tail 4200 + EU 0x32->0x1E)
// O servidor RubinOT passou a usar blockCount u32 (header 8B) e build >= 4099 (4200).
// O proxy converte automaticamente 8B<->6B quando detecta o challenge de 16B.
// =====================================================================
const _OTSERV_RSA_P = 14299623962416399520070177382898895550795403345466153217470516082934737582776038882967213386204600674145392845853859217990626450972452084065728686565928113n;
const _OTSERV_RSA_Q = 7630979195970404721891201847792002125535401292779123937207447574596692788513647179235335529307251350570728407373705564708871762033017096809910315212884101n;
const _OTSERV_RSA_N = _OTSERV_RSA_P * _OTSERV_RSA_Q;
const _OTSERV_RSA_E = 65537n;
const _OTSERV_RSA_D = 46730330223584118622160180015036832148732986808519344675210555262940258739805766860224610646919605860206328024326703361630109888417839241959507572247284807035235569619173792292786907845791904955103601652822519121908367187885509270025388641700821735345222087940578381210879116823013776808975766851829020659073n;
const RUBINOT_RSA_TAIL_TARGET = parseInt(process.env.RUBINOT_BUILD || '4200', 10);

function _modpow(base, exp, mod) {
  let r = 1n; base %= mod;
  while (exp > 0n) { if (exp & 1n) r = (r * base) % mod; exp >>= 1n; base = (base * base) % mod; }
  return r;
}
function _rsaDecrypt128(buf) {
  const m = _modpow(BigInt('0x' + buf.toString('hex')), _OTSERV_RSA_D, _OTSERV_RSA_N);
  return Buffer.from(m.toString(16).padStart(256, '0'), 'hex');
}
function _rsaEncrypt128(buf) {
  const c = _modpow(BigInt('0x' + buf.toString('hex')), _OTSERV_RSA_E, _OTSERV_RSA_N);
  return Buffer.from(c.toString(16).padStart(256, '0'), 'hex');
}
function _xteaDecrypt(buf, key) {
  const out = Buffer.from(buf);
  const k = [key.readUInt32LE(0), key.readUInt32LE(4), key.readUInt32LE(8), key.readUInt32LE(12)];
  for (let i = 0; i + 8 <= out.length; i += 8) {
    let v0 = out.readUInt32LE(i), v1 = out.readUInt32LE(i + 4);
    let sum = 0xC6EF3720 >>> 0;
    for (let r = 0; r < 32; r++) {
      v1 = (v1 - ((((v0 << 4) ^ (v0 >>> 5)) + v0) ^ (sum + k[(sum >>> 11) & 3]))) >>> 0;
      sum = (sum - 0x9E3779B9) >>> 0;
      v0 = (v0 - ((((v1 << 4) ^ (v1 >>> 5)) + v1) ^ (sum + k[sum & 3]))) >>> 0;
    }
    out.writeUInt32LE(v0, i); out.writeUInt32LE(v1, i + 4);
  }
  return out;
}
function _xteaEncrypt(buf, key) {
  const out = Buffer.from(buf);
  const k = [key.readUInt32LE(0), key.readUInt32LE(4), key.readUInt32LE(8), key.readUInt32LE(12)];
  for (let i = 0; i + 8 <= out.length; i += 8) {
    let v0 = out.readUInt32LE(i), v1 = out.readUInt32LE(i + 4);
    let sum = 0;
    for (let r = 0; r < 32; r++) {
      v0 = (v0 + ((((v1 << 4) ^ (v1 >>> 5)) + v1) ^ (sum + k[sum & 3]))) >>> 0;
      sum = (sum + 0x9E3779B9) >>> 0;
      v1 = (v1 + ((((v0 << 4) ^ (v0 >>> 5)) + v0) ^ (sum + k[(sum >>> 11) & 3]))) >>> 0;
    }
    out.writeUInt32LE(v0, i); out.writeUInt32LE(v1, i + 4);
  }
  return out;
}
function _patchPendingGameLogin(payload, tag) {
  // Returns { payload, xteaKey }
  try {
    if (payload.length < 14) return { payload, xteaKey: null };
    const bc = payload.readUInt16LE(0);
    const u32 = payload.readUInt32LE(2);
    const body = payload.subarray(6);
    if (body.length !== bc * 8 || body.length < 8) return { payload, xteaKey: null };
    if ((zlib.crc32(body) >>> 0) !== (u32 >>> 0)) return { payload, xteaKey: null };
    const padCount = body[0];
    if (padCount > 7) return { payload, xteaKey: null };
    const content = body.subarray(1, body.length - padCount);
    if (content.length < 10 || content[0] !== 0x0A) return { payload, xteaKey: null };
    let off = 1 + 2 + 2 + 4;
    if (off + 2 > content.length) return { payload, xteaKey: null };
    off += 2 + content.readUInt16LE(off);
    if (off + 2 > content.length) return { payload, xteaKey: null };
    off += 2 + content.readUInt16LE(off);
    off += 1; // separator 0x00
    if (off + 128 > content.length) return { payload, xteaKey: null };
    const rsa1 = _rsaDecrypt128(content.subarray(off, off + 128));
    if (rsa1[0] !== 0) return { payload, xteaKey: null };
    const xteaKey = Buffer.from(rsa1.subarray(1, 17));
    let p = 1 + 16 + 1;
    if (p + 2 > 128) return { payload, xteaKey };
    p += 2 + rsa1.readUInt16LE(p); // sessionKey
    if (p + 2 > 128) return { payload, xteaKey };
    p += 2 + rsa1.readUInt16LE(p); // charName
    p += 4 + 1;                    // ts + rnd
    if (p + 2 > 128) return { payload, xteaKey };
    p += 2 + rsa1.readUInt16LE(p); // extId
    if (p + 2 <= 128) {
      const oldTail = rsa1.readUInt16LE(p);
      if (oldTail >= 4000 && oldTail < RUBINOT_RSA_TAIL_TARGET) {
        rsa1.writeUInt16LE(RUBINOT_RSA_TAIL_TARGET, p);
        const newRsa1 = _rsaEncrypt128(rsa1);
        const newPay = Buffer.from(payload);
        newRsa1.copy(newPay, 6 + 1 + off);
        const newCrc = zlib.crc32(newPay.subarray(6)) >>> 0;
        newPay.writeUInt32LE(newCrc, 2);
        console.log(`${tag} [login] RSA tail ${oldTail} -> ${RUBINOT_RSA_TAIL_TARGET} (xtea capturada)`);
        return { payload: newPay, xteaKey };
      }
    }
    return { payload, xteaKey };
  } catch (e) {
    return { payload, xteaKey: null };
  }
}

const handleUpgrade = (req, sock) => {
  const wsKey = req.headers['sec-websocket-key'];
  if (!wsKey) { sock.destroy(); return; }
  const rawUrl = req.url || '';
  const qi = rawUrl.indexOf('?');
  let p = decodeURIComponent(rawUrl.split('?')[0]).replace(/^\/+ws\/+/, '').replace(/^\/+/, '');
  const m = p.match(/^([^:/]+)[:/](\d+)$/);
  if (!m) { sock.write('HTTP/1.1 400 Bad Request\r\n\r\n'); sock.destroy(); return; }
  const askedHost = m[1], destPort = parseInt(m[2], 10);

  // Intencao vinda do client (connection.cpp monta a query):
  //   ?proxy=1|0 & char=<nome> & world=<mundo>
  // AUSENTE nao e o mesmo que 0: significa client antigo (sem o campo), e a
  // pagina de status diz isso em vez de fingir que o usuario escolheu.
  const q = new URLSearchParams(qi >= 0 ? rawUrl.slice(qi + 1) : '');
  const proxyFlag = q.get('proxy');                 // '1' | '0' | null
  const wantProxy = proxyFlag === '1';
  const charName = (q.get('char') || '').slice(0, 40);
  const worldHint = (q.get('world') || '').slice(0, 40);
  const localPort = sock.localPort || 0;

  // Mundos BR (1.2.3.X) so existem dentro do tunel: em vez de discar o IP
  // virtual, discamos o listener do ExitLag e mandamos o cabecalho de 7B.
  const viaTunnel = EXITLAG_VIRTUAL_RE.test(askedHost);
  const world = (viaTunnel ? BR_WORLDS[`${askedHost}:${destPort}`] : null) || worldHint || null;
  const tag = `${ts()} ${askedHost}:${destPort}` +
              (viaTunnel ? ` (exitlag${world ? ', ' + world : ''})` : '');
  console.log(`${tag} ws bridge open` +
              ` [porta ${localPort}, char ${charName || '?'}, proxy=${proxyFlag === null ? 'ausente' : proxyFlag}]`);

  const rec = {
    id: ++connSeq,
    localPort,
    character: charName,
    world,
    dest: `${askedHost}:${destPort}`,
    openedAt: Date.now(),
    connectedAt: 0,
    closedAt: 0,
    up: 0, down: 0,
    route: 'pendente',      // 'proxy' | 'direta' | 'tunel'
    proxy: null,            // objeto do pool quando route === 'proxy'
    proxySince: 0,
    note: '',
    warn: false,
    // Proxy que o Proxifier aplica ao processo do SDK (rota 'tunel').
    tunelProxy: null,
    attempts: []
  };
  liveConns.set(rec.id, rec);
  const retire = () => {
    if (!liveConns.has(rec.id)) return;
    liveConns.delete(rec.id);
    rec.closedAt = Date.now();
    if (rec.proxy) rec.proxy.live = Math.max(0, rec.proxy.live - 1);
    recentConns.unshift(rec);
    if (recentConns.length > MAX_RECENT) recentConns.pop();
  };

  // O 101 sai JA, mesmo quando o tunel ainda vai subir: se a gente segurasse o
  // handshake por ~20s o navegador desistiria. O que o client mandar enquanto
  // isso fica na fila e sai assim que o TCP conecta.
  sock.write('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n' +
             `Sec-WebSocket-Accept: ${acceptKey(wsKey)}\r\n\r\n`);

  let tcp = null, tcpReady = false;
  const outQueue = [];
  let pending = Buffer.alloc(0), wsClosed = false, tcpClosed = false;
  const closeAll = () => {
    if (!wsClosed) { try { sendFrame(sock, Buffer.alloc(0), 0x8); } catch (e) {} sock.destroy(); wsClosed = true; }
    if (tcp && !tcpClosed) { tcp.destroy(); tcpClosed = true; }
    retire();
  };
  let nIn = 0, nOut = 0;
  let rubinot32 = false, firstS2C = true, s2cBuf = Buffer.alloc(0), currentXteaKey = null, c2sPktCount = 0;

  // Liga um socket JA conectado (direto, tunel ou saido do CONNECT) na ponte.
  const attachTcp = (s, host, port, leftover) => {
    tcp = s;
    rec.connectedAt = Date.now();
    console.log(`${tag} tcp connected (${host}:${port}) via ${rec.route}`);
    if (viaTunnel) {
      const ip = askedHost.split('.').map(Number);
      // [u8 0x01][4B IP virtual][u16 porta BE] — mesmo cabecalho do client
      // oficial, e tem que ir ANTES de qualquer coisa que o client mandou.
      // So o cabecalho: quem manda "<Mundo>\n" e o proprio client, via
      // ProtocolGame::sendWorldName (feature GameSendWorldName, forcada em
      // protocolgame.cpp:53). Se o proxy mandasse tambem, o front-end BR
      // receberia duas linhas de nome de mundo.
      tcp.write(Buffer.from([1, ip[0], ip[1], ip[2], ip[3], (destPort >> 8) & 255, destPort & 255]));
    }
    // Bytes do jogo que vieram colados no fim da resposta do CONNECT.
    if (leftover && leftover.length) {
      rec.down += leftover.length;
      cotaSoma(rec.proxy || rec.tunelProxy, leftover.length);
      wire(`${askedHost}:${destPort}`, 'S->C', leftover, ++nIn);
      sendFrame(sock, leftover);
    }
    tcpReady = true;
    for (const b of outQueue) tcp.write(b);
    outQueue.length = 0;

    const forwardS2C = (chunk) => {
      if (firstS2C) {
        firstS2C = false;
        if (chunk.length >= 16 && chunk.readUInt16LE(0) === 1 && chunk.readUInt16LE(2) === 0) {
          rubinot32 = true;
          console.log(`${tag} [rubinot32] header u32 detectado (16B challenge) -- traduzindo 8B<->6B`);
        }
      }
      if (!rubinot32) {
        sendFrame(sock, chunk);
        return;
      }
      s2cBuf = Buffer.concat([s2cBuf, chunk]);
      while (s2cBuf.length >= 4) {
        const bc32 = s2cBuf.readUInt32LE(0);
        if (bc32 > 8192) { sendFrame(sock, s2cBuf); s2cBuf = Buffer.alloc(0); break; }
        const frameSize = 8 + bc32 * 8;
        if (s2cBuf.length < frameSize) break;
        const frame = s2cBuf.subarray(0, frameSize);
        s2cBuf = s2cBuf.subarray(frameSize);
        const frame16 = Buffer.concat([frame.subarray(0, 2), frame.subarray(4)]);
        sendFrame(sock, frame16);
      }
    };

    tcp.on('data', c => {
      rec.down += c.length;
      cotaSoma(rec.proxy || rec.tunelProxy, c.length);
      wire(`${askedHost}:${destPort}`, 'S->C', c, ++nIn);
      forwardS2C(c);
    });
    tcp.on('close', () => { console.log(`${tag} tcp closed`); closeAll(); });
    tcp.on('error', e => {
      console.log(`${tag} tcp err ${e.code || e.message}`);
      // Socket proxeado que morre com erro depois de estabelecido. So conta
      // como falha DO PROXY se morreu CEDO: um ECONNRESET depois de horas
      // jogando e vida normal (logout, kick, ou os proprios 48h do Webshare) e
      // punir o proxy por isso tiraria do personagem justamente o IP fixo que
      // a atribuicao grudenta existe para garantir.
      const aliveMs = Date.now() - (rec.connectedAt || Date.now());
      if (rec.proxy && aliveMs < PROXY_EARLY_FAIL_MS) {
        markProxyFail(rec.proxy, `${e.code || e.message} (caiu em ${Math.round(aliveMs / 1000)}s)`);
        leases.delete(localPort);
      } else if (rec.proxy) {
        console.log(`${tag} queda depois de ${Math.round(aliveMs / 1000)}s -- ` +
                    `nao conta como falha do proxy ${rec.proxy.host}:${rec.proxy.port}`);
      }
      closeAll();
    });
  };

  // Conexao TCP crua (direta ou para o listener do ExitLag).
  const startTcp = (port, host) => {
    if (wsClosed) return;
    const s = net.connect(port, host);
    s.on('connect', () => attachTcp(s, host, port, null));
    s.on('error', e => {
      console.log(`${tag} tcp err ${e.code || e.message}`);
      if (!tcpReady) { rec.note = `falha ao conectar: ${e.code || e.message}`; rec.warn = true; }
      closeAll();
    });
  };

  // Conexao de saida pelo pool de proxies, com failover pela lista.
  const startViaProxyPool = () => {
    const tried = new Set();
    const attempt = () => {
      if (wsClosed) return;
      // Teto de tentativas: sem ele, uma pane geral faria o client esperar
      // PROXIES.length x PROXY_CONNECT_TIMEOUT_MS (60s+) antes de ver
      // qualquer coisa -- e ele desiste muito antes disso.
      const p = tried.size >= PROXY_MAX_TRIES ? null : pickProxy(localPort, tried);
      if (!p) {
        // Nunca deixar o jogador sem saida -- mas dizendo com todas as letras
        // que ele NAO esta atras de proxy.
        rec.route = 'direta';
        rec.proxy = null;
        rec.note = tried.size
          ? `${tried.size} proxy(s) tentado(s) sem sucesso (${rec.attempts.join('; ')}) -- SAIU DIRETO, sem proxy`
          : 'nenhum proxy saudavel na lista -- SAIU DIRETO, sem proxy';
        rec.warn = true;
        console.log(`${tag} ${rec.note}`);
        startTcp(destPort, askedHost);
        return;
      }
      tried.add(p.id);
      connectViaProxy(p, askedHost, destPort,
        (s, leftover) => {
          if (wsClosed) { try { s.destroy(); } catch (e) {} return; }
          markProxyOk(p);
          const lease = leases.get(localPort);
          rec.route = 'proxy';
          rec.proxy = p;
          rec.proxySince = lease ? lease.since : Date.now();
          rec.note = '';
          rec.warn = false;
          p.live++; p.totalConns++; p.lastUsedAt = Date.now();
          if (!p.firstUsedAt) p.firstUsedAt = Date.now();
          if (lease) lease.conns++;
          attachTcp(s, `${p.host}:${p.port} -> ${askedHost}`, destPort, leftover);
        },
        (err) => {
          rec.attempts.push(`${p.host}:${p.port} ${err}`);
          markProxyFail(p, err);
          if (leases.get(localPort) && leases.get(localPort).proxy.id === p.id) leases.delete(localPort);
          attempt();
        });
    };
    attempt();
  };

  if (viaTunnel) {
    // Mundo BR: o destino e um IP virtual que so existe DENTRO do tunel do
    // ExitLag. Mandar isso para um proxy HTTP externo nao funciona. O pedido de
    // proxy e ignorado de proposito -- e a pagina de status diz isso, para o
    // usuario nao achar que esta atras de proxy quando nao esta.
    rec.route = 'tunel';
    rec.note = 'mundo BR: sai pelo tunel do ExitLag (resolvendo a instancia...)';
    rec.warn = false;
    ensureExitlagPort().then(portaBase => {
      // Se ha varias instancias, cada client usa a sua.
      const inst = instanciaTunelPara(localPort, wantProxy);
      if (inst && inst.faltaTipo) {
        rec.note = wantProxy
          ? 'PROXY PEDIDO mas nenhuma instancia do ExitLag tem regra no Proxifier'
          : 'SAIDA DIRETA PEDIDA mas TODAS as instancias do ExitLag estao mapeadas '
            + 'no Proxifier -- suba uma com nome sem regra (ex.: exitlag_direto.exe) '
            + 'ou tire a regra de exitlagsdk.exe do perfil';
        rec.warn = true;
        console.log(`${tag} ${rec.note}`);
        closeAll();
        return;
      }
      const port = (inst && inst.porta) || portaBase;

      // O SDK e quem fala com a internet; o Proxifier o intercepta por nome de
      // executavel. Descobrir QUAL proxy ele aplica e o que torna a linha
      // honesta -- e o que faz estes bytes entrarem na cota (cotaSoma abaixo
      // usa rec.tunelProxy quando nao ha rec.proxy).
      const exe = (inst && inst.nome) || 'exitlagsdk.exe';
      rec.tunelProxy = proxifierProxyDe(exe);
      const pxf = proxifierEstado();
      if (rec.tunelProxy) {
        rec.note = `mundo BR: tunel do ExitLag (${exe}) e o tunel sai pelo proxy `
                 + `${rec.tunelProxy.host}:${rec.tunelProxy.port} via Proxifier`
                 + ` [perfil ${pxf.perfil}] -- estes bytes CONTAM na cota`;
        rec.warn = false;
      } else {
        rec.note = wantProxy
          ? ('mundo BR: sai pelo tunel do ExitLag SEM proxy -- '
             + (!pxf.rodando ? 'o Proxifier nao esta rodando'
                             : `o perfil ${pxf.perfil} nao tem regra para ${exe}`))
          : 'mundo BR: sai pelo tunel do ExitLag -- proxy nao pedido';
        rec.warn = wantProxy;
      }
      if (wsClosed) return;
      if (!port) {
        console.log(`${tag} mundo BR indisponivel: o tunel do ExitLag nao subiu ` +
                    `(veja o log do exitlagsdk.exe). Alternativa: abrir o client oficial logado.`);
        rec.note = 'mundo BR: o tunel do ExitLag nao subiu';
        rec.warn = true;
        closeAll();
        return;
      }
      startTcp(port, '127.0.0.1');
    }).catch(e => { console.log(`${tag} autolaunch erro: ${e.message}`); closeAll(); });
  } else if (wantProxy && PROXY_ENABLED && PROXIES.length) {
    startViaProxyPool();
  } else {
    rec.route = 'direta';
    rec.note = proxyFlag === null
      ? 'o client nao mandou o campo proxy (build antigo?) -- SAIU DIRETO'
      : (!wantProxy ? 'checkbox de proxy DESMARCADO no client -- saida direta, como pedido'
                    : (!PROXY_ENABLED ? 'Webshare desativado por padrao (defina PROXY_ENABLE=1) -- SAIU DIRETO'
                                      : 'lista de proxies vazia -- SAIU DIRETO'));
    rec.warn = (proxyFlag === null) || (wantProxy && !rec.proxy);
    startTcp(destPort, askedHost);
  }

  sock.on('data', chunk => {
    pending = Buffer.concat([pending, chunk]);
    pending = parseFrames(pending, (opcode, payload) => {
      if (opcode === 0x2 || opcode === 0x1) {
        c2sPktCount++;
        let outPay = payload;
        if (c2sPktCount > 1) {
          if (!currentXteaKey) {
            const res = _patchPendingGameLogin(outPay, tag);
            outPay = res.payload;
            if (res.xteaKey) currentXteaKey = res.xteaKey;
          } else if (!viaTunnel && outPay.length >= 14) {
            // EU server closes TCP on ExtOp 0x32 ping; rewrite first block to 0x1E (pong)
            try {
              const dec = _xteaDecrypt(outPay.subarray(6, 14), currentXteaKey);
              if (dec[0] <= 7 && (dec.length - 1 - dec[0]) >= 1 && dec[1] === 0x32) {
                const enc = _xteaEncrypt(Buffer.from([0x06, 0x1E, 0, 0, 0, 0, 0, 0]), currentXteaKey);
                const copy = Buffer.from(outPay);
                enc.copy(copy, 6);
                outPay = copy;
              }
            } catch (e) {}
          }
          if (rubinot32 && outPay.length >= 6) {
            outPay = Buffer.concat([outPay.subarray(0, 2), Buffer.from([0, 0]), outPay.subarray(2)]);
          }
        }
        rec.up += outPay.length;
        cotaSoma(rec.proxy || rec.tunelProxy, outPay.length);
        wire(`${askedHost}:${destPort}`, 'C->S', outPay, ++nOut);
        if (tcpReady) tcp.write(outPay); else outQueue.push(outPay);
      }
      else if (opcode === 0x9) sendFrame(sock, payload, 0xA);
      else if (opcode === 0x8) closeAll();
    });
  });
  // 'end' TAMBEM tem que derrubar tudo. O http.Server do node cria os sockets
  // com allowHalfOpen=true, entao quando a aba morre sem mandar frame de close
  // (F5, crash, cabo na tomada) o socket recebe FIN, emite 'end' e FICA ABERTO:
  // 'close' nunca vem. Sem isto a conexao vira fantasma -- some da tela do
  // usuario mas continua listada em /__status__, o TCP do jogo continua de pe e
  // o contador "em uso" do proxy nunca volta a zero. Medido: 'end' dispara,
  // 'close' nao, socket.destroyed continua false.
  sock.on('end', closeAll);
  sock.on('close', closeAll);
  sock.on('error', closeAll);
};

// Uma instancia so, varios listeners. O armazenamento do navegador
// (IndexedDB, onde vive a config persistida do bot) e por ORIGEM, e a origem
// inclui a PORTA -- entao duas abas no mesmo endereco compartilham config e uma
// sobrescreve a outra. Abrindo cada personagem numa porta diferente, cada um
// ganha config propria, sem o usuario precisar subir processo por processo.
// Todas as portas compartilham o mesmo processo, o mesmo tunel do ExitLag e os
// mesmos handlers; o custo de um listener a mais e desprezivel.
const PORT_COUNT = parseInt(process.env.PORT_COUNT || '6', 10);
const PORTS = Array.from({ length: PORT_COUNT }, (_, i) => PORT + i);

let listening = 0;
for (const port of PORTS) {
  const srv = http.createServer(handleRequest);
  srv.on('upgrade', handleUpgrade);
  srv.on('error', (e) => {
    // Porta ocupada nao e fatal: seguimos com as que subiram.
    console.log(`${ts()} porta ${port} indisponivel (${e.code}) -- ignorando`);
  });
  srv.listen(port, '127.0.0.1', () => {
    listening++;
    boundPorts.push(port);
    boundPorts.sort((a, b) => a - b);
    if (listening === 1) {
      console.log(`${ts()} cellenium-local-proxy`);
      console.log(`  static: ${BUILD_DIR}`);
      for (const [tag, ep] of Object.entries(LOGIN_ENDPOINTS))
        console.log(`  login : POST /__login__/${tag} -> https://${ep.host}${ep.path}`);
      console.log(`  game  : ws /ws/<host>/<port>[?proxy=1&char=<nome>] -> tcp bridge`);
      console.log(`  status: GET /__status__  (em qualquer uma das portas)`);
      console.log(`  minimap: GET/POST /__minimap__/master.otmm -> ${MINIMAP_FILE} (compartilhado entre as portas)`);
      console.log(`  market : GET /__market__ (pagina) | POST /__market__/ingest -> ${MARKET_ARQ}` +
                  `${marketAutoTeste() ? '' : '  [PAGINA QUEBRADA -- ver aviso acima]'}`);
      console.log(`  proxies: ${PROXIES.length} na lista, ` +
                  `${PROXY_ENABLED ? 'ligados' : 'DESLIGADOS por padrao (use PROXY_ENABLE=1)'}, ` +
                  `rodizio proativo a cada ${Math.round(PROXY_MAX_AGE_MS / 3600000)}h`);
      console.log(`  1 personagem por porta (config separada por origem):`);
    }
    console.log(`     http://localhost:${port}`);
  });
}
