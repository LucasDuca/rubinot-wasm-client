/*
 * Copyright (c) 2010-2017 OTClient <https://github.com/edubart/otclient>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#include "connection.h"

#include <framework/core/application.h>
#include <framework/core/eventdispatcher.h>
#include <framework/core/configmanager.h>
#include <framework/core/config.h>
#include <boost/asio.hpp>
#include <framework/util/stats.h>
#include <framework/util/extras.h>
#include <chrono>

#ifdef __EMSCRIPTEN__
// Emscripten build uses native browser WebSockets directly (bypassing asio's
// resolver/socket which throw in this environment). The proxy node helper
// translates ws frames into a real TCP stream to the OT server.
#include <emscripten/websocket.h>
#include <unordered_map>

// WS-based connection requires a stable URL prefix. Default to a local proxy
// for dev; override at build time with -DOTC_WS_URL="wss://your-host/ws/".
#ifndef OTC_WS_URL
#define OTC_WS_URL "ws://127.0.0.1:7172/"
#endif
static constexpr const char* WS_URL_PREFIX = OTC_WS_URL;

// Percent-encode for a query-string value. Character names can carry spaces and
// accents; an unencoded space would truncate the WS request line.
static std::string urlEncodeComponent(const std::string& in)
{
    static const char* HEX = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() * 3);
    for(unsigned char c : in) {
        if((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            out += (char)c;
        else {
            out += '%';
            out += HEX[c >> 4];
            out += HEX[c & 0xF];
        }
    }
    return out;
}

// Map socket id -> Connection so the C-style WS callbacks can find their owner.
static std::unordered_map<EMSCRIPTEN_WEBSOCKET_T, Connection*> s_wsToConn;

static EM_BOOL on_ws_open(int /*type*/, const EmscriptenWebSocketOpenEvent* e, void* /*ud*/);
static EM_BOOL on_ws_close(int /*type*/, const EmscriptenWebSocketCloseEvent* e, void* /*ud*/);
static EM_BOOL on_ws_error(int /*type*/, const EmscriptenWebSocketErrorEvent* e, void* /*ud*/);
static EM_BOOL on_ws_message(int /*type*/, const EmscriptenWebSocketMessageEvent* e, void* /*ud*/);
#endif

asio::io_service g_ioService;
std::list<std::shared_ptr<asio::streambuf>> Connection::m_outputStreams;

// Metadados da proxima conexao, so para a URL do WebSocket: o proxy local
// (cellenium-local-proxy.js) usa isto na pagina /__status__ para dizer QUEM
// esta em cada porta. Preenchido por ProtocolGame::login logo antes do
// connect(). Vive fora do #ifdef porque o chamador e o mesmo em todos os
// builds; em build nativo simplesmente ninguem le.
static std::string s_wsCharacter;
static std::string s_wsWorld;
// [GRID-CONTA] Identificador da conta de jogo (no RubinOT e um e-mail). Serve
// so para a grid de online do painel distinguir personagens de contas
// diferentes dentro do mesmo login Google. A SENHA nunca chega aqui.
static std::string s_wsAccount;

void Connection::setWsMeta(const std::string& character, const std::string& world,
                           const std::string& account)
{
    s_wsCharacter = character;
    s_wsWorld = world;
    s_wsAccount = account;
}

Connection::Connection() :
        m_readTimer(g_ioService),
        m_writeTimer(g_ioService),
        m_delayedWriteTimer(g_ioService),
        m_resolver(g_ioService),
        m_socket(g_ioService)
{
    m_connected = false;
    m_connecting = false;
}

Connection::~Connection()
{
    VALIDATE(!g_app.isTerminated());
    close();
}

#ifdef __EMSCRIPTEN__
static std::list<Connection*> s_wsConnections;
#endif

void Connection::poll()
{
    AutoStat s(STATS_MAIN, "PollConnection");
    // reset must always be called prior to poll
    g_ioService.reset();
    g_ioService.poll();
#ifdef __EMSCRIPTEN__
    // Drain any websocket activity collected since the last poll, on a stack
    // that asyncify can yield from.
    auto snapshot = s_wsConnections;
    for (Connection* c : snapshot) c->wsDrain();
#endif
}

void Connection::terminate()
{
    g_ioService.stop();
    m_outputStreams.clear();
}

#ifndef __EMSCRIPTEN__
void Connection::close()
{
    if(!m_connected && !m_connecting)
        return;

    // flush send data before disconnecting on clean connections
    if(m_connected && !m_error && m_outputStream)
        internal_write();

    m_connecting = false;
    m_connected = false;
    m_connectCallback = nullptr;
    m_errorCallback = nullptr;
    m_recvCallback = nullptr;

    m_resolver.cancel();
    m_readTimer.cancel();
    m_writeTimer.cancel();
    m_delayedWriteTimer.cancel();

    if(m_socket.is_open()) {
        boost::system::error_code ec;
        m_socket.shutdown(boost::asio::ip::tcp::socket::shutdown_both, ec);
        m_socket.close();
    }
}

void Connection::connect(const std::string& host, uint16 port, const std::function<void()>& connectCallback)
{
    m_connected = false;
    m_connecting = true;
    m_error.clear();
    m_connectCallback = connectCallback;

    asio::ip::tcp::resolver::query query(host, stdext::unsafe_cast<std::string>(port));
    m_resolver.async_resolve(query, std::bind(&Connection::onResolve, asConnection(), std::placeholders::_1, std::placeholders::_2));

    m_readTimer.cancel();
    m_readTimer.expires_from_now(std::chrono::seconds(READ_TIMEOUT));
    m_readTimer.async_wait(std::bind(&Connection::onTimeout, asConnection(), std::placeholders::_1));
}

void Connection::internal_connect(asio::ip::basic_resolver<asio::ip::tcp>::iterator endpointIterator)
{
    m_socket.async_connect(*endpointIterator, std::bind(&Connection::onConnect, asConnection(), std::placeholders::_1));

    m_readTimer.cancel();
    m_readTimer.expires_from_now(std::chrono::seconds(READ_TIMEOUT));
    m_readTimer.async_wait(std::bind(&Connection::onTimeout, asConnection(), std::placeholders::_1));
}

void Connection::write(uint8* buffer, size_t size)
{
    if(!m_connected)
        return;

    // we can't send the data right away, otherwise we could create tcp congestion
    if(!m_outputStream) {
        if(!m_outputStreams.empty()) {
            m_outputStream = m_outputStreams.front();
            m_outputStreams.pop_front();
        } else
            m_outputStream = std::shared_ptr<asio::streambuf>(new asio::streambuf);

        m_delayedWriteTimer.cancel();
        m_delayedWriteTimer.expires_from_now(std::chrono::milliseconds(0));
        m_delayedWriteTimer.async_wait(std::bind(&Connection::onCanWrite, asConnection(), std::placeholders::_1));
    }

    std::ostream os(m_outputStream.get());
    os.write((const char*)buffer, size);
    os.flush();
}

void Connection::internal_write()
{
    if(!m_connected)
        return;

    std::shared_ptr<asio::streambuf> outputStream = m_outputStream;
    m_outputStream = nullptr;

    asio::async_write(m_socket,
                      *outputStream,
                      std::bind(&Connection::onWrite, asConnection(), std::placeholders::_1, std::placeholders::_2, outputStream));

    m_writeTimer.cancel();
    m_writeTimer.expires_from_now(std::chrono::seconds(WRITE_TIMEOUT));
    m_writeTimer.async_wait(std::bind(&Connection::onTimeout, asConnection(), std::placeholders::_1));
}

void Connection::read(uint32 bytes, const RecvCallback& callback)
{
    if(!m_connected)
        return;

    m_recvCallback = callback;

    asio::async_read(m_socket,
                     asio::buffer(m_inputStream.prepare(bytes)),
                     std::bind(&Connection::onRecv, asConnection(), std::placeholders::_1, std::placeholders::_2));

    m_readTimer.cancel();
    m_readTimer.expires_from_now(std::chrono::seconds(READ_TIMEOUT));
    m_readTimer.async_wait(std::bind(&Connection::onTimeout, asConnection(), std::placeholders::_1));
}

void Connection::read_until(const std::string& what, const RecvCallback& callback)
{
    if(!m_connected)
        return;

    m_recvCallback = callback;

    asio::async_read_until(m_socket,
                           m_inputStream,
                           what.c_str(),
                           std::bind(&Connection::onRecv, asConnection(), std::placeholders::_1, std::placeholders::_2));

    m_readTimer.cancel();
    m_readTimer.expires_from_now(std::chrono::seconds(READ_TIMEOUT));
    m_readTimer.async_wait(std::bind(&Connection::onTimeout, asConnection(), std::placeholders::_1));
}

void Connection::read_some(const RecvCallback& callback)
{
    if(!m_connected)
        return;

    m_recvCallback = callback;

    m_socket.async_read_some(asio::buffer(m_inputStream.prepare(RECV_BUFFER_SIZE)),
                             std::bind(&Connection::onRecv, asConnection(), std::placeholders::_1, std::placeholders::_2));

    m_readTimer.cancel();
    m_readTimer.expires_from_now(std::chrono::seconds(READ_TIMEOUT));
    m_readTimer.async_wait(std::bind(&Connection::onTimeout, asConnection(), std::placeholders::_1));
}

void Connection::onResolve(const boost::system::error_code& error, asio::ip::basic_resolver<asio::ip::tcp>::iterator endpointIterator)
{
    m_readTimer.cancel();

    if(error == asio::error::operation_aborted)
        return;

    if(!error)
        internal_connect(endpointIterator);
    else
        handleError(error);
}

void Connection::onConnect(const boost::system::error_code& error)
{
    m_readTimer.cancel();
    m_activityTimer.restart();

    if(error == asio::error::operation_aborted)
        return;

    if(!error) {
        m_connected = true;

        // disable nagle's algorithm, this make the game play smoother
        boost::asio::ip::tcp::no_delay option(true);
        m_socket.set_option(option);
        boost::system::error_code ecc;
        m_socket.set_option(boost::asio::socket_base::send_buffer_size(524288), ecc);
        m_socket.set_option(boost::asio::socket_base::receive_buffer_size(524288), ecc);

        if(m_connectCallback)
            m_connectCallback();
    } else
        handleError(error);

    m_connecting = false;
}

void Connection::onCanWrite(const boost::system::error_code& error)
{
    m_delayedWriteTimer.cancel();

    if(error == asio::error::operation_aborted)
        return;

    if(m_connected)
        internal_write();
}

void Connection::onWrite(const boost::system::error_code& error, size_t writeSize, std::shared_ptr<asio::streambuf> outputStream)
{
    m_writeTimer.cancel();

    if(error == asio::error::operation_aborted)
        return;

    // free output stream and store for using it again later
    outputStream->consume(outputStream->size());
    m_outputStreams.push_back(outputStream);

    if(m_connected && error)
        handleError(error);
}

void Connection::onRecv(const boost::system::error_code& error, size_t recvSize)
{
    m_readTimer.cancel();
    m_activityTimer.restart();

    if(error == asio::error::operation_aborted)
        return;

    if(m_connected) {
        if(!error) {
            if(m_recvCallback) {
                const char* header = boost::asio::buffer_cast<const char*>(m_inputStream.data());
                m_recvCallback((uint8*)header, recvSize);
            }
        } else
            handleError(error);
    }

    if(!error)
        m_inputStream.consume(recvSize);
}

void Connection::onTimeout(const boost::system::error_code& error)
{
    if(error == asio::error::operation_aborted)
        return;

    handleError(asio::error::timed_out);
}

void Connection::handleError(const boost::system::error_code& error)
{
    if(error == asio::error::operation_aborted)
        return;

    m_error = error;
    if(m_errorCallback)
        m_errorCallback(error);
    if(m_connected || m_connecting)
        close();
}

int Connection::getIp()
{
    boost::system::error_code error;
    const boost::asio::ip::tcp::endpoint ip = m_socket.remote_endpoint(error);
    if(!error)
        return boost::asio::detail::socket_ops::host_to_network_long(ip.address().to_v4().to_ulong());

    g_logger.error("Getting remote ip");
    return 0;
}
#endif // !__EMSCRIPTEN__

#ifdef __EMSCRIPTEN__
// ===== Browser-WebSocket connection backend =====
// Replaces asio's TCP path with Emscripten WebSocket. Pairs with the
// node ws-tcp-proxy.js which converts WS frames to a real TCP stream.

static EM_BOOL on_ws_open(int, const EmscriptenWebSocketOpenEvent* e, void*) {
    auto it = s_wsToConn.find(e->socket);
    if (it != s_wsToConn.end()) it->second->wsOnOpen();
    return EM_TRUE;
}
static EM_BOOL on_ws_close(int, const EmscriptenWebSocketCloseEvent* e, void*) {
    auto it = s_wsToConn.find(e->socket);
    if (it != s_wsToConn.end()) it->second->wsOnClose(e->code);
    return EM_TRUE;
}
static EM_BOOL on_ws_error(int, const EmscriptenWebSocketErrorEvent* e, void*) {
    auto it = s_wsToConn.find(e->socket);
    if (it != s_wsToConn.end()) it->second->wsOnError();
    return EM_TRUE;
}
static EM_BOOL on_ws_message(int, const EmscriptenWebSocketMessageEvent* e, void*) {
    auto it = s_wsToConn.find(e->socket);
    if (it != s_wsToConn.end() && e->isText == EM_FALSE)
        it->second->wsOnMessage((const uint8*)e->data, e->numBytes);
    return EM_TRUE;
}

void Connection::connect(const std::string& host, uint16 port, const std::function<void()>& connectCallback)
{
    m_connected = false;
    m_connecting = true;
    m_error.clear();
    m_connectCallback = connectCallback;

    // RubinOT/Cellenium: the ducaot login proxy hands back a dead world
    // address (ducaot.com.br:7171). Redirect to the real RubinOT game server
    // so the WS proxy bridges to a live endpoint. Scoped to the Cellenium
    // build via g_app name so DucaOT/Netunia/Miracle are unaffected.
    std::string wsHost = host;
    uint16 wsPort = port;
    if(g_app.getName() == "Cellenium" && wsHost.find("ducaot") != std::string::npos) {
        wsHost = "109.61.94.18";
        wsPort = 7172;
    }

    // URL-encode the colon as "/" so apache doesn't 403 on paths like
    // /ws/netunia.net:7171. The proxy on the other side accepts both forms.
    std::string url = std::string(WS_URL_PREFIX) + wsHost + "/" + std::to_string(wsPort);

    // Intencao do usuario para a saida (checkbox "Sair por proxy" da tela de
    // login, modules/client_entergame). O valor vem do g_settings, que e o
    // MESMO objeto que o Lua escreve -- por isso nao ha um segundo default aqui
    // que possa divergir do da UI: chave ausente significa "usuario nunca
    // mexeu" e, como a caixa nasce marcada, o default e ligado.
    // O proxy so aplica isso a mundos que saem DIRETO; mundo BR vai pelo tunel
    // do ExitLag e o pedido e ignorado (e a pagina de status diz isso).
    std::string proxyPref = g_configs.getSettings() ? g_configs.getSettings()->getValue("exit-proxy") : "";
    bool useProxy = (proxyPref != "false" && proxyPref != "0");
    url += std::string("?proxy=") + (useProxy ? "1" : "0");
    if(!s_wsCharacter.empty())
        url += "&char=" + urlEncodeComponent(s_wsCharacter);
    if(!s_wsWorld.empty())
        url += "&world=" + urlEncodeComponent(s_wsWorld);
    if(!s_wsAccount.empty())
        url += "&conta=" + urlEncodeComponent(s_wsAccount);
    std::string emacPref = g_configs.getSettings() ? g_configs.getSettings()->getValue("use-emac") : "";
    bool useEmac = (emacPref != "false" && emacPref != "0");
    url += std::string("&emac=") + (useEmac ? "1" : "0");
    EmscriptenWebSocketCreateAttributes attrs = { url.c_str(), nullptr, EM_TRUE };
    EMSCRIPTEN_WEBSOCKET_T sock = emscripten_websocket_new(&attrs);
    if (sock <= 0) {
        m_connecting = false;
        boost::system::error_code ec = boost::asio::error::network_unreachable;
        m_error = ec;
        if (m_errorCallback) m_errorCallback(ec);
        return;
    }
    m_wsSocket = sock;
    s_wsToConn[sock] = this;
    s_wsConnections.push_back(this);
    emscripten_websocket_set_onopen_callback(sock, nullptr, on_ws_open);
    emscripten_websocket_set_onclose_callback(sock, nullptr, on_ws_close);
    emscripten_websocket_set_onerror_callback(sock, nullptr, on_ws_error);
    emscripten_websocket_set_onmessage_callback(sock, nullptr, on_ws_message);
}

void Connection::close()
{
    if(!m_connected && !m_connecting)
        return;
    m_connecting = false;
    m_connected = false;
    m_connectCallback = nullptr;
    m_errorCallback = nullptr;
    m_recvCallback = nullptr;
    if (m_wsSocket > 0) {
        s_wsToConn.erase(m_wsSocket);
        s_wsConnections.remove(this);
        emscripten_websocket_close(m_wsSocket, 1000, "");
        emscripten_websocket_delete(m_wsSocket);
        m_wsSocket = 0;
    }
    m_recvBuffer.clear();
    m_wantBytes = 0;
    m_wantUntil.clear();
    m_wantSome = false;
    m_pendingOpen = m_pendingClose = m_pendingError = false;
}

void Connection::wsDrain()
{
    if (m_pendingOpen) {
        m_pendingOpen = false;
        m_connecting = false;
        m_connected = true;
        m_activityTimer.restart();
        if (m_connectCallback) {
            auto cb = m_connectCallback;
            m_connectCallback = nullptr;
            cb();
        }
    }
    // Deliver any buffered data before reporting close/error so the parser
    // gets the last packet.
    wsTryDeliver();
    if (m_pendingError) {
        m_pendingError = false;
        m_error = boost::asio::error::network_unreachable;
        if (m_errorCallback) m_errorCallback(m_error);
        close();
        return;
    }
    if (m_pendingClose) {
        m_pendingClose = false;
        if (m_connecting) m_error = boost::asio::error::connection_refused;
        else              m_error = boost::asio::error::eof;
        if (m_errorCallback) m_errorCallback(m_error);
        close();
    }
}

void Connection::write(uint8* buffer, size_t size)
{
    if (!m_connected || m_wsSocket <= 0) return;
    // Debug do Miracle (2026-05-12): hex de TODO envio, para diferenciar dos
    // bytes de WSASend capturados do miracle_dx.exe. Custa uma alocacao e uma
    // formatacao por pacote -- inclusive no ping de 1s -- entao fica atras de
    // flag. O proxy ja grava o wire em C:/dev/cellenium_wire.log quando preciso.
#ifdef WS_WRITE_DUMP
    std::string hex;
    hex.reserve(size * 3);
    for (size_t i = 0; i < size; ++i) {
        char buf[4];
        snprintf(buf, sizeof(buf), "%02x ", buffer[i]);
        hex += buf;
    }
    g_logger.info(stdext::format("[ws] write len=%d: %s", (int)size, hex.c_str()));
#endif
    emscripten_websocket_send_binary(m_wsSocket, buffer, (uint32_t)size);
}

void Connection::read(uint32 bytes, const RecvCallback& callback)
{
    if (!m_connected) return;
    m_recvCallback = callback;
    m_wantBytes = bytes;
    m_wantUntil.clear();
    m_wantSome = false;
    wsTryDeliver();
}

void Connection::read_until(const std::string& what, const RecvCallback& callback)
{
    if (!m_connected) return;
    m_recvCallback = callback;
    m_wantBytes = 0;
    m_wantUntil = what;
    m_wantSome = false;
    wsTryDeliver();
}

void Connection::read_some(const RecvCallback& callback)
{
    if (!m_connected) return;
    m_recvCallback = callback;
    m_wantBytes = 0;
    m_wantUntil.clear();
    m_wantSome = true;
    wsTryDeliver();
}

// In WASM we receive bytes inside a JS-driven callback. Asyncify cannot
// unwind out of that stack, so we cannot synchronously call user callbacks
// (which may yield via emscripten_sleep / Lua coroutines). Instead each
// websocket event sets a flag, and Connection::poll() — which is already
// called every frame from the asyncified main loop — fires the user-visible
// callbacks safely.
namespace {
struct WsPending {
    bool open = false;
    bool error = false;
    bool closed = false;
};
}

void Connection::wsOnOpen()
{
    fprintf(stderr, "[ws] open\n");
    m_pendingOpen = true;
}

void Connection::wsOnClose(int code)
{
    fprintf(stderr, "[ws] close code=%d (was connecting=%d connected=%d, recv buffered=%zu, want=%u)\n",
            code, (int)m_connecting, (int)m_connected, m_recvBuffer.size(), m_wantBytes);
    m_pendingClose = true;
}

void Connection::wsOnError()
{
    fprintf(stderr, "[ws] error\n");
    m_pendingError = true;
}

void Connection::wsOnMessage(const uint8* data, uint32 size)
{
    fprintf(stderr, "[ws] recv %u bytes (buffer now %zu, want=%u)\n",
            size, m_recvBuffer.size() + size, m_wantBytes);
    m_recvBuffer.insert(m_recvBuffer.end(), data, data + size);
    m_activityTimer.restart();
    // Do NOT call wsTryDeliver here; the deliver runs from poll() which is in
    // an asyncified call stack so user callbacks can safely yield.
}

void Connection::wsTryDeliver()
{
    // Loop while we have a pending recv request that the buffer can satisfy.
    // The OT protocol does read(2 header) -> read(N body), often re-arming a
    // new read inside the previous callback, so we need to drain the buffer
    // in one go (otherwise the body bytes already on the wire get stuck).
    while (m_recvCallback) {
        if (m_wantSome) {
            if (m_recvBuffer.empty()) return;
            auto cb = m_recvCallback;
            m_recvCallback = nullptr;
            m_wantSome = false;
            std::vector<uint8> chunk = std::move(m_recvBuffer);
            m_recvBuffer.clear();
            cb(chunk.data(), (uint32)chunk.size());
            continue;
        }
        if (m_wantBytes > 0) {
            if (m_recvBuffer.size() < m_wantBytes) return;
            auto cb = m_recvCallback;
            m_recvCallback = nullptr;
            uint32 n = m_wantBytes;
            m_wantBytes = 0;
            std::vector<uint8> chunk(m_recvBuffer.begin(), m_recvBuffer.begin() + n);
            m_recvBuffer.erase(m_recvBuffer.begin(), m_recvBuffer.begin() + n);
            cb(chunk.data(), n);
            continue;
        }
        if (!m_wantUntil.empty()) {
            auto haystack = std::string(m_recvBuffer.begin(), m_recvBuffer.end());
            size_t pos = haystack.find(m_wantUntil);
            if (pos == std::string::npos) return;
            size_t total = pos + m_wantUntil.size();
            auto cb = m_recvCallback;
            m_recvCallback = nullptr;
            m_wantUntil.clear();
            std::vector<uint8> chunk(m_recvBuffer.begin(), m_recvBuffer.begin() + total);
            m_recvBuffer.erase(m_recvBuffer.begin(), m_recvBuffer.begin() + total);
            cb(chunk.data(), (uint32)chunk.size());
            continue;
        }
        // Callback set but no read mode — shouldn't happen; bail to avoid spin.
        return;
    }
}

int Connection::getIp() { return 0; }

#endif // __EMSCRIPTEN__
