/*
 * Copyright (c) 2010-2017 OTClient <https://github.com/edubart/otclient>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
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

#include <framework/core/application.h>

#include "protocolgame.h"
extern void sdLoginMarco(const char* nome, int extra);
#include "game.h"
#include "player.h"
#include "item.h"
#include "localplayer.h"

void ProtocolGame::login(const std::string& accountName, const std::string& accountPassword, const std::string& host, uint16 port, const std::string& characterName, const std::string& authenticatorToken, const std::string& sessionKey, const std::string& worldName)
{
    m_accountName = accountName;
    m_accountPassword = accountPassword;
    m_authenticatorToken = authenticatorToken;
    m_sessionKey = sessionKey;
    m_characterName = characterName;
    m_worldName = worldName;

    // So para a pagina de status do proxy local saber quem esta em cada porta.
    // Tem que ser ANTES do connect(): e o connect que monta a URL do WebSocket.
    // [GRID-CONTA] Passa tambem a conta do jogo: sem isto a coluna "Conta" da
    // grid so consegue mostrar o e-mail do login Google, igual em todas as
    // linhas de quem joga varias contas no mesmo navegador.
    Connection::setWsMeta(characterName, worldName, accountName);

    connect(host, port);
}

void ProtocolGame::onConnect()
{
    sdLoginMarco("socket conectado (onConnect)", -1);
    g_logger.info(stdext::format("[ProtocolGame::onConnect] FIRED for account='%s' character='%s'",
                                  m_accountName.c_str(), m_characterName.c_str()));

    // RubinOT/Cellenium: the RubinOT protocol features can be off here due to
    // feature-init ordering (the client version sometimes stays at the otcv8
    // default). Force them on for this build so onConnect always takes the
    // challenge-handshake + sendRubinotLoginPacket path.
    if(g_app.getName() == "Cellenium") {
        g_game.enableFeature(Otc::GameRubinotProtocol);
        g_game.enableFeature(Otc::GameSendWorldName);
        g_game.enableFeature(Otc::GameChallengeOnLogin);
        g_game.enableFeature(Otc::GameProtocolChecksum);
        // FAIXA PRETA NAS BORDAS DO MAPA: o RubinOT NAO honra
        // ClientChangeMapAwareRange -- o servidor manda sempre 18x14 (aware
        // range fixo, map.cpp:resetAwareRange). Mas a feature vem LIGADA pelo
        // default da versao 1520, entao gameinterface.lua usa zoom 15 (=21x15
        // visiveis) sobre um range de so 18x14 -> as colunas/linhas alem do que
        // o servidor manda ficam PRETAS. Desligar a feature aciona o fallback
        // que o proprio gameinterface.lua ja tem: zoom 11 (=15x11, cabe inteiro
        // no 18x14) + setLimitVisibleRange(true) -> sem preto. Tambem para de
        // enviar o ClientChangeMapAwareRange inutil (protocolgamesend.cpp:1509).
        // Nao afeta o parse de mapa (nao usa a feature) nem o GameNewWalking.
        g_game.disableFeature(Otc::GameChangeMapAwareRange);
        // [STORE] (08/09/2026) A Store do RubinOT (onde se manda "gift" de
        // Rubini Coins) so aparece com esta feature ligada: shop.lua:105 gateia
        // o g_game.openStore(0) nela, e o modulo game_shop ja e carregado
        // (game_interface/interface.otmod:35).
        //
        // Ligar aqui e SEGURO para o parse do login: o ramo RubinOT do
        // parseLogin (protocolgameparse.cpp:2371) le a URL da store + o u16 do
        // pacote de coins INCONDICIONALMENTE e da return ANTES do bloco
        // generico que testa esta feature (linha 2393). O outro uso da feature
        // no parse (linha 2320) esta dentro do ramo Miracle, e as flags Miracle
        // sao desligadas a forca no topo de todo parseMessage para o Cellenium.
        // Nao ha, portanto, leitura dupla nem desalinhamento.
        //
        // GameIngameStoreServiceType fica DESLIGADA de proposito: o
        // sendOpenStore nativo deles (0x14147e8c0 no rubinot_dx_20260906.exe)
        // escreve o byte 0xFA e MAIS NADA -- o paddd seguinte avanca 1. Com a
        // ServiceType ligada o nosso sendOpenStore poria um byte a mais.
        g_game.enableFeature(Otc::GameIngameStore);
    }
    g_logger.info(stdext::format("[onConnect] ver=%d rubinot=%d worldName=%d challenge=%d checksum=%d",
        g_game.getClientVersion(),
        (int)g_game.getFeature(Otc::GameRubinotProtocol),
        (int)g_game.getFeature(Otc::GameSendWorldName),
        (int)g_game.getFeature(Otc::GameChallengeOnLogin),
        (int)g_game.getFeature(Otc::GameProtocolChecksum)));

    m_firstRecv = true;
    Protocol::onConnect();

    m_localPlayer = g_game.getLocalPlayer();

    if (g_game.getFeature(Otc::GameSendWorldName)) {
        g_logger.info("[ProtocolGame::onConnect] calling sendWorldName");
        sendWorldName();
    }

    if (g_game.getFeature(Otc::GamePacketSizeU32))
        enableBigPackets();

    if(g_game.getFeature(Otc::GameProtocolChecksum))
        enableChecksum();

    // RubinOT (Cellenium) custom framing must be active before the first recv()
    // so the server's challenge packet is deframed with the correct header.
    if(g_game.getFeature(Otc::GameRubinotProtocol))
        enableRubinotProtocol();

    if(!g_game.getFeature(Otc::GameChallengeOnLogin)) {
        g_logger.info("[ProtocolGame::onConnect] calling sendLoginPacket(0,0)");
        sendLoginPacket(0, 0);
    } else {
        g_logger.info("[ProtocolGame::onConnect] waiting for challenge (GameChallengeOnLogin enabled)");
    }

    recv();
}

void ProtocolGame::onRecv(const InputMessagePtr& inputMessage)
{
    m_recivedPackeds += 1;
    m_recivedPackedsSize += inputMessage->getMessageSize();
    if (m_recivedPackeds <= 4) {
        const std::string n = stdext::format("onRecv #%d", (int)m_recivedPackeds);
        sdLoginMarco(n.c_str(), (int)inputMessage->getMessageSize());
    }
    if(m_firstRecv) {
        m_firstRecv = false;

        if(g_game.getFeature(Otc::GameMessageSizeCheck)) {
            int size = g_game.getFeature(Otc::GamePacketSizeU32) ? inputMessage->getU32() : inputMessage->getU16();
            if(size != inputMessage->getUnreadSize()) {
                g_logger.traceError("invalid message size");
                return;
            }
        }
    }

    parseMessage(inputMessage);
    recv();
}

void ProtocolGame::onError(const boost::system::error_code& error)
{
    g_game.processConnectionError(error);
    disconnect();
}
