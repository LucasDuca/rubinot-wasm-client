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

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif
#include "protocolgame.h"
#include "game.h"
#include "client.h"
#include <framework/core/application.h>
#include <framework/platform/platform.h>
#include <framework/util/crypt.h>
#include <framework/util/extras.h>

void ProtocolGame::send(const OutputMessagePtr& outputMessage, bool rawPacket)
{
    // avoid usage of automated sends (bot modules)
    if(!g_game.checkBotProtection())
        return;
#ifdef __EMSCRIPTEN__
    if (!rawPacket && outputMessage && outputMessage->getMessageSize() > 0) {
        std::string buf = outputMessage->getBuffer();
        int txOp = (uint8_t)buf[0];
        EM_ASM_INT({ if(window._opSendLog) window._opSendLog.push($0); }, txOp);
    }
#endif
    Protocol::send(outputMessage, rawPacket);
}

void ProtocolGame::sendExtendedOpcode(uint8 opcode, const std::string& buffer)
{
    g_game.enableBotCall();
#ifdef __EMSCRIPTEN__
    // RubinOT: only allow the 4 required ExtOps. Bot/Lua modules also call
    // sendExtendedOpcode — with the enable check bypassed they would send
    // unknown sub-opcodes (e.g. 0xC9 bot JSON) and the server kicks instantly.
    if(opcode == 0x14 || opcode == 0x10 || opcode == 0x1A || opcode == 0x00 || opcode == 0x20) {
        OutputMessagePtr msg(new OutputMessage);
        msg->addU8(Proto::ClientExtendedOpcode);
        msg->addU8(opcode);
        msg->addRawString(buffer); // raw, sem u16 de tamanho (igual probe_v62/nativo)
        Protocol::send(msg);
    }
#else
    if(m_enableSendExtendedOpcode) {
        OutputMessagePtr msg(new OutputMessage);
        msg->addU8(Proto::ClientExtendedOpcode);
        msg->addU8(opcode);
        msg->addString(buffer);
        send(msg);
    } else {
        g_logger.error(stdext::format("Unable to send extended opcode %d, extended opcodes are not enabled on this server.", opcode));
    }
#endif
    g_game.disableBotCall();
}

void ProtocolGame::sendWorldName()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addRawString(m_worldName + "\n");
    send(msg, true);
}

void ProtocolGame::sendRubinotLoginPacket(uint challengeTimestamp, uint8 challengeRandom)
{
    // RubinOT (Cellenium) login packet. Reconstructed from a validated capture
    // (see memory/rubinot_cellenium.md + C:/dev/test_cellenium_v4.js). Only
    // reached when the GameRubinotProtocol feature is enabled (cellenium-hybrid).
    static const char* RUBINOT_CLIENT_VERSION_STR =
        "15.02.bc1c972787c8b68ef298879b3db94b2e3b98ea6c";
    static const char* RUBINOT_EXTENDED_ID = "RubinOT";
    const uint16 RUBINOT_OS = 5;
    const uint16 RUBINOT_PROTOCOL = 1520;
    const uint32 RUBINOT_CLIENT_VERSION = 1520;
    // Build number no fim do bloco RSA -- e ESTE campo que o servidor usa no
    // check de versao. Confirmado de novo em 11/08: o client oficial atualizado
    // manda a MESMA string de versao de maio e so o numero abaixo muda.
    //   4013 = build de maio/2026 (rejeitado desde o update de 01/08)
    //   4044 = build de 01/08/2026 (rejeitado desde o update de 11/08)
    //   4046 = build de 11/08/2026 (rejeitado desde o update de ~20/08)
    //   4047 = MINIMO do mundo Cellenium em 20/08 (sondado via probe_sweep.js)
    //   4100 = valor em uso: o mundo MALVERIA (BR) exige um minimo MAIOR que 4047
    //
    // 20/08: o check do servidor e um MINIMO, nao um valor exato -- e o minimo
    // VARIA POR MUNDO. Sondando Cellenium como oraculo (probe_sweep.js), 4047..
    // 9999 sao TODOS aceitos (op=0x43) e 4000..4046 rejeitados ("too old"), logo
    // o gate la e build >= 4047. Mas o Malveria (BR, atualizado antes) rejeitou
    // 4047 com o mesmo client -- o minimo dele e mais alto. Como o IP do Malveria
    // so existe dentro do tunel ExitLag (nao da pra sondar direto) e o mecanismo
    // e min-check com faixa ampla, usamos 4100: folga confortavel sobre o minimo
    // provavel do Malveria (~4048-4060, incrementos historicos +1/+2) e ainda
    // perto do build real (anomalia desprezivel). Se algum mundo subir acima de
    // 4100, subir aqui. So este u16 muda; cabecalho segue os=5/proto=1520/cver=1520.
    //
    // COMO RECAPTURAR quando voltar "Your client version is too old" (metodo
    // novo e MUITO mais rapido que o MITM -- nao precisa do client oficial nem
    // de mexer no hosts):
    //
    //   node C:\dev\probe_sweep.js
    //
    // Ele faz UM login HTTPS (conta clone embutida), pega o challenge do proprio
    // servidor e varre um range de builds no campo abaixo, imprimindo qual e
    // aceito. Editar o range no topo do script se o minimo pular alto. Fallback
    // MITM antigo (caso o probe pare de funcionar): node mitm-oficial-tls.js +
    // apontar loginex.rubinot.com.br p/ 127.0.0.1 no hosts + entrar pelo client
    // oficial + python decodificar-login.py (challenge fabricado, formato
    // 01 00 00 00 00 00 01 | 1f | u32 ts | u8 rnd | ff).
    //
    // O bloco RSA abre porque o RubinOT usa o modulo padrao do OTServ, cuja
    // chave privada e publica (C:\dev\otserv-key.pem, tirada do opentibiabr/
    // canary). Nao precisa tocar no binario protegido.
    // 04/09/2026: 4100 servia SO ao Malveria. Os mundos nascidos do merge de
    // 12/08 (Auroria, Belaria, Bellum, Elysian, Lunarian, Mystian...) exigem
    // minimo MAIOR e derrubavam a conexao logo apos o challenge -- silenciosos,
    // sem nem mandar o 0x14. Medido no log do proxy: Malveria fechava com
    // down=90 (resposta real) e todos os outros com down=14, que e exatamente o
    // tamanho do challenge documentado acima.
    // Subido para 9999, o topo da faixa que a sondagem do Cellenium provou
    // aceita (4047..9999 todos com op=0x43). Como o check e um MINIMO de faixa
    // ampla, um valor alto vale para qualquer mundo -- o custo e so a anomalia
    // de ficar longe do build real, que o proprio bloco acima ja classificou
    // como desprezivel.
    // 02/10/2026: 9999 + ExtOp 0x00(BUILD=4087) = kick em ~2s (server cruza os
    // dois builds). 9999 sozinho = timeout fixo de ~310s. probe_v62 com 4087 nos
    // DOIS lugares sobreviveu 20min. Manter igual ao BUILD do ExtOp 0x00 em game.cpp.
    const uint16 RUBINOT_RSA_TAIL = 4200;

    OutputMessagePtr msg(new OutputMessage);

    // ---- cleartext header ----
    msg->addU8(Proto::ClientPendingGame);            // 0x0A
    msg->addU16(RUBINOT_OS);                         // os = 5
    msg->addU16(RUBINOT_PROTOCOL);                   // protocol version = 1520
    msg->addU32(RUBINOT_CLIENT_VERSION);             // client version = 1520
    msg->addString(RUBINOT_CLIENT_VERSION_STR);      // "15.02.<sha1>"
    msg->addString(RUBINOT_EXTENDED_ID);             // "RubinOT"
    msg->addU8(0);                                   // separator before RSA block

    // ---- RSA block (128-byte plaintext, RSA-encrypted in place) ----
    int offset = msg->getMessageSize();
    msg->addU8(0);                                   // first RSA byte must be 0

    // 16-byte XTEA key
    generateXteaKey();
    msg->addU32(m_xteaKey[0]);
    msg->addU32(m_xteaKey[1]);
    msg->addU32(m_xteaKey[2]);
    msg->addU32(m_xteaKey[3]);

#ifdef __EMSCRIPTEN__
    EM_ASM({
        try {
            fetch('/__xtea_key__/', {method:'POST',
                headers:{'Content-Type':'application/json'},
                body:JSON.stringify({k:[$0>>>0,$1>>>0,$2>>>0,$3>>>0],ts:Date.now()})
            });
        } catch(e){}
    }, m_xteaKey[0], m_xteaKey[1], m_xteaKey[2], m_xteaKey[3]);
#endif

    msg->addU8(0);                                   // gm flag
    msg->addString(m_sessionKey);                    // HTTPS session.sessionkey verbatim
    msg->addString(m_characterName);
    msg->addU32(challengeTimestamp);
    msg->addU8(challengeRandom);
    msg->addString(RUBINOT_EXTENDED_ID);             // "RubinOT"
    msg->addU16(RUBINOT_RSA_TAIL);                   // build do client oficial

    int paddingBytes = g_crypt.rsaGetSize() - (msg->getMessageSize() - offset);
    VALIDATE(paddingBytes >= 0);
    msg->addPaddingBytes(paddingBytes);              // zero-pad to 128
    msg->encryptRsa();

    // [LOGIN-PKT] (08/09/2026) O log do proxy mostra DUAS assinaturas de login
    // saindo do mesmo slot -- up=213 (o servidor fecha no challenge, sem
    // mensagem) e up=241 (o servidor responde a manutencao). 28 bytes de
    // diferenca, e num slot o unico campo de tamanho variavel e o sessionKey.
    // Esta linha diz qual das duas saiu, sem registrar a chave nem a senha:
    // so tamanhos.
    {
        static int s_lp = 0;
        if (++s_lp <= 40 || (s_lp % 100) == 0)
            g_logger.error(stdext::format(
                "[LOGIN-PKT] #%d char='%s' mundo='%s' conta=%d chars sessao=%d chars "
                "token=%d chars tail=%d totalAntesDoRsa=%d",
                s_lp, m_characterName.c_str(), m_worldName.c_str(),
                (int)m_accountName.size(), (int)m_sessionKey.size(),
                (int)m_authenticatorToken.size(), (int)RUBINOT_RSA_TAIL,
                (int)msg->getMessageSize()));
    }

    // RubinOT framing: the login packet is sent BEFORE XTEA is enabled
    // (cleartext payload), but the frame still carries the adler32 + padding.
    enableRubinotProtocol();
    enableChecksum();

    send(msg);

    // From here on the connection is XTEA-encrypted.
    enableXteaEncryption();
}

void ProtocolGame::sendLoginPacket(uint challengeTimestamp, uint8 challengeRandom)
{
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        sendRubinotLoginPacket(challengeTimestamp, challengeRandom);
        return;
    }

    OutputMessagePtr msg(new OutputMessage);

    msg->addU8(Proto::ClientPendingGame);
    msg->addU16(g_game.getOs());
    msg->addU16(g_game.getCustomProtocolVersion());

    if (g_game.getFeature(Otc::GameClientVersion))
        msg->addU32(g_game.getClientVersion());

    if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1240)
        msg->addString(std::to_string(g_game.getClientVersion()));

    if (g_game.getFeature(Otc::GameContentRevision))
        msg->addU16(g_things.getContentRevision());

    if (g_game.getFeature(Otc::GamePreviewState))
        msg->addU8(0);

    int offset = msg->getMessageSize();
    // first RSA byte must be 0
    msg->addU8(0);

    if (g_game.getFeature(Otc::GameLoginPacketEncryption)) {
        // xtea key
        generateXteaKey();
        msg->addU32(m_xteaKey[0]);
        msg->addU32(m_xteaKey[1]);
        msg->addU32(m_xteaKey[2]);
        msg->addU32(m_xteaKey[3]);
        msg->addU8(0); // is gm set?
    }

    if (g_game.getFeature(Otc::GameSessionKey)) {
        msg->addString(m_sessionKey);
        msg->addString(m_characterName);
    } else {
        if (g_game.getFeature(Otc::GameAccountNames))
            msg->addString(m_accountName);
        else
            msg->addU32(stdext::from_string<uint32>(m_accountName));

        msg->addString(m_characterName);
        msg->addString(m_accountPassword);

        if (g_game.getFeature(Otc::GameAuthenticator))
            msg->addString(m_authenticatorToken);
    }

    if (g_game.getFeature(Otc::GameChallengeOnLogin)) {
        msg->addU32(challengeTimestamp);
        msg->addU8(challengeRandom);
    }

    std::string extended = callLuaField<std::string>("getLoginExtendedData");
    if (!extended.empty()) {
        msg->addString(extended);
    } else {
        msg->addString(std::string("OTCv8"));
        std::string version = g_app.getVersion();
        version = stdext::split(version, " ")[0];
        stdext::replace_all(version, ".", "");
        if (version.length() == 2) {
            version += "0";
        }
        msg->addU16(atoi(version.c_str()));
    }

    // encrypt with RSA
    if (g_game.getFeature(Otc::GameLoginPacketEncryption)) {
        int paddingBytes = g_crypt.rsaGetSize() - (msg->getMessageSize() - offset);
        VALIDATE(paddingBytes >= 0);
        msg->addPaddingBytes(paddingBytes);
        msg->encryptRsa();
    }

    if (g_game.getFeature(Otc::GameSendIdentifiers)) {
        std::string user = g_platform.getUserName().substr(0, 20);
        std::string cpu = g_platform.getCPUName().substr(0, 20);
        uint32_t memory = (g_platform.getTotalSystemMemory() / (1024 * 1024));
        auto macs = g_platform.getMacAddresses();
        if (macs.size() > 4) {
            macs.resize(4);
        }

        offset = msg->getMessageSize();
        msg->addU8(0); // first RSA byte must be 0
        msg->addString(user); // max 22 bytes
        msg->addString(cpu); // max 22 bytes
        msg->addU32(memory);
        msg->addU8(macs.size());
        for (auto& mac : macs) {
            msg->addString(mac); // 18 bytes
        }
        if (g_game.getFeature(Otc::GameLoginPacketEncryption)) {
            int paddingBytes = g_crypt.rsaGetSize() - (msg->getMessageSize() - offset);
            VALIDATE(paddingBytes >= 0);
            msg->addPaddingBytes(paddingBytes);
            msg->encryptRsa();
        }
    }

    if(g_game.getFeature(Otc::GameProtocolChecksum))
        enableChecksum();

    send(msg);

    if(g_game.getFeature(Otc::GameLoginPacketEncryption))
        enableXteaEncryption();

    if (g_game.getFeature(Otc::GamePacketCompression))
        enableCompression();

    if (g_game.getFeature(Otc::GameSequencedPackets))
        enabledSequencedPackets();
}

void ProtocolGame::sendEnterGame()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientEnterGame);
    send(msg);
}

void ProtocolGame::sendLogout()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientLeaveGame);
    send(msg);
}

void ProtocolGame::sendPing()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientPing);
#ifdef __EMSCRIPTEN__
    // BR: o client oficial manda 0x1D + u16 contador (0..199, +1 por ping).
    // O Cellenium continua com o 0x1D de 1 byte.
    if(g_game.isRubinotBR()) {
        static uint16 s_pingCounter = 0;
        s_pingCounter = (uint16)((s_pingCounter + 1) % 200);
        msg->addU16(s_pingCounter);
    }
#endif
    Protocol::send(msg);
}

void ProtocolGame::sendRawBytes(const std::string& bytes)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addRawString(bytes);
    Protocol::send(msg);
}

void ProtocolGame::sendPingBack()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientPingBack);
    send(msg);
}

void ProtocolGame::sendNewPing(uint32_t pingId, uint16_t localPing, uint16_t fps)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientNewPing);
    msg->addU32(pingId);
    msg->addU16(localPing);
    msg->addU16(fps);
    send(msg);
}

void ProtocolGame::sendAutoWalk(const std::vector<Otc::Direction>& path)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientAutoWalk);
    msg->addU8(path.size());
    for(Otc::Direction dir : path) {
        uint8 byte;
        switch(dir) {
            case Otc::East:
                byte = 1;
                break;
            case Otc::NorthEast:
                byte = 2;
                break;
            case Otc::North:
                byte = 3;
                break;
            case Otc::NorthWest:
                byte = 4;
                break;
            case Otc::West:
                byte = 5;
                break;
            case Otc::SouthWest:
                byte = 6;
                break;
            case Otc::South:
                byte = 7;
                break;
            case Otc::SouthEast:
                byte = 8;
                break;
            default:
                byte = 0;
                break;
        }
        msg->addU8(byte);
    }
    send(msg);
}

void ProtocolGame::sendWalkNorth()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWalkNorth);
    send(msg);
}

void ProtocolGame::sendWalkEast()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWalkEast);
    send(msg);
}

void ProtocolGame::sendWalkSouth()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWalkSouth);
    send(msg);
}

void ProtocolGame::sendWalkWest()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWalkWest);
    send(msg);
}

void ProtocolGame::sendStop()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientStop);
    send(msg);
}

void ProtocolGame::sendWalkNorthEast()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWalkNorthEast);
    send(msg);
}

void ProtocolGame::sendWalkSouthEast()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWalkSouthEast);
    send(msg);
}

void ProtocolGame::sendWalkSouthWest()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWalkSouthWest);
    send(msg);
}

void ProtocolGame::sendWalkNorthWest()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWalkNorthWest);
    send(msg);
}

void ProtocolGame::sendTurnNorth()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientTurnNorth);
    send(msg);
}

void ProtocolGame::sendTurnEast()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientTurnEast);
    send(msg);
}

void ProtocolGame::sendTurnSouth()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientTurnSouth);
    send(msg);
}

void ProtocolGame::sendTurnWest()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientTurnWest);
    send(msg);
}

void ProtocolGame::sendEquipItem(int itemId, int countOrSubType)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientEquipItem);
    // RubinOT: thing id vai em u32 nos pacotes de acao (o .dat declara
    // 66125 itens, que nao cabem em u16). Com u16 o servidor recusa a acao.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(itemId);
    else msg->addU16(itemId);
    if (g_game.getFeature(Otc::GameCountU16))
        msg->addU16(countOrSubType);
    else
        msg->addU8(countOrSubType);
    send(msg);
}

void ProtocolGame::sendMove(const Position& fromPos, int thingId, int stackpos, const Position& toPos, int count)
{
    // [MOVE-OUT] Sonda do pacote de mover item. O rastro generico "[mv]" fica
    // desligado por padrao (ver [RUIDO] em protocolgameparse.cpp), entao quando
    // o servidor responde "Sorry, not possible." nao havia como saber O QUE o
    // client tinha mandado -- o log so mostrava a recusa, sem o pacote.
    // Mover e acao do jogador (rara), entao logar todas nao afoga o log; mesmo
    // assim vai com teto, para o caso de um bot repetindo.
    //
    // Como ler: x == 65535 em fromPos/toPos significa que NAO e posicao de mapa
    // -- y >= 64 e container (cid = y - 64, slot = z) e y < 64 e slot de
    // inventario. O stackpos so vale quando fromPos e mapa de verdade.
    {
        static int s_moveLog = 0;
        if (s_moveLog < 200) {
            s_moveLog++;
            g_logger.error(stdext::format(
                "[MOVE-OUT] #%d de=(%d,%d,%d) id=%d stackpos=%d para=(%d,%d,%d) count=%d",
                s_moveLog, (int)fromPos.x, (int)fromPos.y, (int)fromPos.z,
                thingId, stackpos, (int)toPos.x, (int)toPos.y, (int)toPos.z, count));
        }
    }

    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientMove);
    addPosition(msg, fromPos);
    // RubinOT: thing id vai em u32 nos pacotes de acao (o .dat declara
    // 66125 itens, que nao cabem em u16). Com u16 o servidor recusa a acao.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(thingId);
    else msg->addU16(thingId);
    msg->addU8(stackpos);
    addPosition(msg, toPos);
    if(g_game.getFeature(Otc::GameCountU16))
        msg->addU16(count);
    else
        msg->addU8(count);
    send(msg);
}

void ProtocolGame::sendInspectNpcTrade(int itemId, int count)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientInspectNpcTrade);
    // RubinOT: thing id vai em u32 nos pacotes de acao (o .dat declara
    // 66125 itens, que nao cabem em u16). Com u16 o servidor recusa a acao.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(itemId);
    else msg->addU16(itemId);
    if (g_game.getFeature(Otc::GameCountU16))
        msg->addU16(count);
    else
        msg->addU8(count);
    send(msg);
}

void ProtocolGame::sendBuyItem(int itemId, int subType, int amount, bool ignoreCapacity, bool buyWithBackpack)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientBuyItem);
    // RubinOT: thing id vai em u32 nos pacotes de acao (o .dat declara
    // 66125 itens, que nao cabem em u16). Com u16 o servidor recusa a acao.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(itemId);
    else msg->addU16(itemId);
    msg->addU8(subType);
    msg->addU8(amount);
    msg->addU8(ignoreCapacity ? 0x01 : 0x00);
    msg->addU8(buyWithBackpack ? 0x01 : 0x00);
    send(msg);
}

void ProtocolGame::sendSellItem(int itemId, int subType, int amount, bool ignoreEquipped)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientSellItem);
    // RubinOT: thing id vai em u32 nos pacotes de acao (o .dat declara
    // 66125 itens, que nao cabem em u16). Com u16 o servidor recusa a acao.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(itemId);
    else msg->addU16(itemId);
    msg->addU8(subType);
    if(g_game.getFeature(Otc::GameDoubleShopSellAmount))
        msg->addU16(amount);
    else
        msg->addU8(amount);
    msg->addU8(ignoreEquipped ? 0x01 : 0x00);
    send(msg);
}

void ProtocolGame::sendCloseNpcTrade()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientCloseNpcTrade);
    send(msg);
}

void ProtocolGame::sendRequestTrade(const Position& pos, int thingId, int stackpos, uint creatureId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRequestTrade);
    addPosition(msg, pos);
    // RubinOT: thing id vai em u32 nos pacotes de acao (o .dat declara
    // 66125 itens, que nao cabem em u16). Com u16 o servidor recusa a acao.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(thingId);
    else msg->addU16(thingId);
    msg->addU8(stackpos);
    msg->addU32(creatureId);
    send(msg);
}

void ProtocolGame::sendInspectTrade(bool counterOffer, int index)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientInspectTrade);
    msg->addU8(counterOffer ? 0x01 : 0x00);
    msg->addU8(index);
    send(msg);
}

void ProtocolGame::sendAcceptTrade()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientAcceptTrade);
    send(msg);
}

void ProtocolGame::sendRejectTrade()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRejectTrade);
    send(msg);
}

void ProtocolGame::sendUseItem(const Position& position, int itemId, int stackpos, int index)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientUseItem);
    // RubinOT: id de thing vai em u32 nos pacotes de acao (o .dat tem 66125
    // itens). Com u16 o servidor responde "Sorry, not possible."
    // Provado no fio: 82 ffff030000 ae1c0000 00 00 -> servidor abriu a backpack.
    const bool rub = g_game.getFeature(Otc::GameRubinotProtocol);
    addPosition(msg, position);
    if (rub) msg->addU32(itemId); else msg->addU16(itemId);
    msg->addU8(stackpos);
    msg->addU8(index);
    send(msg);
}

void ProtocolGame::sendUseItemWith(const Position& fromPos, int itemId, int fromStackPos, const Position& toPos, int toThingId, int toStackPos)
{
    // [ENVIO] terceiro candidato do "Destination is out of reach.": usar item
    // (runa, corda, pa) num alvo fora de alcance.
    static int s_usewith = 0;
    if (s_usewith < 40) {
        s_usewith++;
        g_logger.error(stdext::format("[ENVIO-USEWITH] #%d de=%s item=%d para=%s alvo=%d",
            s_usewith, stdext::to_string(fromPos).c_str(), itemId,
            stdext::to_string(toPos).c_str(), toThingId));
    }

    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientUseItemWith);
    const bool rub = g_game.getFeature(Otc::GameRubinotProtocol);
    addPosition(msg, fromPos);
    if (rub) msg->addU32(itemId); else msg->addU16(itemId);
    msg->addU8(fromStackPos);
    addPosition(msg, toPos);
    if (rub) msg->addU32(toThingId); else msg->addU16(toThingId);
    msg->addU8(toStackPos);
    if (rub) msg->addU8(0);   // byte extra exigido pelo fork
    send(msg);
}

void ProtocolGame::sendUseOnCreature(const Position& pos, int thingId, int stackpos, uint creatureId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientUseOnCreature);
    const bool rub = g_game.getFeature(Otc::GameRubinotProtocol);
    addPosition(msg, pos);
    if (rub) msg->addU32(thingId); else msg->addU16(thingId);
    msg->addU8(stackpos);
    msg->addU32(creatureId);
    if (rub) msg->addU8(0);   // byte extra exigido pelo fork
    send(msg);
}

void ProtocolGame::sendRotateItem(const Position& pos, int thingId, int stackpos)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRotateItem);
    addPosition(msg, pos);
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(thingId);
    else msg->addU16(thingId);
    msg->addU8(stackpos);
    send(msg);
}

void ProtocolGame::sendWrapableItem(const Position& pos, int thingId, int stackpos)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWrapableItem);
    addPosition(msg, pos);
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(thingId);
    else msg->addU16(thingId);
    msg->addU8(stackpos);
    send(msg);
}

void ProtocolGame::sendCloseContainer(int containerId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientCloseContainer);
    msg->addU8(containerId);
    send(msg);
}

void ProtocolGame::sendUpContainer(int containerId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientUpContainer);
    msg->addU8(containerId);
    send(msg);
}

void ProtocolGame::sendEditText(uint id, const std::string& text)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientEditText);
    msg->addU32(id);
    msg->addString(text);
    send(msg);
}

void ProtocolGame::sendEditList(uint id, int doorId, const std::string& text)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientEditList);
    msg->addU8(doorId);
    msg->addU32(id);
    msg->addString(text);
    send(msg);
}

void ProtocolGame::sendLook(const Position& position, int thingId, int stackpos)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientLook);
    addPosition(msg, position);
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(thingId);
    else msg->addU16(thingId);
    msg->addU8(stackpos);
    send(msg);
}

void ProtocolGame::sendLookCreature(uint32 creatureId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientLookCreature);
    msg->addU32(creatureId);
    send(msg);
}

void ProtocolGame::sendTalk(Otc::MessageMode mode, int channelId, const std::string& receiver, const std::string& message, const Position& pos, Otc::Direction dir)
{
    if(message.empty())
        return;

    if(message.length() > 255) {
        g_logger.traceError("message too large");
        return;
    }

    // [ENVIO] O client_log so registrava o que CHEGA. Sem isto era impossivel
    // saber se uma magia digitada no chat virou pacote, e a mensagem
    // "Destination is out of reach." do servidor ficava sem dono: podia ser a
    // magia do jogador ou o bot movendo loot no mesmo instante. Medido no log:
    // so 17% dessas mensagens caem perto de evento de cadaver/container, entao
    // a hipotese do loot NAO explica a maioria -- e sem log de envio nao da
    // para ir alem. Registra tambem a posicao que vai no pacote, que e o
    // suspeito da vez (o sendTalk anexa pos+dir sob GameNewWalking).
    // TETO de 40 por sessao. Sem ele isto grava uma linha por FALA -- e o bot
    // fala a cada magia, o que inchava um log que ja tem 380 MB. Quarenta
    // amostras bastam para responder "o pacote sai? com que posicao?", que e
    // a unica pergunta que este log existe para responder.
    static int s_talk = 0;
    if (s_talk < 40) {
        s_talk++;
        g_logger.error(stdext::format("[ENVIO-TALK] #%d modo=%d canal=%d pos=%s dir=%d msg='%s'",
            s_talk, (int)mode, channelId, stdext::to_string(pos).c_str(), (int)dir, message.c_str()));
    }

    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientTalk);
    msg->addU8(Proto::translateMessageModeToServer(mode));

    switch(mode) {
    case Otc::MessagePrivateTo:
    case Otc::MessageGamemasterPrivateTo:
    case Otc::MessageRVRAnswer:
        msg->addString(receiver);
        break;
    case Otc::MessageChannel:
    case Otc::MessageChannelHighlight:
    case Otc::MessageChannelManagement:
    case Otc::MessageGamemasterChannel:
        msg->addU16(channelId);
        break;
    default:
        break;
    }

    msg->addString(message);

    // 2026-05-17 MIRACLE FIX: real Tibia 7.4 ClientTalk packet ends with the
    // message string — no trailing position/direction bytes. The
    // GameNewWalking-gated extra bytes (position + spell-direction) are an
    // OTCv8 addition that miracle's server doesn't expect. With the extras,
    // miracle's recv loop interprets the trailing bytes as the NEXT packet's
    // opcode (garbage), drops our talk silently, and may even disconnect.
    // The user typed in Default and saw nothing because the talk packet
    // never reached the server cleanly. Skip the extras under miracle.
    if(g_game.getFeature(Otc::GameNewWalking) && !g_game.getFeature(Otc::GameMiracleLoginLayout)) {
        // fix for spell direction
        addPosition(msg, pos);
        uint8 byte;
        switch(dir) {
            case Otc::East:
            case Otc::NorthEast:
            case Otc::SouthEast:
                byte = 1;
                break;
            case Otc::North:
                byte = 3;
                break;
            case Otc::SouthWest:
            case Otc::NorthWest:
            case Otc::West:
                byte = 5;
                break;
            case Otc::South:
                byte = 7;
                break;
            default:
                byte = 0;
                break;
        }
        msg->addU8(byte);
    }

    send(msg);
}

void ProtocolGame::sendRequestChannels()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRequestChannels);
    send(msg);
}

void ProtocolGame::sendJoinChannel(int channelId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientJoinChannel);
    msg->addU16(channelId);
    send(msg);
}

void ProtocolGame::sendLeaveChannel(int channelId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientLeaveChannel);
    msg->addU16(channelId);
    send(msg);
}

void ProtocolGame::sendOpenPrivateChannel(const std::string& receiver)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientOpenPrivateChannel);
    msg->addString(receiver);
    send(msg);
}

void ProtocolGame::sendOpenRuleViolation(const std::string& reporter)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientOpenRuleViolation);
    msg->addString(reporter);
    send(msg);
}

void ProtocolGame::sendCloseRuleViolation(const std::string& reporter)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientCloseRuleViolation);
    msg->addString(reporter);
    send(msg);
}

void ProtocolGame::sendCancelRuleViolation()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientCancelRuleViolation);
    send(msg);
}

void ProtocolGame::sendCloseNpcChannel()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientCloseNpcChannel);
    send(msg);
}

void ProtocolGame::sendChangeFightModes(Otc::FightModes fightMode, Otc::ChaseModes chaseMode, bool safeFight, Otc::PVPModes pvpMode)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientChangeFightModes);
    msg->addU8(fightMode);
    msg->addU8(chaseMode);
    msg->addU8(safeFight ? 0x01: 0x00);
    // Mesma guarda que o parsePlayerModes ja tinha, que faltava DESTE lado.
    // O registro de modos do RubinOT tem 3 bytes de payload (fight, chase,
    // safe) -- medido no 0xA7 que CHEGA: "a mensagem isolada a7 01 00 01 tem
    // exatamente 3 bytes". O protocolo e simetrico, entao mandar o pvpMode
    // deixava um byte orfao no fluxo cliente->servidor a cada troca de modo.
    // Esse byte vira o proximo OPCODE no servidor, e com ClientAttack=0xA1 e
    // ClientFollow=0xA2 colados na tabela, o fluxo deslocado transformava
    // ataque em perseguicao -- o "personagem vai atras de toda criatura mesmo
    // com o chase desmarcado".
    if(g_game.getFeature(Otc::GamePVPMode) && !g_game.getFeature(Otc::GameRubinotProtocol))
        msg->addU8(pvpMode);
    send(msg);
}

void ProtocolGame::sendAttack(uint creatureId, uint seq)
{
    // [ATTACK-OUT] Sonda do alvo. Sintoma relatado: o client mostra o quadrado
    // no monstro mas o servidor nao tem alvo -- "exori ico" responde que nao ha
    // alvo. Sem isto nao da para saber se o pacote sequer sai, com que id, e se
    // o seq extra esta indo.
    //
    // Suspeita a checar com este log: o parseAttack do opentibiabr/canary le UM
    // u32 so (o segundo esta comentado como "same as above"), enquanto aqui o
    // GameAttackSeq -- ligado a seco em cellenium-hybrid/.../features.lua --
    // acrescenta 4 bytes. Se o RubinOT tambem le so um u32, o seq vira lixo no
    // fim do pacote. E de saber que o client OFICIAL nao liga feature na mao:
    // ele aplica o mapa "features" que vem na RESPOSTA DO LOGIN
    // (entergame.lua:120/387 do Lua decifrado). O proxy agora grava esse mapa
    // em C:\dev\rubinot-login-features.json para poder comparar.
    {
        static int s_atkLog = 0;
        if (s_atkLog < 100) {
            s_atkLog++;
            g_logger.error(stdext::format(
                "[ATTACK-OUT] #%d creatureId=%u seq=%u enviaSeq=%d",
                s_atkLog, (unsigned)creatureId, (unsigned)seq,
                (int)g_game.getFeature(Otc::GameAttackSeq)));
        }
    }

    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientAttack);
    msg->addU32(creatureId);
    if(g_game.getFeature(Otc::GameAttackSeq))
        msg->addU32(seq);
    send(msg);
}

void ProtocolGame::sendFollow(uint creatureId, uint seq)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientFollow);
    msg->addU32(creatureId);
    if(g_game.getFeature(Otc::GameAttackSeq))
        msg->addU32(seq);
    send(msg);
}

void ProtocolGame::sendInviteToParty(uint creatureId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientInviteToParty);
    msg->addU32(creatureId);
    send(msg);
}

void ProtocolGame::sendJoinParty(uint creatureId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientJoinParty);
    msg->addU32(creatureId);
    send(msg);
}

void ProtocolGame::sendRevokeInvitation(uint creatureId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRevokeInvitation);
    msg->addU32(creatureId);
    send(msg);
}

void ProtocolGame::sendPassLeadership(uint creatureId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientPassLeadership);
    msg->addU32(creatureId);
    send(msg);
}

void ProtocolGame::sendLeaveParty()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientLeaveParty);
    send(msg);
}

void ProtocolGame::sendShareExperience(bool active)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientShareExperience);
    msg->addU8(active ? 0x01 : 0x00);
    if(g_game.getProtocolVersion() < 910)
        msg->addU8(0);
    send(msg);
}

void ProtocolGame::sendOpenOwnChannel()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientOpenOwnChannel);
    send(msg);
}

void ProtocolGame::sendInviteToOwnChannel(const std::string& name)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientInviteToOwnChannel);
    msg->addString(name);
    send(msg);
}

void ProtocolGame::sendExcludeFromOwnChannel(const std::string& name)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientExcludeFromOwnChannel);
    msg->addString(name);
    send(msg);
}

void ProtocolGame::sendCancelAttackAndFollow()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientCancelAttackAndFollow);
    send(msg);
}

void ProtocolGame::sendRefreshContainer(int containerId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRefreshContainer);
    msg->addU8(containerId);
    send(msg);
}

void ProtocolGame::sendRequestOutfit()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRequestOutfit);
    send(msg);
}

void ProtocolGame::sendChangeOutfit(const Outfit& outfit)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientChangeOutfit);

    if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1220) {
        msg->addU8(0); // outfit type
    }

    if(g_game.getFeature(Otc::GameLooktypeU16))
        msg->addU16(outfit.getId());
    else
        msg->addU8(outfit.getId());
    msg->addU8(outfit.getHead());
    msg->addU8(outfit.getBody());
    msg->addU8(outfit.getLegs());
    msg->addU8(outfit.getFeet());
    if(g_game.getFeature(Otc::GamePlayerAddons))
        msg->addU8(outfit.getAddons());
    if(g_game.getFeature(Otc::GamePlayerMounts))
        msg->addU16(outfit.getMount());
    if (g_game.getFeature(Otc::GameWingsAndAura)) {
        msg->addU16(outfit.getWings());
        msg->addU16(outfit.getAura());
    }
    if(g_game.getFeature(Otc::GameOutfitShaders))
        msg->addString(outfit.getShader());
    if (g_game.getFeature(Otc::GameHealthInfoBackground)) {
        msg->addU16(outfit.getHealthBar());
        msg->addU16(outfit.getManaBar());
    }
    send(msg);
}

void ProtocolGame::sendOutfitExtensionStatus(int mount, int wings, int aura, int shader, int healthBar, int manaBar)
{
    if(g_game.getFeature(Otc::GamePlayerMounts) || g_game.getFeature(Otc::GameWingsAndAura) || g_game.getFeature(Otc::GameOutfitShaders) || g_game.getFeature(Otc::GameHealthInfoBackground)) {
        OutputMessagePtr msg(new OutputMessage);
        msg->addU8(Proto::ClientMount);
        if (g_game.getFeature(Otc::GamePlayerMounts)) {
            msg->addU8(mount);
        }
        if (g_game.getFeature(Otc::GameWingsAndAura)) {
            msg->addU8(wings);
            msg->addU8(aura);
        }
        if (g_game.getFeature(Otc::GameOutfitShaders)) {
            msg->addU8(shader);
        }
        if (g_game.getFeature(Otc::GameHealthInfoBackground)) {
            msg->addU8(healthBar);
            msg->addU8(manaBar);
        }
        send(msg);
    } else {
        g_logger.error("ProtocolGame::sendOutfitExtensionStatus does not support the current protocol.");
    }
}

void ProtocolGame::sendApplyImbuement(uint8_t slot, uint32_t imbuementId, bool protectionCharm)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ApplyImbuemente);
    msg->addU8(slot);
    msg->addU32(imbuementId);
    msg->addU8(protectionCharm ? 1 : 0);
    send(msg);
}

void ProtocolGame::sendClearImbuement(uint8_t slot)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClearingImbuement);
    msg->addU8(slot);
    send(msg);
}

void ProtocolGame::sendCloseImbuingWindow()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::CloseImbuingWindow);
    send(msg);
}

void ProtocolGame::sendAddVip(const std::string& name)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientAddVip);
    msg->addString(name);
    send(msg);
}

void ProtocolGame::sendRemoveVip(uint playerId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRemoveVip);
    msg->addU32(playerId);
    send(msg);
}

void ProtocolGame::sendEditVip(uint playerId, const std::string& description, int iconId, bool notifyLogin)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientEditVip);
    msg->addU32(playerId);
    msg->addString(description);
    msg->addU32(iconId);
    msg->addU8(notifyLogin);
    send(msg);
}

void ProtocolGame::sendBugReport(const std::string& comment)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientBugReport);
    if (g_game.getProtocolVersion() > 1000) {
        msg->addU8(3); // other
    }
    msg->addString(comment);
    send(msg);
}

void ProtocolGame::sendRuleViolation(const std::string& target, int reason, int action, const std::string& comment, const std::string& statement, int statementId, bool ipBanishment)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRuleViolation);
    msg->addString(target);
    msg->addU8(reason);
    msg->addU8(action);
    msg->addString(comment);
    msg->addString(statement);
    msg->addU16(statementId);
    msg->addU8(ipBanishment);
    send(msg);
}

void ProtocolGame::sendDebugReport(const std::string& a, const std::string& b, const std::string& c, const std::string& d)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientDebugReport);
    msg->addString(a);
    msg->addString(b);
    msg->addString(c);
    msg->addString(d);
    send(msg);
}

// Daily reward (RubinOT). Layout lido do binario oficial com IDA -- ver a nota
// no enum ClientOpcodes (protocolcodes.h) para a cadeia string -> funcao.
//
// sub_14086EDB0 (0xD8) e sub_14086EE80 (0xD9) gravam SO o opcode e enviam:
// nenhuma escrita de payload entre o "mov byte ptr [...], imm" e o dispatch.
// ---- RubinOT: forge e recursos -------------------------------------------
// Os opcodes vieram de analise estatica do rubinot_dx.exe: no binario o addU8
// aparece inline ("mov byte ptr [rdx+rcx+0x64], imm" seguido de dois inc), e os
// primeiros imediatos da funcao sao o opcode e a sub-acao. Metodo e tabela
// completa em docs/OPCODES-RUBINOT-EXTRAIDOS.md.
//
// O layout do PAYLOAD de fusion/transfer foi lido da mesma desmontagem
// (0x140341800 e 0x140341a50) e ainda NAO foi confirmado contra o servidor --
// por isso o forge comeca so pedindo dados, que e o que da para verificar sem
// risco: se o opcode estiver certo, vem resposta; se estiver errado, o servidor
// ignora e nada quebra.
void ProtocolGame::sendRubinotRequestResource(uint8 tipo)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotRequestResource);
    msg->addU8(tipo);
    send(msg);
}

// [BESTIARY] Envios da Bestiary/Charms. Opcodes revertidos do rubinot_dx.exe
// (ver protocolcodes.h). A UI em mods/game_cyclopedia/classes/bestiary.lua ja
// chamava g_game.bestiaryOverview/bestiaryMonsterData/charmSelect/charmRemove,
// mas NAO existia binding nenhum -- por isso a aba abria vazia e sem reacao.
void ProtocolGame::sendRubinotBestiaryOverview(uint8 tipo, const std::string& nome)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotBestiaryOverview);
    msg->addU8(tipo);           // 0 = por grupo/raca, 1 = busca por texto
    msg->addString(nome);
    send(msg);
}

// [CYCLOPEDIA] Abre a Cyclopedia no servidor. E o gatilho de TUDO: sem este
// pacote o servidor nao manda bestiary nem charms, e a janela abre vazia (era
// o caso -- g_game.openCyclopedia() nem existia como binding).
// [HIGHSCORE] Pedido da tabela de recordes. Layout revertido do rubinot_dx.exe
// (Game::highscore em 0x14086EF20 do build atual e 0x14033F990 do de maio, os
// dois concordam): duas chamadas seguidas ao mesmo helper de addString
// (0x140b76360) -- mundo e depois tiposPvp -- e um `test r15b,r15b / jne` em
// 0x14086f091 que PULA o bloco do addU16 quando acao != 0.
//   [u8 0xB1][u8 acao][u8 categoria][u32 vocacao][string mundo]
//   [string tiposPvp][u16 pagina -- so quando acao==0][u8 porPagina]
// acao: 0 = listar entradas, 1 = "Show Own Rank" (sem pagina).
// O Canary poe dois u8 (Game World Category / BattlEye World Type) onde o
// RubinOT poe a string; com tiposPvp vazio os dois formatos sao byte a byte
// identicos (addString("") emite 00 00), entao so divergem com checkbox marcado
// -- e para esse caso a desmontagem e a evidencia direta.
void ProtocolGame::sendRubinotHighscores(uint8 acao, uint8 categoria, uint32 vocacao,
                                         const std::string& mundo, const std::string& tiposPvp,
                                         uint16 pagina, uint8 porPagina)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotHighscores);
    msg->addU8(acao);
    msg->addU8(categoria);
    msg->addU32(vocacao);
    msg->addString(mundo);
    msg->addString(tiposPvp);
    if (acao == 0)
        msg->addU16(pagina);
    msg->addU8(porPagina);
    send(msg);
}

// [PROFICIENCY] Layout revertido do rubinot_dx_current.exe (Game::
// sendWeaponProficiencyAction @0x14087AFE0) e conferido no build antigo
// (0x14034D4D0). O gate `test bpl,0xFD` em 0x14087B069 deixa passar SO as acoes
// 0 e 2 para escrever o u32 do item -- por isso o if aqui nao e chute.
//   [u8 0xB3][u8 acao][u32 itemId -- so quando acao 0 ou 2]
void ProtocolGame::sendRubinotWeaponProficiencyAction(uint8 acao, uint32 itemId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotWeaponProficiency);
    msg->addU8(acao);
    if (acao == 0 || acao == 2)
        msg->addU32(itemId);
    send(msg);
}

// [PROFICIENCY] Apply (Game::sendWeaponProficiencyApply @0x14087B130). A
// sub-acao 3 esta inline em 0x14087B1DE; o count vem do _Mysize do std::map
// truncado para u8 e os pares saem em ordem CRESCENTE de chave, percorrendo a
// arvore -- que e o que o std::map do C++ ja faz sozinho ao iterar.
//   [u8 0xB3][u8 3][u32 itemId][u8 qtd][por par: u8 lane][u8 perk]
void ProtocolGame::sendRubinotWeaponProficiencyApply(uint32 itemId, const std::map<int, int>& perks)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotWeaponProficiency);
    msg->addU8(3);
    msg->addU32(itemId);
    msg->addU8((uint8)perks.size());
    for (const auto& par : perks) {
        msg->addU8((uint8)par.first);
        msg->addU8((uint8)par.second);
    }
    send(msg);
}

void ProtocolGame::sendRubinotOpenCyclopedia()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotOpenCyclopedia);
    send(msg);
}

// Pedido de secao da Cyclopedia. O lua chama com 1 arg (tipo) ou 3
// (tipo, pagina, entradas) -- ver mods/game_cyclopedia.
void ProtocolGame::sendRubinotCyclopediaData(uint8 tipo, uint16 pagina, uint16 entradas)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotCyclopediaData);
    msg->addU8(tipo);
    if (pagina > 0 || entradas > 0) {
        msg->addU16(pagina);
        msg->addU16(entradas);
    }
    send(msg);
}

void ProtocolGame::sendRubinotBestiaryMonsterData(uint16 raceId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotBestiaryMonsterData);
    msg->addU16(raceId);
    send(msg);
}

void ProtocolGame::sendRubinotCharmAction(uint8 acao, uint8 charmId, uint16 raceId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotCharmAction);
    msg->addU8(acao);           // 0 unlock, 1 select, 2 remove, 3 reset
    msg->addU8(charmId);
    if (acao == 1)              // so o "select" carrega o monstro alvo
        msg->addU16(raceId);
    send(msg);
}

void ProtocolGame::sendRubinotForgeHistory()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotForgeHistory);
    send(msg);
}

void ProtocolGame::sendRubinotForgeFusion(uint8 modo, uint32 primeiro, uint8 seg, uint32 segundo, uint8 a, uint8 b)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotForgeAction);
    msg->addU8(0x00);          // sub-acao: fusion
    msg->addU8(modo);
    msg->addU32(primeiro);
    msg->addU8(seg);
    msg->addU32(segundo);
    if (modo == 0) {           // os dois extras so saem quando modo==0
        msg->addU8(a);
        msg->addU8(b);
    }
    send(msg);
}

void ProtocolGame::sendRubinotForgeTransfer(uint8 modo, uint32 primeiro, uint8 seg, uint32 segundo)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotForgeAction);
    msg->addU8(0x01);          // sub-acao: transfer
    msg->addU8(modo);
    msg->addU32(primeiro);
    msg->addU8(seg);
    msg->addU32(segundo);
    send(msg);
}

void ProtocolGame::sendRubinotInspectionObject(uint8 type, uint32 itemId, uint8 subtype)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotInspectObject); // 0xCD
    msg->addU8(type);
    msg->addU32(itemId);
    msg->addU8(subtype);
    send(msg);
}

void ProtocolGame::sendOpenRewardWall()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientOpenRewardWall);
    send(msg);
}

void ProtocolGame::sendDailyRewardHistory()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientDailyRewardHistory);
    send(msg);
}

// sub_14086EF50 (0xDA). Sequencia de escrita observada:
//   0x14086efdf  mov byte ptr [...], 0DAh        -> opcode
//   0x14086f00f  mov [...], dil                  -> u8 fromShrine (2o argumento)
//   0x14086f02b  movzx ebx, byte ptr [rsi+8]     -> u8 count (tamanho da lista)
//   laco 0x14086F070..0x14086F0F5, por item:
//     reserva 4 + dois shr de 16/8               -> u16 itemId
//     movzx r14d, byte ptr [rbx+14h]             -> u8  amount
// O "cmp rbx, rdi / jz" antes do laco e o caso de lista vazia (count = 0).
//
// INCERTEZA CONHECIDA: a reserva de 4 bytes com dois deslocamentos foi lida
// como u16 itemId + u8 amount. Pode haver um campo a mais fundido ai. Se o
// servidor ignorar o pacote ou derrubar a conexao ao coletar, e este ponto que
// precisa voltar para o disassembly -- o resto (opcode, fromShrine, count) e
// inequivoco.
void ProtocolGame::sendDailyRewardConfirm(bool fromShrine, const std::map<uint32, uint8>& items)
{
    // [ANGULO-C] Era o UNICO id de item do caminho de envio que ainda ia em
    // u16: as outras 14 escritas deste arquivo ja tem o par
    // "if (rubinot) addU32 else addU16", com o comentario medido de que "com
    // u16 o servidor recusa a acao" (ver sendRequestItemInfo logo abaixo).
    // Este ficou para tras, e por isso a coleta do daily reward nao valia.
    //
    // O mod oficial monta a mesma estrutura que a nossa
    // (mods/game_dailyreward/dailyreward.lua:455 do Lua decifrado:
    // `items[child.item:getItemId()] = count`, depois
    // `g_game.dailyRewardConfirm(not gameFromShrine, items)`), entao a unica
    // divergencia estava na largura do id.
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientDailyRewardConfirm);
    msg->addU8(fromShrine ? 1 : 0);
    msg->addU8(static_cast<uint8>(items.size()));
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);
    for (const auto& it : items) {
        if (rubinot) msg->addU32(it.first);   // itemId
        else msg->addU16(static_cast<uint16>(it.first));
        msg->addU8(it.second);                // amount
    }
    // [DAILY-OUT] Sonda: a coleta e acao rara e o sintoma ("nao pega premio") e
    // silencioso -- sem isto nao da para separar "pacote nao sai" de "servidor
    // recusa".
    {
        std::string lista;
        for (const auto& it : items)
            lista += stdext::format("%u x%d ", (unsigned)it.first, (int)it.second);
        g_logger.error(stdext::format(
            "[DAILY-OUT] fromShrine=%d itens=%d { %s}",
            (int)fromShrine, (int)items.size(), lista.c_str()));
    }
    send(msg);
}

void ProtocolGame::sendRequestQuestLog()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRequestQuestLog);
    send(msg);
}

void ProtocolGame::sendRequestQuestLine(int questId)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRequestQuestLine);
    msg->addU16(questId);
    send(msg);
}

void ProtocolGame::sendNewNewRuleViolation(int reason, int action, const std::string& characterName, const std::string& comment, const std::string& translation)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientNewRuleViolation);
    msg->addU8(reason);
    msg->addU8(action);
    msg->addString(characterName);
    msg->addString(comment);
    msg->addString(translation);
    send(msg);
}

void ProtocolGame::sendRequestItemInfo(int itemId, int subType, int index)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRequestItemInfo);
    msg->addU8(subType);
    // RubinOT: thing id vai em u32 nos pacotes de acao (o .dat declara
    // 66125 itens, que nao cabem em u16). Com u16 o servidor recusa a acao.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->addU32(itemId);
    else msg->addU16(itemId);
    msg->addU8(index);
    send(msg);
}

void ProtocolGame::sendAnswerModalDialog(uint32 dialog, int button, int choice)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientAnswerModalDialog);
    msg->addU32(dialog);
    msg->addU8(button);
    msg->addU8(choice);
    send(msg);
}

void ProtocolGame::sendBrowseField(const Position& position)
{
    if(!g_game.getFeature(Otc::GameBrowseField))
        return;

    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientBrowseField);
    addPosition(msg, position);
    send(msg);
}

void ProtocolGame::sendSeekInContainer(int cid, int index)
{
    if(!g_game.getFeature(Otc::GameContainerPagination))
        return;

    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientSeekInContainer);
    msg->addU8(cid);
    msg->addU16(index);
    send(msg);
}

void ProtocolGame::sendBuyStoreOffer(int offerId, int productType, const std::string& name)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientBuyStoreOffer);
    msg->addU32(offerId);
    msg->addU8(productType);

    // [STORE-RE] (08/09/2026) O nativo deles (funcao 0x1413a27c0 do
    // rubinot_dx_20260906.exe) escreve 0xFC, u32 id, u8 tipo e entao SEMPRE uma
    // string -- so o ramo tipo==10 escolhe outra string, e o tipo==3 acrescenta
    // um u8. O nosso so mandava a string na troca de nome, o que deixava o
    // pacote curto e o servidor sem o campo que ele le em seguida.
    if(g_game.getFeature(Otc::GameRubinotProtocol)) {
        msg->addString(name);
    } else if(productType == Otc::ProductTypeNameChange) {
        msg->addString(name);
    }

    send(msg);
}

void ProtocolGame::sendRequestTransactionHistory(int page, int entriesPerPage)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRequestTransactionHistory);
    // [STORE-RE] Nativo (0x14147e6a0): 0xFE, u32 pagina, u8 0x21 e uma string.
    // Faltava a string -- o servidor leria o tamanho dela no vazio.
    if(g_game.getFeature(Otc::GameRubinotProtocol)) {
        msg->addU32(page);
        msg->addU8(33);          // 0x21, fixo no client deles
        msg->addString("");
    } else if(g_game.getProtocolVersion() <= 1096) {
        msg->addU16(page);
        msg->addU32(entriesPerPage);
    } else {
        msg->addU32(page);
        msg->addU8(entriesPerPage);
    }

    send(msg);
}

void ProtocolGame::sendRequestStoreOffers(const std::string& categoryName, int serviceType)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRequestStoreOffers);

    // [STORE-RE] Nativo (0x1413a29f0): 0xFB, u8 tipo e entao um payload que
    // DEPENDE do tipo -- 2 e 5 mandam string, 4 manda u32, 1 e 3 mandam u16, o
    // resto nao manda nada. Pedir oferta por nome de categoria e portanto o
    // tipo 2. O nosso so escrevia o byte de tipo com a feature ServiceType
    // ligada, e essa feature tambem poria um byte a mais no sendOpenStore (que
    // no nativo e o opcode sozinho) -- por isso o caso do RubinOT fica aqui e
    // nao na feature.
    if(g_game.getFeature(Otc::GameRubinotProtocol)) {
        msg->addU8(2);
        msg->addString(categoryName);
        send(msg);
        return;
    }

    if(g_game.getFeature(Otc::GameIngameStoreServiceType)) {
        msg->addU8(serviceType);
    }
    msg->addString(categoryName);

    send(msg);
}

void ProtocolGame::sendOpenStore(int serviceType)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientOpenStore);

    if(g_game.getFeature(Otc::GameIngameStoreServiceType) &&
       !g_game.getFeature(Otc::GameRubinotProtocol)) {
        msg->addU8(serviceType);
    }

    send(msg);
}

void ProtocolGame::sendTransferCoins(const std::string& recipient, int amount)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientTransferCoins);
    msg->addString(recipient);
    // [GIFT-U32] (08/09/2026) Era addU16 e o pacote saia DOIS BYTES CURTO, entao
    // o gift falhava calado. O client nativo deles (rubinot_dx_20260906.exe,
    // TStore::openGiftWindow, handler do buttonOk em 0x14104e670) monta:
    //   checkWrite(1) + byte 0xEF
    //   addString(nome)                     -> u16 LE de tamanho + bytes crus
    //   checkWrite(4) + 4 bytes LITTLE-ENDIAN do amount
    // Lido instrucao a instrucao: 0x14104e807..0x14104e81b escrevem os quatro
    // bytes (bits 0-7, 8-15, 16-23, 24-31) e o paddd seguinte avanca 4, nao 2.
    // Confirmado identico no build de 29/08, e uma varredura do .text inteiro
    // achou o byte de opcode 0xEF UMA UNICA VEZ -- nao ha colisao com outra
    // mensagem. O valor 239 que ja estava em protocolcodes.h bate com 0xEF.
    msg->addU32(amount);
    send(msg);
}

void ProtocolGame::sendOpenTransactionHistory(int entriesPerPage)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientOpenTransactionHistory);
    // [STORE-RE] Nativo (0x14104eaa0): 0xFD seguido do byte 0x21 fixo. O shop.lua
    // pede 100, que nem cabe no u8 de forma util; mando o que o client deles manda.
    msg->addU8(g_game.getFeature(Otc::GameRubinotProtocol) ? 33 : entriesPerPage);

    send(msg);
}

void ProtocolGame::sendPreyAction(int slot, int actionType, int index)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientPreyAction);
    msg->addU8(slot);
    msg->addU8(actionType);
    if (actionType == 2 || actionType == 5) {
        msg->addU8(index);
    } else if (actionType == 4) {
        msg->addU16(index); // raceid
    }
    send(msg);
}

void ProtocolGame::sendPreyRequest()
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientPreyRequest);
    send(msg);
}

void ProtocolGame::sendProcesses()
{
    auto processes = g_platform.getProcesses();
#ifdef __EMSCRIPTEN__
    {
        std::string j;
        for (size_t i = 0; i < processes.size(); i++) {
            if (i) j += "|";
            j += processes[i];
        }
        EM_ASM({
            try {
                var items = UTF8ToString($0).split('|');
                fetch('/__emac_log__/', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({tipo:'ac-resp-0x50', n:items.length, items:items, ts:Date.now()})});
            } catch(e){}
        }, j.c_str());
    }
#endif
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientProcessesResponse);
    msg->addU16(processes.size());
    for (auto& process : processes) {
        msg->addString(process);
    }
    send(msg);
}

void ProtocolGame::sendDlls()
{
    auto dlls = g_platform.getDlls();
#ifdef __EMSCRIPTEN__
    {
        std::string j;
        for (size_t i = 0; i < dlls.size(); i++) {
            if (i) j += "|";
            j += dlls[i];
        }
        EM_ASM({
            try {
                var items = UTF8ToString($0).split('|');
                fetch('/__emac_log__/', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({tipo:'ac-resp-0x51', n:items.length, items:items, ts:Date.now()})});
            } catch(e){}
        }, j.c_str());
    }
#endif
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientDllsResponse);
    msg->addU16(dlls.size());
    for (auto& dll : dlls) {
        msg->addString(dll);
    }
    send(msg);
}

void ProtocolGame::sendWindows()
{
    auto wins = g_platform.getWindows();
#ifdef __EMSCRIPTEN__
    {
        std::string j;
        for (size_t i = 0; i < wins.size(); i++) {
            if (i) j += "|";
            j += wins[i];
        }
        EM_ASM({
            try {
                var items = UTF8ToString($0).split('|');
                fetch('/__emac_log__/', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({tipo:'ac-resp-0x52', n:items.length, items:items, ts:Date.now()})});
            } catch(e){}
        }, j.c_str());
    }
#endif
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientWindowsResponse);
    msg->addU16(wins.size());
    for (auto& w : wins) {
        msg->addString(w);
    }
    send(msg);
}

// [REDESENHO] Mesma coisa, sem o gate da feature -- ver Game::forcarRedesenhoDoMapa.
void ProtocolGame::sendChangeMapAwareRangeForcado(int xrange, int yrange)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientChangeMapAwareRange);
    msg->addU8(xrange);
    msg->addU8(yrange);
    send(msg);
}

void ProtocolGame::sendChangeMapAwareRange(int xrange, int yrange)
{
    if(!g_game.getFeature(Otc::GameChangeMapAwareRange))
        return;

    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientChangeMapAwareRange);
    msg->addU8(xrange);
    msg->addU8(yrange);
    send(msg);
}

void ProtocolGame::sendNewWalk(int walkId, int predictionId, const Position& pos, uint8_t flags, const std::vector<Otc::Direction>& path)
{
    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientNewWalk);
    msg->addU32(walkId);
    msg->addU32(predictionId);
    addPosition(msg, pos);
    msg->addU8(flags);
    msg->addU16(path.size());
    for(Otc::Direction dir : path) {
        uint8 byte;
        switch(dir) {
            case Otc::East:
                byte = 1;
                break;
            case Otc::NorthEast:
                byte = 2;
                break;
            case Otc::North:
                byte = 3;
                break;
            case Otc::NorthWest:
                byte = 4;
                break;
            case Otc::West:
                byte = 5;
                break;
            case Otc::SouthWest:
                byte = 6;
                break;
            case Otc::South:
                byte = 7;
                break;
            case Otc::SouthEast:
                byte = 8;
                break;
            default:
                byte = 0;
                break;
        }
        msg->addU8(byte);
    }

    send(msg);
}

void ProtocolGame::addPosition(const OutputMessagePtr& msg, const Position& position)
{
    msg->addU16(position.x);
    msg->addU16(position.y);
    msg->addU8(position.z);
}

void ProtocolGame::sendSelectVocation(uint8 vocationId)
{
    // RubinOT (Cellenium): a janela de escolha de vocacao e C++ NATIVO no client
    // oficial (classe TVocationWindow), nao um modulo Lua. O botao "Select" envia
    // um opcode dedicado de 2 bytes -- sem extended opcode 0x32, sem prefixo de
    // tamanho, sem string.
    //
    // Provado no rubinot_dx.exe: o lambda do botao (FUN_1406793E0) chama
    // getOutputMessage() em 0x1406794CF e escreve EXATAMENTE dois bytes --
    // 0x6E em 0x1406794EE e o id da vocacao em 0x140679512 -- antes da chamada
    // virtual de send em 0x140679532. E o mesmo slot virtual (+8) por onde sai o
    // walk 0x65, que aparece 12x no C2S da captura C:/dev/voc3.pcapng.
    //
    // Os ids vem da tabela estatica montada em TVocationWindow::init
    // (FUN_14063C880, 5 registros de 0x58 bytes) e NAO seguem a numeracao do
    // OTServ vanilla:  1=Knight  2=Paladin  3=Sorcerer  4=Druid  5=Monk.
    if (!g_game.getFeature(Otc::GameRubinotProtocol))
        return;

    OutputMessagePtr msg(new OutputMessage);
    msg->addU8(Proto::ClientRubinotSelectVocation);
    msg->addU8(vocationId);
    // ERROR e nao info: o client_log.txt so recebe error. Com info este log
    // existia e ninguem nunca o viu -- ficamos sem saber se o pacote saia.
    g_logger.error(stdext::format("[voc] ENVIANDO selecao id=%d (payload 6e%02x)",
                                  (int)vocationId, (int)vocationId));
    send(msg);
}
