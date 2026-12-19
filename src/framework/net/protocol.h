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

#ifndef PROTOCOL_H
#define PROTOCOL_H

#include "declarations.h"
#include "inputmessage.h"
#include "outputmessage.h"
#include "connection.h"

#include <framework/luaengine/luaobject.h>
#include <framework/proxy/proxy.h>

#include <zlib.h>

// @bindclass
class Protocol : public LuaObject
{
public:
    Protocol();
    virtual ~Protocol();


    void connect(const std::string& host, uint16 port);
    void disconnect();

    void setRecorder(PacketRecorderPtr recorder);
    void playRecord(PacketPlayerPtr player);

    bool isConnected();
    bool isConnecting();
    ticks_t getElapsedTicksSinceLastRead() { return m_connection ? m_connection->getElapsedTicksSinceLastRead() : -1; }

    ConnectionPtr getConnection() { return m_connection; }
    void setConnection(const ConnectionPtr& connection) { m_connection = connection; }

    void generateXteaKey();
    void setXteaKey(uint32 a, uint32 b, uint32 c, uint32 d);
    std::vector<uint32> getXteaKey();
    // m_packetNumber zera aqui porque no RubinOT o campo B do frame passa a ser
    // numero de sequencia assim que o XTEA liga (ver Protocol::rubinotSend).
    void enableXteaEncryption() { m_xteaEncryptionEnabled = true; m_packetNumber = 1; }

    void enableChecksum() { m_checksumEnabled = true; }
    void enabledSequencedPackets() { m_sequencedPackets = true; }
    void enableBigPackets() { m_bigPackets = true; }
    void enableCompression() { m_compression = true; }

    // RubinOT (Cellenium) protocol variant. OFF by default; when enabled it
    // switches send()/recv() to the RubinOT framing:
    //   [u16 blockCount][u32 B][payload], payload = [u8 padCount][content][0x33*padCount]
    // where blockCount = payload.length / 8 and (client->server) B = CRC32(payload).
    // See memory/rubinot_cellenium.md. Must stay false for DucaOT/Netunia/Miracle.
    void enableRubinotProtocol() { m_rubinotProtocol = true; }
    bool isRubinotProtocol() { return m_rubinotProtocol; }

    virtual void send(const OutputMessagePtr& outputMessage, bool rawPacket = false);
    virtual void recv();

    ProtocolPtr asProtocol() { return static_self_cast<Protocol>(); }

protected:
    virtual void onConnect();
    virtual void onRecv(const InputMessagePtr& inputMessage);
    virtual void onError(const boost::system::error_code& err);

    void onProxyPacket(const std::shared_ptr<std::vector<uint8_t>>& packet);
    void onPlayerPacket(const std::shared_ptr<std::vector<uint8_t>>& packet);
    void onLocalDisconnected(boost::system::error_code ec);
    bool m_disconnected = false;
    uint32_t m_proxy = 0;

    uint32 m_xteaKey[4];
    uint32 m_packetNumber;

    PacketPlayerPtr m_player;
    PacketRecorderPtr m_recorder;

private:
    void internalRecvHeader(uint8* buffer, uint32 size);
    void internalRecvData(uint8* buffer, uint32 size);

    bool xteaDecrypt(const InputMessagePtr& inputMessage);
    void xteaEncrypt(const OutputMessagePtr& outputMessage);

    // RubinOT framing helpers (only used when m_rubinotProtocol is true).
    void rubinotSend(const OutputMessagePtr& outputMessage, bool rawPacket);
    void rubinotInternalRecvHeader(uint8* buffer, uint32 size);
    void rubinotInternalRecvData(uint8* buffer, uint32 size);
    void rubinotDecodeAndDispatch(uint8* buffer, uint32 size);

    bool m_checksumEnabled;
    bool m_sequencedPackets;
    bool m_xteaEncryptionEnabled;
    bool m_bigPackets;
    bool m_compression;
    bool m_rubinotProtocol = false;
    ConnectionPtr m_connection;
    InputMessagePtr m_inputMessage;
    z_stream m_zstream;
    std::vector<uint8_t> m_zstreamBuffer;
};

#endif
