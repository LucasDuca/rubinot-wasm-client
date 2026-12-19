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

#include "protocol.h"
#include "connection.h"
#include <framework/core/application.h>
#include <random>
#include <zlib.h>

#include <framework/net/packet_player.h>
#include <framework/net/packet_recorder.h>

extern asio::io_service g_ioService;

Protocol::Protocol()
{
    m_xteaEncryptionEnabled = false;
    m_checksumEnabled = false;
    m_sequencedPackets = false;
    m_bigPackets = false;
    m_compression = false;
    m_inputMessage = InputMessagePtr(new InputMessage);
    m_packetNumber = 0;

    // compression
    m_zstreamBuffer.resize(InputMessage::BUFFER_MAXSIZE);
    m_zstream.next_in = m_inputMessage->getDataBuffer();
    m_zstream.next_out = m_zstreamBuffer.data();
    m_zstream.avail_in = 0;
    m_zstream.avail_out = 0;
    m_zstream.total_in = 0;
    m_zstream.total_out = 0;
    m_zstream.zalloc = nullptr;
    m_zstream.zfree = nullptr;
    m_zstream.opaque = nullptr;
    m_zstream.data_type = Z_BINARY;
    inflateInit2(&m_zstream, -15);
}

Protocol::~Protocol()
{
    VALIDATE(!g_app.isTerminated());
    disconnect();
    inflateEnd(&m_zstream);
}

void Protocol::connect(const std::string& host, uint16 port)
{
    // Toda conexao comeca do zero. Sem isso, no relogin sem recarregar a pagina
    // o estado da sessao anterior vazava para a nova: XTEA seguia ligado com a
    // chave ANTIGA, o contador de sequencia continuava de onde parou (visto no
    // wire: conexao nova comecando em seq=26) e o framing ficava inconsistente
    // -- o servidor recebia lixo cifrado com uma chave que ele nao conhece e
    // descartava tudo, entao o login so funcionava depois de um F5.
    m_xteaEncryptionEnabled = false;
    m_checksumEnabled = false;
    m_sequencedPackets = false;
    m_rubinotProtocol = false;
    m_bigPackets = false;
    m_packetNumber = 0;
    inflateReset(&m_zstream);

    if (host == "proxy" || host == "0.0.0.0" || (host == "127.0.0.1" && g_proxy.isActive())) {
        m_disconnected = false;
        m_proxy = g_proxy.addSession(port,
                                     std::bind(&Protocol::onProxyPacket, asProtocol(), std::placeholders::_1),
                                     std::bind(&Protocol::onLocalDisconnected, asProtocol(), std::placeholders::_1));
        return onConnect();
    }
    m_connection = ConnectionPtr(new Connection);
    m_connection->setErrorCallback(std::bind(&Protocol::onError, asProtocol(), std::placeholders::_1));
    m_connection->connect(host, port, std::bind(&Protocol::onConnect, asProtocol()));
}

void Protocol::disconnect()
{
    m_disconnected = true;
    if (m_player) {
        m_player->stop();
        return;
    }
    if (m_proxy) {
        g_proxy.removeSession(m_proxy);
        return;
    }
    if (m_connection) {
        m_connection->close();
        m_connection.reset();
    }
}


void Protocol::playRecord(PacketPlayerPtr player)
{
    m_disconnected = false;
    m_player = player;
    m_player->start(std::bind(&Protocol::onPlayerPacket, asProtocol(), std::placeholders::_1),
                    std::bind(&Protocol::onLocalDisconnected, asProtocol(), std::placeholders::_1));
    return onConnect();
}

void Protocol::setRecorder(PacketRecorderPtr recorder)
{
    m_recorder = recorder;
}

bool Protocol::isConnected()
{
    if (m_player)
        return !m_disconnected;
    if (m_proxy)
        return !m_disconnected;
    if (m_connection && m_connection->isConnected())
        return true;
    return false;
}

bool Protocol::isConnecting()
{
    if (m_player)
        return false;
    if (m_proxy)
        return false;
    if (m_connection && m_connection->isConnecting())
        return true;
    return false;
}

void Protocol::send(const OutputMessagePtr& outputMessage, bool rawPacket)
{
    // [ENVIO-MKT] (06/09/2026) Dump do que sai para os opcodes de mercado
    // (0xF4-0xF8). A engenharia reversa do binario NOVO do RubinOT confirmou que
    // o layout do "criar oferta" (0xF6) nao mudou -- o nosso pacote deveria ser
    // byte a byte igual ao do client oficial -- e mesmo assim o servidor nao
    // responde NADA a ele, enquanto responde aos vizinhos (0xF5 browse, 0xF8
    // aceitar). Este log fecha a ultima duvida do lado do client: se os bytes
    // aqui estiverem certos, o pacote sai correto e a recusa e do servidor.
    if (!rawPacket && outputMessage && outputMessage->getMessageSize() > 0) {
        const std::string corpo = outputMessage->getBuffer();
        if (!corpo.empty() && (uint8)corpo[0] >= 0xF4 && (uint8)corpo[0] <= 0xF8) {
            static int s_env = 0;
            if (++s_env <= 30) {
                std::string hx;
                for (size_t i = 0; i < corpo.size() && i < 64; ++i)
                    hx += stdext::format("%02x", (int)(uint8)corpo[i]);
                g_logger.error(stdext::format("[ENVIO-MKT] #%d %d bytes: %s",
                    s_env, (int)corpo.size(), hx.c_str()));
            }
        }
    }

    if (m_player) {
        m_player->onOutputPacket(outputMessage);
        return;
    }

    if (m_recorder) {
        m_recorder->addOutputPacket(outputMessage);
    }

    if (m_rubinotProtocol) {
        // RubinOT framing path. rawPacket (the raw "Cellenium\n" world name)
        // is sent untouched; everything else gets the RubinOT frame.
        if (!rawPacket)
            rubinotSend(outputMessage, rawPacket);
    } else if (!rawPacket) {
        // encrypt
        if (m_xteaEncryptionEnabled)
            xteaEncrypt(outputMessage);

        // write checksum
        if (m_sequencedPackets)
            outputMessage->writeSequence(m_packetNumber++);
        else if (m_checksumEnabled)
            outputMessage->writeChecksum();

        // write message size
        outputMessage->writeMessageSize(m_bigPackets);
    }

    if (m_proxy) {
        auto packet = std::make_shared<ProxyPacket>(outputMessage->getHeaderBuffer(), outputMessage->getWriteBuffer());
        g_proxy.send(m_proxy, packet);
        outputMessage->reset();
        return;
    }

    // send
    if (m_connection)
        m_connection->write(outputMessage->getHeaderBuffer(), outputMessage->getMessageSize());

    // reset message to allow reuse
    outputMessage->reset();
}

void Protocol::recv()
{
    if (m_player)
        return;

    if (m_proxy) {
        return;
    }

    m_inputMessage->reset();

    if (m_rubinotProtocol) {
        // RubinOT frame: [u16 blockCount][u32 B][payload]. Read the 2-byte
        // blockCount first; rubinotInternalRecvHeader then reads B + payload.
        m_inputMessage->setHeaderSize(2);
        if (m_connection)
            m_connection->read(2, std::bind(&Protocol::rubinotInternalRecvHeader, asProtocol(), std::placeholders::_1, std::placeholders::_2));
        return;
    }

    // first update message header size
    int headerSize = m_bigPackets ? 4 : 2; // 2 or 4 bytes for message size
    if (m_checksumEnabled)
        headerSize += 4; // 4 bytes for checksum
    if (m_xteaEncryptionEnabled)
        headerSize += m_bigPackets ? 4 : 2; // 2 or 4 bytes for XTEA encrypted message size
    m_inputMessage->setHeaderSize(headerSize);

    // read the first 2 bytes which contain the message size
    if (m_connection)
        m_connection->read(m_bigPackets ? 4 : 2, std::bind(&Protocol::internalRecvHeader, asProtocol(), std::placeholders::_1, std::placeholders::_2));
}

void Protocol::internalRecvHeader(uint8* buffer, uint32 size)
{
    if (m_rubinotProtocol) {
        // RubinOT framing uses a different header (blockCount, not byteSize).
        rubinotInternalRecvHeader(buffer, size);
        return;
    }

    // read message size
    m_inputMessage->fillBuffer(buffer, size);
    uint32 remainingSize = m_inputMessage->readSize(m_bigPackets);

    // read remaining message data
    if (m_connection)
        m_connection->read(remainingSize, std::bind(&Protocol::internalRecvData, asProtocol(), std::placeholders::_1, std::placeholders::_2));
}

void Protocol::internalRecvData(uint8* buffer, uint32 size)
{
    // process data only if really connected
    if (!isConnected()) {
        g_logger.traceError("received data while disconnected");
        return;
    }

    if (m_rubinotProtocol) {
        // RubinOT framing — the [u32 B] + payload still need processing.
        rubinotInternalRecvData(buffer, size);
        return;
    }

    m_inputMessage->fillBuffer(buffer, size);

    bool decompress = false;
    if (m_sequencedPackets) {
        if (m_inputMessage->getU32() >= 0xC0000000) {
            decompress = true;
        }
    } else if (m_checksumEnabled) {
        if (m_inputMessage->peekU32() == 0) { // compressed data
            m_inputMessage->getU32();
            decompress = true;
        } else if (!m_inputMessage->readChecksum()) {
            g_logger.traceError(stdext::format("got a network message with invalid checksum, size: %i", (int)m_inputMessage->getMessageSize()));
            return;
        }
    }

    if (m_xteaEncryptionEnabled) {
        if (!xteaDecrypt(m_inputMessage)) {
            g_logger.traceError("failed to decrypt message");
            return;
        }
    }

    if (decompress || m_compression) {
        m_inputMessage->addZlibFooter();
        m_zstream.next_in = m_inputMessage->getDataBuffer();
        m_zstream.next_out = m_zstreamBuffer.data();
        m_zstream.avail_in = m_inputMessage->getUnreadSize();
        m_zstream.avail_out = m_zstreamBuffer.size();
        if (inflate(&m_zstream, Z_SYNC_FLUSH) != Z_OK) {
            g_logger.traceError("failed to decompress message");
            return;
        }
        int decryptedSize = m_zstreamBuffer.size() - m_zstream.avail_out;
        if (decryptedSize == 0) {
            g_logger.traceError(stdext::format("invalid size of decompressed message - %i", (int)decryptedSize));
            return;
        }
        m_inputMessage->fillBuffer(m_zstreamBuffer.data(), decryptedSize);
        m_inputMessage->setMessageSize(m_inputMessage->getHeaderSize() + decryptedSize);
    }

    if (m_recorder) {
        m_recorder->addInputPacket(m_inputMessage);
    }
    onRecv(m_inputMessage);
}

void Protocol::rubinotSend(const OutputMessagePtr& outputMessage, bool /*rawPacket*/)
{
    // RubinOT framing. Build the payload [u8 padCount][content][0x33*padCount]
    // (already a multiple of 8), optionally XTEA-encrypt it, then prepend the
    // 6-byte [u16 blockCount][u32 B] header.
    outputMessage->wrapRubinotPayload();

    // the wrapped payload is now [m_headerPos .. m_headerPos + m_messageSize)
    uint8* payload = outputMessage->getHeaderBuffer();
    uint32 payloadSize = outputMessage->getMessageSize();

    // XTEA-encrypt the wrapped block in place (the login packet is sent
    // before XTEA is enabled, so it stays cleartext).
    if (m_xteaEncryptionEnabled) {
        uint32* buffer = (uint32*)payload;
        uint32 words = payloadSize / 4;
        uint32_t readPos = 0;
        while (readPos < words) {
            uint32 v0 = buffer[readPos], v1 = buffer[readPos + 1];
            uint32 delta = 0x61C88647;
            uint32 sum = 0;
            for (int32 i = 0; i < 32; i++) {
                v0 += ((v1 << 4 ^ v1 >> 5) + v1) ^ (sum + m_xteaKey[sum & 3]);
                sum -= delta;
                v1 += ((v0 << 4 ^ v0 >> 5) + v0) ^ (sum + m_xteaKey[sum >> 11 & 3]);
            }
            buffer[readPos] = v0; buffer[readPos + 1] = v1;
            readPos += 2;
        }
    }

    // blockCount = payload.length / 8.
    //
    // O campo B muda de significado no meio da conexao:
    //   - login packet (ainda sem XTEA): CRC32 do payload (server atualizou
    //     01/10/2026, antes era adler32).
    //   - pos-login (XTEA ligado): NUMERO DE SEQUENCIA incremental.
    uint16 blockCount = (uint16)(payloadSize / 8);
    uint32 b = m_xteaEncryptionEnabled ? m_packetNumber++
                                       : (uint32)::crc32(0, payload, payloadSize);
    outputMessage->writeRubinotHeader(blockCount, b);
}

void Protocol::rubinotInternalRecvHeader(uint8* buffer, uint32 size)
{
    // read [u16 blockCount]
    m_inputMessage->fillBuffer(buffer, size);
    uint16 blockCount = m_inputMessage->getU16();

    // read [u32 B] + payload (blockCount * 8 bytes)
    uint32 remainingSize = 4 + (uint32)blockCount * 8;
    if (m_connection)
        m_connection->read(remainingSize, std::bind(&Protocol::rubinotInternalRecvData, asProtocol(), std::placeholders::_1, std::placeholders::_2));
}

// Blindagem do caminho de decodificacao. Abaixo, XTEA, unwrapRubinotPayload e o
// inflate lancam stdext::exception em varias condicoes reais: padCount invalido,
// "eof reached" no getU32, e "max buffer size reached" quando a mensagem
// descomprimida nao cabe em BUFFER_MAXSIZE. Nenhuma delas era tratada -- a
// excecao subia pelo callback de leitura do socket e NINGUEM re-armava o recv().
// A conexao seguia aberta, o servidor seguia mandando, e o client nao lia mais
// nada: o jogo "trava tudo". E o mesmo modo de falha que o comentario do ramo
// decompressedSize==0 ja documentava, so que pela via da excecao.
//
// Trocar de andar e o pior caso: e quando vem o maior pacote de mapa comprimido
// -- e, ate o tunel ser corrigido (o parseFields que so lia TLV tag 0x05),
// NENHUMA mensagem comprimida chegava, entao este caminho nunca tinha rodado.
void Protocol::rubinotInternalRecvData(uint8* buffer, uint32 size)
{
    try {
        rubinotDecodeAndDispatch(buffer, size);
    } catch (stdext::exception& e) {
        g_logger.error(stdext::format("[rubinot-recv] mensagem descartada: %s", e.what()));
        recv();   // perder uma mensagem e ruim; ficar surdo e fatal
    } catch (std::exception& e) {
        g_logger.error(stdext::format("[rubinot-recv] mensagem descartada (std): %s", e.what()));
        recv();
    } catch (...) {
        g_logger.error("[rubinot-recv] mensagem descartada (excecao desconhecida)");
        recv();
    }
}

void Protocol::rubinotDecodeAndDispatch(uint8* buffer, uint32 size)
{
    // process data only if really connected
    if (!isConnected()) {
        g_logger.traceError("received data while disconnected");
        return;
    }

    m_inputMessage->fillBuffer(buffer, size);

    // [u32 B]: server->client this is a sequence number; bit 0x80000000
    // means the content is zlib raw-deflate compressed.
    uint32 b = m_inputMessage->getU32();
    bool decompress = (b & 0x80000000) != 0;

    // after reading B, m_readPos points at the start of the payload
    uint32 payloadSize = m_inputMessage->getUnreadSize();

    // Frame de CHALLENGE em texto claro no meio da sessao.
    //
    // Toda vez que uma ponte do ExitLag e reaberta (acontece o tempo todo nos
    // mundos BR) o servidor manda um novo "challenge": seq=0 e um unico bloco
    // de 8 bytes SEM criptografia -- `01 1f <u32 unix-ts> <rnd> ff`, i.e.
    // padCount=1, opcode 0x1F, timestamp, 1 byte aleatorio e o 0xFF de
    // enchimento. O proxy repassa esse frame ao client no meio da partida, e o
    // client o decifrava com a chave XTEA da sessao, gerando 8 bytes de lixo.
    // O unico filtro que existia (padCount <= 7) deixa passar 8/256 (~3%) dos
    // lixos, que entao eram parseados como opcodes aleatorios. Medido numa
    // sessao BR: 505 desses frames em 71 min, 16 aceitos como "mensagem".
    // Foi assim que apareceu uma janela "You are dead" vazia com o personagem
    // com HP cheio (lixo = 0x28 + deathType 0x7f), alem dos
    // "[unhandled-opcode]" orfaos (0x20, 0x5d...) e das linhas
    // "invalid rubinot padCount" que se repetiam no log.
    //
    // Um frame de dados legitimo nunca tem seq=0 (o primeiro da sessao ja vem
    // com seq>=1 e bit 31 de compressao), entao descartar `seq==0 && 8 bytes &&
    // 01 1f` e seguro. Com a XTEA desligada (login) nada muda: o challenge
    // inicial continua sendo tratado normalmente pelo caminho de login.
    if (m_xteaEncryptionEnabled && b == 0 && payloadSize == 8) {
        const uint8* raw = m_inputMessage->getReadBuffer();
        if (raw[0] == 0x01 && raw[1] == 0x1F) {
            static int s_challengeLixo = 0;
            ++s_challengeLixo;
            if (s_challengeLixo <= 3 || s_challengeLixo % 50 == 0)
                g_logger.error(stdext::format("[CHALLENGE-IGNORADO] #%d challenge em texto claro no meio da sessao descartado (seria lixo apos XTEA)",
                    s_challengeLixo));
            recv();   // manter o loop de leitura vivo
            return;
        }
    }

    if (m_xteaEncryptionEnabled) {
        if (payloadSize % 8 != 0) {
            g_logger.traceError(stdext::format("invalid encrypted rubinot message %i", (int)payloadSize));
            recv();   // manter o loop de leitura vivo (ver nota em decompressedSize)
            return;
        }
        uint32* xbuffer = (uint32*)(m_inputMessage->getReadBuffer());
        uint32 words = payloadSize / 4;
        uint32_t readPos = 0;
        while (readPos < words) {
            uint32 v0 = xbuffer[readPos], v1 = xbuffer[readPos + 1];
            uint32 delta = 0x61C88647;
            uint32 sum = 0xC6EF3720;
            for (int32 i = 0; i < 32; i++) {
                v1 -= ((v0 << 4 ^ v0 >> 5) + v0) ^ (sum + m_xteaKey[sum >> 11 & 3]);
                sum += delta;
                v0 -= ((v1 << 4 ^ v1 >> 5) + v1) ^ (sum + m_xteaKey[sum & 3]);
            }
            xbuffer[readPos] = v0; xbuffer[readPos + 1] = v1;
            readPos += 2;
        }
    }

    // strip [u8 padCount] + trailing 0xFF padding -> unread region is `content`
    m_inputMessage->unwrapRubinotPayload();

    if (decompress) {
        // O RubinOT comprime CADA mensagem como um raw-deflate independente e
        // completo -- nao um stream continuo pela conexao inteira. Sem o reset,
        // a primeira mensagem comprimida decodifica (o mapa do login aparece) e
        // todas as seguintes falham ou rendem 0 bytes, e como elas carregam as
        // confirmacoes de movimento (0x6D + 0x66 vem juntos num pacote
        // comprimido), o personagem nunca sai do lugar.
        inflateReset(&m_zstream);
        m_zstream.next_in = m_inputMessage->getReadBuffer();
        m_zstream.next_out = m_zstreamBuffer.data();
        m_zstream.avail_in = m_inputMessage->getUnreadSize();
        m_zstream.avail_out = m_zstreamBuffer.size();
        int zret = inflate(&m_zstream, Z_FINISH);
        if (zret != Z_OK && zret != Z_STREAM_END) {
            g_logger.traceError(stdext::format("failed to decompress rubinot message (zret=%d avail_in=%u avail_out=%u)",
                zret, (unsigned)m_zstream.avail_in, (unsigned)m_zstream.avail_out));
            recv();   // manter o loop de leitura vivo (ver nota em decompressedSize)
            return;
        }
        int decompressedSize = m_zstreamBuffer.size() - m_zstream.avail_out;

        // Z_OK com avail_out == 0 nao e sucesso: significa que a saida NAO
        // coube no buffer e a mensagem foi truncada. O teste acima aceitava
        // isso como valido e entregava meia mensagem ao parser -- e como o
        // pacote de mapa do teleporte e o maior de todos, era o candidato
        // natural a estourar. Registrar para nao passar batido de novo.
        // Z_OK com avail_out == 0 = a saida nao coube. Antes isso so era logado e
        // a mensagem PELA METADE seguia para o parser, que desandava no meio do
        // mapa. Entregar meia mensagem e pior que nao entregar nenhuma: descarta,
        // re-arma a leitura e segue vivo. Se esta linha aparecer no log, o remedio
        // e aumentar BUFFER_MAXSIZE -- ela diz de quanto foi o estouro.
        if (zret == Z_OK && m_zstream.avail_out == 0) {
            g_logger.error(stdext::format(
                "[zlib] mensagem TRUNCADA e DESCARTADA: nao coube no buffer de %d bytes (avail_in=%u)",
                (int)m_zstreamBuffer.size(), (unsigned)m_zstream.avail_in));
            recv();
            return;
        }

        if (decompressedSize == 0) {
            static int s_zero = 0;
            if (s_zero < 20) {
                s_zero++;
                g_logger.info(stdext::format("[zlib] mensagem comprimida rendeu 0 bytes (zret=%d)", zret));
            }
            // Mensagem comprimida que rende 0 bytes (keep-alive) NAO e erro:
            // so nao ha nada para parsear. O `return` seco aqui era fatal --
            // quem re-arma a leitura do socket e o recv() no fim de
            // ProtocolGame::onRecv, entao sair antes dele deixava o client
            // surdo para sempre: a conexao seguia aberta, o servidor seguia
            // mandando, e nada mais era lido. Era isso que congelava o jogo
            // depois do primeiro passo (o servidor executava o caminho todo,
            // mas o client nunca via as confirmacoes seguintes).
            recv();
            return;
        }
        // replace the message body with the decompressed content
        m_inputMessage->setHeaderSize(0);
        m_inputMessage->fillBuffer(m_zstreamBuffer.data(), decompressedSize);
        m_inputMessage->setMessageSize(decompressedSize);
    }

    // Dump de RE do wire format do RubinOT 1520 (ate 32 KB de hex por mensagem,
    // prefixo "[rubinot-msg]"). Ja cumpriu o papel -- o formato esta decodificado
    // -- e sai caro: hex de cada mensagem recebida a cada frame, e o shell.html
    // faz POST desse log de 2 em 2s, ou seja subia a sessao decifrada inteira.
    // Ligue de novo so quando precisar decodificar um opcode novo.
#ifdef RUBINOT_WIRE_DUMP
    {
        const uint8* dbg = m_inputMessage->getReadBuffer();
        uint32 dn = m_inputMessage->getUnreadSize();
        uint32 dcap = dn > 32768 ? 32768 : dn;
        std::string hx;
        hx.reserve(dcap * 3);
        for (uint32 i = 0; i < dcap; i++)
            hx += stdext::format("%02x", (int)dbg[i]);  // no spaces -> compacta
        g_logger.info(stdext::format("[rubinot-msg] readPos=%d unread=%u dumped=%u decompress=%d hex:%s",
            (int)m_inputMessage->getReadPos(), (unsigned)dn, (unsigned)dcap, (int)decompress, hx.c_str()));
    }
#endif

    if (m_recorder) {
        m_recorder->addInputPacket(m_inputMessage);
    }
    onRecv(m_inputMessage);
}

void Protocol::generateXteaKey()
{
    // Esta chave cifra a sessao inteira. Semear mt19937 com time(NULL) dava
    // poucos milhares de sementes plausiveis: quem capturasse o trafego
    // recuperava a chave por forca bruta da semente, e dois logins no mesmo
    // segundo usavam a MESMA chave. std::random_device e o CSPRNG do sistema
    // (no Emscripten cai em crypto.getRandomValues).
    std::random_device rd;
    m_xteaKey[0] = rd();
    m_xteaKey[1] = rd();
    m_xteaKey[2] = rd();
    m_xteaKey[3] = rd();
}

void Protocol::setXteaKey(uint32 a, uint32 b, uint32 c, uint32 d)
{
    m_xteaKey[0] = a;
    m_xteaKey[1] = b;
    m_xteaKey[2] = c;
    m_xteaKey[3] = d;
}

std::vector<uint32> Protocol::getXteaKey()
{
    std::vector<uint32> xteaKey;
    xteaKey.resize(4);
    for (int i = 0; i < 4; ++i)
        xteaKey[i] = m_xteaKey[i];
    return xteaKey;
}

bool Protocol::xteaDecrypt(const InputMessagePtr& inputMessage)
{
    uint32 encryptedSize = inputMessage->getUnreadSize();
    if (encryptedSize % 8 != 0) {
        g_logger.traceError(stdext::format("invalid encrypted network message %i", (int)encryptedSize));
        return false;
    }

    uint32* buffer = (uint32*)(inputMessage->getReadBuffer());
    uint32_t readPos = 0;

    while (readPos < encryptedSize / 4) {
        uint32 v0 = buffer[readPos], v1 = buffer[readPos + 1];
        uint32 delta = 0x61C88647;
        uint32 sum = 0xC6EF3720;

        for (int32 i = 0; i < 32; i++) {
            v1 -= ((v0 << 4 ^ v0 >> 5) + v0) ^ (sum + m_xteaKey[sum >> 11 & 3]);
            sum += delta;
            v0 -= ((v1 << 4 ^ v1 >> 5) + v1) ^ (sum + m_xteaKey[sum & 3]);
        }
        buffer[readPos] = v0; buffer[readPos + 1] = v1;
        readPos = readPos + 2;
    }

    uint32 decryptedSize = m_bigPackets ? (inputMessage->getU32() + 4) : (inputMessage->getU16() + 2);
    int sizeDelta = decryptedSize - encryptedSize;
    if (sizeDelta > 0 || -sizeDelta > (int)encryptedSize) {
        g_logger.traceError("invalid decrypted network message");
        return false;
    }

    inputMessage->setMessageSize(inputMessage->getMessageSize() + sizeDelta);
    return true;
}

void Protocol::xteaEncrypt(const OutputMessagePtr& outputMessage)
{
    outputMessage->writeMessageSize(m_bigPackets);
    uint32 encryptedSize = outputMessage->getMessageSize();

    //add bytes until reach 8 multiple
    if ((encryptedSize % 8) != 0) {
        uint32 n = 8 - (encryptedSize % 8);
        outputMessage->addPaddingBytes(n);
        encryptedSize += n;
    }

    uint32_t readPos = 0;
    uint32* buffer = (uint32*)(outputMessage->getDataBuffer() - (m_bigPackets ? 4 : 2));
    while (readPos < encryptedSize / 4) {
        uint32 v0 = buffer[readPos], v1 = buffer[readPos + 1];
        uint32 delta = 0x61C88647;
        uint32 sum = 0;

        for (int32 i = 0; i < 32; i++) {
            v0 += ((v1 << 4 ^ v1 >> 5) + v1) ^ (sum + m_xteaKey[sum & 3]);
            sum -= delta;
            v1 += ((v0 << 4 ^ v0 >> 5) + v0) ^ (sum + m_xteaKey[sum >> 11 & 3]);
        }
        buffer[readPos] = v0; buffer[readPos + 1] = v1;
        readPos = readPos + 2;
    }
}

void Protocol::onConnect()
{
    callLuaField("onConnect");
}

void Protocol::onRecv(const InputMessagePtr& inputMessage)
{
    callLuaField("onRecv", inputMessage);
}

void Protocol::onError(const boost::system::error_code& err)
{
    callLuaField("onError", err.message(), err.value());
    disconnect();
}

void Protocol::onPlayerPacket(const std::shared_ptr<std::vector<uint8_t>>& packet)
{
    if (m_disconnected)
        return;
    auto self(asProtocol());
    boost::asio::post(g_ioService, [&, self, packet] {
        if (m_disconnected)
            return;
        m_inputMessage->reset();

        m_inputMessage->setHeaderSize(0);
        m_inputMessage->fillBuffer(packet->data(), packet->size());
        m_inputMessage->setMessageSize(packet->size());
        onRecv(m_inputMessage);
    });
}

void Protocol::onProxyPacket(const std::shared_ptr<std::vector<uint8_t>>& packet)
{
    if (m_disconnected)
        return;
    auto self(asProtocol());
    boost::asio::post(g_ioService, [&, self, packet] {
        if (m_disconnected)
            return;
        m_inputMessage->reset();

        // first update message header size
        int headerSize = m_bigPackets ? 4 : 2; // 2 bytes for message size
        if (m_checksumEnabled)
            headerSize += 4; // 4 bytes for checksum
        if (m_xteaEncryptionEnabled)
            headerSize += m_bigPackets ? 4 : 2; // 2 bytes for XTEA encrypted message size
        m_inputMessage->setHeaderSize(headerSize);
        m_inputMessage->fillBuffer(packet->data(), m_bigPackets ? 4 : 2);
        m_inputMessage->readSize(m_bigPackets);
        internalRecvData(packet->data() + (m_bigPackets ? 4 : 2), packet->size() - (m_bigPackets ? 4 : 2));
    });
}

void Protocol::onLocalDisconnected(boost::system::error_code ec)
{
    if (m_disconnected)
        return;
    auto self(asProtocol());
    boost::asio::post(g_ioService, [&, self, ec] {
        if (m_disconnected)
            return;
        m_disconnected = true;
        onError(ec);
    });
}
