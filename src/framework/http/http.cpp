#include <framework/global.h>
#include <framework/luaengine/luainterface.h>
#include <framework/util/crypt.h>
#include <framework/util/stats.h>
#include <framework/core/eventdispatcher.h>

#include "http.h"
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#else
#include "session.h"
#include "websocket.h"
#endif

Http g_http;

#ifdef __EMSCRIPTEN__
// WASM HTTP: browser builds have no asio HTTP stack. Http::post issues a
// browser fetch(); this callback (invoked from JS) delivers the result back
// into m_operations and fires the g_http.onPost/onGet lua signal.
void Http::onWasmFetchResult(int operationId, bool isError, const std::string& response)
{
    auto it = m_operations.find(operationId);
    if (it == m_operations.end())
        return;
    auto result = it->second;
    result->finished = true;
    result->status = isError ? 0 : 200;
    result->size = (int)response.size();
    result->progress = 100;
    if (isError)
        result->error = response;
    result->response.assign(response.begin(), response.end());
    const bool isPost = !result->postData.empty();
    g_dispatcher.addEventEx("Http::onWasmResult", [result, isPost]() {
        g_lua.callGlobalField("g_http", isPost ? "onPost" : "onGet",
            result->operationId, result->url, result->error,
            std::string(result->response.begin(), result->response.end()));
    });
    m_operations.erase(operationId);
}

extern "C" EMSCRIPTEN_KEEPALIVE
void g_http_wasmCallback(int operationId, int isError, const char* response)
{
    g_http.onWasmFetchResult(operationId, isError != 0, std::string(response ? response : ""));
}
#endif

void Http::init() {
    m_working = true;
#ifdef __EMSCRIPTEN__
    // Single-threaded WASM: io_service runs in the main loop via Http::poll().
#else
    m_thread = std::thread([&] {
        m_ios.run();
    });
#endif
}

void Http::terminate() {
    if (!m_working)
        return;
    m_working = false;
#ifndef __EMSCRIPTEN__
    for (auto& ws : m_websockets) {
        ws.second->close();
    }
#endif
    for (auto& op : m_operations) {
        op.second->canceled = true;
    }
    m_guard.reset();
#ifndef __EMSCRIPTEN__
    if (!m_thread.joinable()) {
        stdext::millisleep(100);
    }
    m_ios.stop();
    m_thread.join();
#else
    m_ios.stop();
#endif
}

#ifdef __EMSCRIPTEN__
void Http::poll() {
    if (!m_working) return;
    m_ios.poll();
    m_ios.restart();
}
#endif

int Http::get(const std::string& url, int timeout) {
    if (!timeout) // lua is not working with default values
        timeout = 5;
    int operationId = m_operationId++;

    boost::asio::post(m_ios, [&, url, timeout, operationId] {
        auto result = std::make_shared<HttpResult>();
        result->url = url;
        result->operationId = operationId;
        m_operations[operationId] = result;
#ifndef __EMSCRIPTEN__
        auto session = std::make_shared<HttpSession>(m_ios, url, m_userAgent, timeout, false, result, [&](HttpResult_ptr result) {
            bool finished = result->finished;
            g_dispatcher.addEventEx("Http::onGet", [result, finished]() {
                if (!finished) {
                    g_lua.callGlobalField("g_http", "onGetProgress", result->operationId, result->url, result->progress);
                    return;
                }
                g_lua.callGlobalField("g_http", "onGet", result->operationId, result->url, result->error, std::string(result->response.begin(), result->response.end()));
            });
            if (finished) {
                m_operations.erase(operationId);
            }
        });
        session->start();
#endif
    });

    return operationId;
}

int Http::post(const std::string& url, const std::string& data, int timeout, bool isJson) {
    if (!timeout) // lua is not working with default values
        timeout = 5;
    if (data.empty()) {
        g_logger.error(stdext::format("Invalid post request for %s, empty data, use get instead", url));
        return -1;
    }

    int operationId = m_operationId++;

#ifdef __EMSCRIPTEN__
    // WASM: there is no pumped asio loop here, so issue the browser fetch()
    // directly (not inside a boost::asio::post lambda, which would never run).
    // g_http_wasmCallback delivers the result asynchronously.
    {
        auto result = std::make_shared<HttpResult>();
        result->url = url;
        result->operationId = operationId;
        result->postData = data;
        m_operations[operationId] = result;
        EM_ASM({
            var u = UTF8ToString($0);
            var b = UTF8ToString($1);
            var op = $2;
            var jsonFlag = $3;
            fetch(u, {
                method: 'POST',
                body: b,
                headers: jsonFlag ? { 'Content-Type': 'application/json' } : {}
            }).then(function(r) { return r.text(); })
              .then(function(t) {
                  Module.ccall('g_http_wasmCallback', null, ['number', 'number', 'string'], [op, 0, t]);
              })
              .catch(function(e) {
                  Module.ccall('g_http_wasmCallback', null, ['number', 'number', 'string'], [op, 1, String(e)]);
              });
        }, url.c_str(), data.c_str(), operationId, isJson ? 1 : 0);
    }
#else
    boost::asio::post(m_ios, [&, url, data, timeout, isJson, operationId] {
        auto result = std::make_shared<HttpResult>();
        result->url = url;
        result->operationId = operationId;
        result->postData = data;
        m_operations[operationId] = result;
        auto session = std::make_shared<HttpSession>(m_ios, url, m_userAgent, timeout, isJson, result, [&](HttpResult_ptr result) {
            bool finished = result->finished;
            g_dispatcher.addEventEx("Http::onPost", [result, finished]() {
                if (!finished) {
                    g_lua.callGlobalField("g_http", "onPostProgress", result->operationId, result->url, result->progress);
                    return;
                }
                g_lua.callGlobalField("g_http", "onPost", result->operationId, result->url, result->error, std::string(result->response.begin(), result->response.end()));
            });
            if (finished) {
                m_operations.erase(operationId);
            }
        });
        session->start();
    });
#endif
    return operationId;
}

int Http::download(const std::string& url, std::string path, int timeout) {
    if (!timeout) // lua is not working with default values
        timeout = 5;

    int operationId = m_operationId++;
    boost::asio::post(m_ios, [&, url, path, timeout, operationId] {
        auto result = std::make_shared<HttpResult>();
        result->url = url;
        result->operationId = operationId;
        m_operations[operationId] = result;
#ifndef __EMSCRIPTEN__
        auto session = std::make_shared<HttpSession>(m_ios, url, m_userAgent, timeout, false, result, [&, path](HttpResult_ptr result) {
            m_speed = ((result->size) * 10) / (1 + stdext::micros() - m_lastSpeedUpdate);
            m_lastSpeedUpdate = stdext::micros();

            if (!result->finished) {
                int speed = m_speed;
                g_dispatcher.addEventEx("Http::onDownloadProgress", [result, speed]() {
                    g_lua.callGlobalField("g_http", "onDownloadProgress", result->operationId, result->url, result->progress, speed);
                });
                return;
            }
            std::string checksum = g_crypt.crc32(std::string(result->response.begin(), result->response.end()), false);
            g_dispatcher.addEventEx("Http::onDownload", [&, result, path, checksum]() {
                if (result->error.empty()) {
                    if (!path.empty() && path[0] == '/')
                        m_downloads[path.substr(1)] = result;
                    else
                        m_downloads[path] = result;
                }
                g_lua.callGlobalField("g_http", "onDownload", result->operationId, result->url, result->error, path, checksum);
            });
            m_operations.erase(operationId);
        });
        session->start();
#endif
    });
    return operationId;
}

int Http::ws(const std::string& url, int timeout)
{
    if (!timeout) // lua is not working with default values
        timeout = 5;
    int operationId = m_operationId++;

    boost::asio::post(m_ios, [&, url, timeout, operationId] {
        auto result = std::make_shared<HttpResult>();
        result->url = url;
        result->operationId = operationId;
        m_operations[operationId] = result;
#ifndef __EMSCRIPTEN__
        auto session = std::make_shared<WebsocketSession>(m_ios, url, m_userAgent, timeout, result, [&, result](WebsocketCallbackType type, std::string message) {
            g_dispatcher.addEventEx("Http::ws", [result, type, message]() {
                if (type == WEBSOCKET_OPEN) {
                    g_lua.callGlobalField("g_http", "onWsOpen", result->operationId, message);
                } else if (type == WEBSOCKET_MESSAGE) {
                    g_lua.callGlobalField("g_http", "onWsMessage", result->operationId, message);
                } else if (type == WEBSOCKET_CLOSE) {
                    g_lua.callGlobalField("g_http", "onWsClose", result->operationId, message);
                } else if (type == WEBSOCKET_ERROR) {
                    g_lua.callGlobalField("g_http", "onWsError", result->operationId, message);
                }
            });
            if (type == WEBSOCKET_CLOSE) {
                m_websockets.erase(result->operationId);
            }
        });
        m_websockets[result->operationId] = session;
        session->start();
#endif
    });

    return operationId;
}

bool Http::wsSend(int operationId, std::string message)
{
#ifndef __EMSCRIPTEN__
    boost::asio::post(m_ios, [&, operationId, message] {
        auto wit = m_websockets.find(operationId);
        if (wit == m_websockets.end()) {
            return;
        }
        wit->second->send(message);
    });
#endif
    return true;
}

bool Http::wsClose(int operationId)
{
    cancel(operationId);
    return true;
}


bool Http::cancel(int id) {
#ifndef __EMSCRIPTEN__
    boost::asio::post(m_ios, [&, id] {
        auto wit = m_websockets.find(id);
        if (wit != m_websockets.end()) {
            wit->second->close();
        }
        auto it = m_operations.find(id);
        if (it == m_operations.end())
            return;
        if (it->second->canceled)
            return;
        it->second->canceled = true;
        if (auto session = it->second->session.lock()) {
            session->cancel();
        }
    });
#endif
    return true;
}

