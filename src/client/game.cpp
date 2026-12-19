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

#include "game.h"
#include <framework/stdext/time.h>
#include <set>
#include <string>
void sdLoginMarco(const char* nome, int extra);
void sdLoginReinicia();
#include "localplayer.h"
#include "map.h"
#include "statedecoder.h"
#include "statebridge.h"
#include "tile.h"
#include "creature.h"
#include "container.h"
#include "statictext.h"
#include <framework/core/eventdispatcher.h>
#include <framework/ui/uimanager.h>
#include <framework/core/application.h>
#include "luavaluecasts_client.h"
#include "protocolgame.h"
#include "protocolcodes.h"

#include <framework/util/extras.h>
#include <framework/graphics/graph.h>
#include <framework/net/packet_player.h>
#include <framework/net/packet_recorder.h>

Game g_game;

Game::Game()
{
    m_protocolVersion = 0;
    m_clientCustomOs = -1;
    m_clientVersion = 0;
    m_online = false;
    m_denyBotCall = false;
    m_dead = false;
    m_serverBeat = 50;
    m_seq = 0;
    m_ping = -1;
    m_pingDelay = 300000; // v175: native sends every 3-18min idle; was 1000 (1s)
    m_newPingDelay = 250;
    m_canReportBugs = false;
    m_fightMode = Otc::FightBalanced;
    m_chaseMode = Otc::DontChase;
    m_pvpMode = Otc::WhiteDove;
    m_safeFight = true;
}

void Game::init()
{
    resetGameStates();
}

void Game::terminate()
{
    resetGameStates();
    m_protocolGame = nullptr;
}

void Game::resetGameStates()
{
    m_online = false;
    m_denyBotCall = false;
    m_dead = false;
    m_serverBeat = 50;
    m_seq = 0;
    m_ping = -1;
    m_canReportBugs = false;
    m_fightMode = Otc::FightBalanced;
    m_chaseMode = Otc::DontChase;
    m_pvpMode = Otc::WhiteDove;
    m_safeFight = true;
    m_followingCreature = nullptr;
    m_attackingCreature = nullptr;
    m_localPlayer = nullptr;
    m_pingSent = 0;
    m_pingReceived = 0;
    m_walkId = 0;
    m_walkPrediction = 0;
    m_coins = 0;
    m_transferableCoins = 0;
    m_newPingIds.clear();
    m_unjustifiedPoints = UnjustifiedPoints();

    for(auto& it : m_containers) {
        const ContainerPtr& container = it.second;
        if(container)
            container->onClose();
    }

    if(m_pingEvent) {
        m_pingEvent->cancel();
        m_pingEvent = nullptr;
    }

    if (m_newPingEvent) {
        m_newPingEvent->cancel();
        m_newPingEvent = nullptr;
    }

    if(m_checkConnectionEvent) {
        m_checkConnectionEvent->cancel();
        m_checkConnectionEvent = nullptr;
    }

    if(m_rubinotExtOpKeepAlive) {
        m_rubinotExtOpKeepAlive->cancel();
        m_rubinotExtOpKeepAlive = nullptr;
    }
    if(m_rubinotExtOpHeartbeat) {
        m_rubinotExtOpHeartbeat->cancel();
        m_rubinotExtOpHeartbeat = nullptr;
    }
    if(m_rubinotBRSendHB) {
        m_rubinotBRSendHB->cancel();
        m_rubinotBRSendHB = nullptr;
    }

    m_containers.clear();
    m_vips.clear();
    m_gmActions.clear();
    g_map.resetAwareRange();
}

void Game::processConnectionError(const boost::system::error_code& ec)
{
    // connection errors only have meaning if we still have a protocol
    if(m_protocolGame) {
        g_lua.callGlobalField("g_game", "onConnectionError", ec.message(), ec.value());
        processDisconnect();
    }
}

void Game::processDisconnect()
{
    if(isOnline())
        processGameEnd();

    if(m_protocolGame) {
        m_protocolGame->disconnect();
        m_protocolGame = nullptr;
    }
}

void Game::processUpdateNeeded(const std::string& signature)
{
    g_lua.callGlobalField("g_game", "onUpdateNeeded", signature);
}

void Game::processLoginError(const std::string& error)
{
    g_lua.callGlobalField("g_game", "onLoginError", error);
}

void Game::processLoginAdvice(const std::string& message)
{
    g_lua.callGlobalField("g_game", "onLoginAdvice", message);
}

void Game::processLoginWait(const std::string& message, int time)
{
    g_lua.callGlobalField("g_game", "onLoginWait", message, time);
}

void Game::processLoginToken(bool unknown)
{
    g_lua.callGlobalField("g_game", "onLoginToken", unknown);
}

void Game::processLogin()
{
    g_lua.callGlobalField("g_game", "onLogin");
}

void Game::processPendingGame()
{
    m_localPlayer->setPendingGame(true);
    g_lua.callGlobalField("g_game", "onPendingGame");
    m_protocolGame->sendEnterGame();
}

void Game::processEnterGame()
{
    m_localPlayer->setPendingGame(false);
    g_lua.callGlobalField("g_game", "onEnterGame");
}

void Game::processGameStart()
{
    m_online = true;
    sdLoginMarco("processGameStart:inicio", -1);

#ifndef __EMSCRIPTEN__
    // synchronize fight modes with the server
    m_protocolGame->sendChangeFightModes(m_fightMode, m_chaseMode, m_safeFight, m_pvpMode);
#endif

#ifdef __EMSCRIPTEN__
    // RubinOT requires four ExtOps after login or the session is kicked.
    // BUILD must match the native rubinot_dx.exe or the server applies a
    // ~310s timeout. sendExtendedOpcode (WASM path) uses raw bytes and
    // bypasses the enable check — see protocolgamesend.cpp.
    if(g_game.getFeature(Otc::GameRubinotProtocol) && m_protocolGame) {
        if(isRubinotBR()) {
            // Mundos BR: replica a abertura do client oficial (0x0F + lote de
            // init com os ExtOps juntos). O Cellenium segue no fluxo abaixo.
            sendRubinotBRInit();
        } else {
            // 0x14 init — immediately
            m_protocolGame->sendExtendedOpcode(0x14, std::string("\x00", 1));
            g_logger.info("[RubinOT] ExtOp 0x14 (init) sent");

            // 0x10, 0x1A, 0x00 — after 500ms (matches native timing)
            g_dispatcher.scheduleEvent([this] {
                if(!m_protocolGame || !m_protocolGame->isConnected()) return;

                m_protocolGame->sendExtendedOpcode(0x10, std::string("\x00\x00", 2));

                std::string worldData;
                worldData += '\x04';
                worldData += '\x04'; worldData += '\x00';
                worldData += "main";
                m_protocolGame->sendExtendedOpcode(0x1A, worldData);

                std::string buildData;
                buildData += '\xFB'; buildData += '\x0F';
                m_protocolGame->sendExtendedOpcode(0x00, buildData);
                g_logger.info("[RubinOT] ExtOps 0x10+0x1A+0x00(BUILD=4091) sent");
            }, 500);
        }

        // Periodic 0x10 keepalive every 5s
        m_rubinotExtOpKeepAlive = g_dispatcher.cycleEvent([this] {
            if(!m_protocolGame || !m_protocolGame->isConnected()) return;
            m_protocolGame->sendExtendedOpcode(0x10, std::string("\x00\x00", 2));
        }, 5000);
        // 0x20 heartbeat a cada 30s, igual probe_v62 (unico que passou de 310s).
        // 02/10: build 4087 SEM 0x20 caiu em 308.5s (0x18 motivo=4) -- o "so o build"
        // era conclusao contaminada (v61 sem 0x20 usava build 9999). Payload =
        // u16 32 + hash de 32B; v62 usou hash de OUTRA sessao e durou 20min.
        // NOTA: seletor EMAC 32 (USRLGT, DLL→EMAC WS) e ExtOp game 0x20
        // (game TCP) sao coisas DIFERENTES. O hash aqui vai pro game server.
        m_rubinotExtOpHeartbeat = g_dispatcher.cycleEvent([this] {
            if(!m_protocolGame || !m_protocolGame->isConnected()) return;
            static const unsigned char kHash[32] = {
                0xe6,0xad,0x8f,0x33,0xaf,0xcc,0xa2,0x5e,0x03,0x92,0xca,0x99,0x57,0x32,0xfa,0xcc,
                0xc8,0x83,0xbd,0x00,0x83,0xfc,0xa2,0x3d,0x43,0xfe,0xae,0x3c,0x05,0x32,0xfa,0xfd };
            // BR: capturado x64dbg do nativo noemac em 24/10/2026
            static const unsigned char kHashBR[32] = {
                0xe6,0xad,0x8f,0x33,0xaf,0xcc,0xa2,0x5e,0x03,0x92,0xca,0xd7,0xd9,0x3a,0xfa,0xcc,
                0xc8,0x83,0xbd,0x00,0x83,0xfc,0xa2,0x3d,0x43,0xfe,0xae,0x3c,0x03,0x32,0xfa,0xfd };
            const unsigned char* h = isRubinotBR() ? kHashBR : kHash;
            std::string hb("\x20\x00", 2);
            hb.append(reinterpret_cast<const char*>(h), 32);
            m_protocolGame->sendExtendedOpcode(0x20, hb);
        }, 30000);
    }
#endif

    // NOTE: the entire map description and local player information is not known yet (bot call is allowed here)
    enableBotCall();
    g_lua.callGlobalField("g_game", "onGameStart");
    disableBotCall();
    sdLoginMarco("onGameStart(lua):fim", -1);

    // Ping volta a valer no WASM (02/10): o #ifndef que estava aqui matava o 0x1D
    // e o ping da tela congelava. probe_v62 (20min) e o nativo mandam 0x1D.
    if (g_game.getFeature(Otc::GameExtendedClientPing)) {
        m_newPingEvent = g_dispatcher.scheduleEvent([] {
            g_game.newPing();
        }, m_newPingDelay);
    }
    if(g_game.getFeature(Otc::GameClientPing)) {
        m_pingEvent = g_dispatcher.scheduleEvent([] {
            g_game.ping();
        }, m_pingDelay);
    }

    m_checkConnectionEvent = g_dispatcher.cycleEvent([this] {
        if(!g_game.isConnectionOk() && !m_connectionFailWarned) {
            g_lua.callGlobalField("g_game", "onConnectionFailing", true);
            m_connectionFailWarned = true;
        } else if(g_game.isConnectionOk() && m_connectionFailWarned) {
            g_lua.callGlobalField("g_game", "onConnectionFailing", false);
            m_connectionFailWarned = false;
        }
    }, 1000);
}

void Game::processGameEnd()
{
    m_online = false;
    g_lua.callGlobalField("g_game", "onGameEnd");

    if(m_connectionFailWarned) {
        g_lua.callGlobalField("g_game", "onConnectionFailing", false);
        m_connectionFailWarned = false;
    }

    // reset game state
    resetGameStates();

    m_worldName = "";
    m_characterName = "";

    // clean map creatures
    g_map.cleanDynamicThings();
}

void Game::processDeath(int deathType, int penality)
{
    m_dead = true;
    m_localPlayer->stopWalk();

    g_lua.callGlobalField("g_game", "onDeath", deathType, penality);
}

void Game::processGMActions(const std::vector<uint8>& actions)
{
    m_gmActions = actions;
    g_lua.callGlobalField("g_game", "onGMActions", actions);
}

void Game::processPlayerHelpers(int helpers)
{
    g_lua.callGlobalField("g_game", "onPlayerHelpersUpdate", helpers);
}

void Game::processPlayerModes(Otc::FightModes fightMode, Otc::ChaseModes chaseMode, bool safeMode, Otc::PVPModes pvpMode)
{
    m_fightMode = fightMode;
    m_chaseMode = chaseMode;
    m_safeFight = safeMode;
    m_pvpMode = pvpMode;

    g_lua.callGlobalField("g_game", "onFightModeChange", fightMode);
    g_lua.callGlobalField("g_game", "onChaseModeChange", chaseMode);
    g_lua.callGlobalField("g_game", "onSafeFightChange", safeMode);
    g_lua.callGlobalField("g_game", "onPVPModeChange", pvpMode);
}

void Game::processPing()
{
    g_lua.callGlobalField("g_game", "onPing");
    enableBotCall();
    m_protocolGame->sendPingBack();
    disableBotCall();
}

void Game::processPingBack()
{
    m_pingReceived++;

    if (!g_game.getFeature(Otc::GameExtendedClientPing)) {
        if (m_pingReceived == m_pingSent) {
            m_ping = m_pingTimer.elapsed_millis();
            g_graphs[GRAPH_LATENCY].addValue(m_ping);
        }

        g_lua.callGlobalField("g_game", "onPingBack", m_ping);
    }

    m_pingEvent = g_dispatcher.scheduleEvent([] {
        g_game.ping();
    }, m_pingDelay);
}

void Game::processNewPing(uint32_t pingId)
{
    auto it = m_newPingIds.find(pingId);

    if (it == m_newPingIds.end())
        return;

    m_ping = it->second.elapsed_millis();
    g_graphs[GRAPH_LATENCY].addValue(m_ping);
    g_lua.callGlobalField("g_game", "onPingBack", m_ping);
}

void Game::processTextMessage(Otc::MessageMode mode, const std::string& text)
{
    g_lua.callGlobalField("g_game", "onTextMessage", mode, text);
}

int Game::getPing()
{
    // [SSP] no browser não há ProtocolGame: o ping é medido pelo relay e chega
    // pelo stream (g_stateDecoder). O relay/nativo cai no m_ping normal.
    if (m_online && !m_protocolGame && g_stateDecoder.getPing() >= 0)
        return g_stateDecoder.getPing();
    return m_ping;
}

void Game::processTalk(const std::string& name, int level, Otc::MessageMode mode, const std::string& text, int channelId, const Position& pos)
{
    // [SSP] relay: reemite a fala ao browser (bolha + console). No browser é no-op
    // (StateBridge inativo), então o replay via processTalk não recursa.
    g_stateBridge.onTalk(name, level, (int)mode, text, channelId, pos);
    g_lua.callGlobalField("g_game", "onTalk", name, level, mode, text, channelId, pos);
}

void Game::processOpenContainer(int containerId, const ItemPtr& containerItem, const std::string& name, int capacity, bool hasParent, const std::vector<ItemPtr>& items, bool isUnlocked, bool hasPages, int containerSize, int firstIndex)
{
    g_stateBridge.onContainerOpen(containerId, containerItem, name, capacity, hasParent, isUnlocked, hasPages, containerSize, firstIndex, items); // [SSP]
    ContainerPtr previousContainer = getContainer(containerId);
    ContainerPtr container = ContainerPtr(new Container(containerId, capacity, name, containerItem, hasParent, isUnlocked, hasPages, containerSize, firstIndex));

    // O RubinOT manda DOIS 0x6E seguidos para o mesmo corpo, na mesma mensagem
    // (medido 3x no log: "open cid=1 'dead wolf'" duplicado). Como cada 0x6E
    // constroi um Container NOVO, e os campos lua vivem numa tabela por objeto
    // (LuaObject::m_fieldsTableRef), tudo que o script pendurou no objeto
    // anterior morre no segundo open. No TargetBot isso e fatal: o
    // onContainerOpen marca container.lootContainer no PRIMEIRO open e zera o
    // waitingForContainer, entao o segundo open nao consegue remarcar -- o
    // corpo fica aberto mas sem marca, TargetBot.Looting.lootContainer() nunca
    // roda e o bot desiste do corpo depois de 3 tentativas.
    // Herdar os campos quando e literalmente o mesmo container (mesmo cid e
    // mesmo item de container) corrige isso sem depender de editar o script.
    ItemPtr previousItem = previousContainer ? previousContainer->getContainerItem() : ItemPtr();
    if(previousItem && containerItem && previousItem->getId() == containerItem->getId())
        container->copyLuaFieldsFrom(previousContainer.get());

    m_containers[containerId] = container;
    container->onAddItems(items);

    // we might want to close a container here
    enableBotCall();
    container->onOpen(previousContainer);
    disableBotCall();

    if(previousContainer)
        previousContainer->onClose();
}

void Game::processCloseContainer(int containerId)
{
    g_stateBridge.onContainerClose(containerId); // [SSP]
    ContainerPtr container = getContainer(containerId);
    if(!container) {
        return;
    }

    m_containers[containerId] = nullptr;
    container->onClose();
}

// Os tres handlers abaixo faziam "if(!container) return;" em silencio. Como o
// log de "[cont] add/upd/rem" e emitido no PARSER (antes daqui), um container
// ausente produzia exatamente o sintoma "o pacote chegou mas a UI nao mudou"
// sem deixar rastro nenhum. Agora o buraco fica registrado.
void Game::processContainerAddItem(int containerId, const ItemPtr& item, int slot)
{
    g_stateBridge.onContainerAddItem(containerId, slot, item); // [SSP]
    ContainerPtr container = getContainer(containerId);
    if(!container) {
        g_logger.error(stdext::format("[cont] add descartado: container cid=%d nao registrado", containerId));
        return;
    }

    container->onAddItem(item, slot);
}

void Game::processContainerUpdateItem(int containerId, int slot, const ItemPtr& item)
{
    g_stateBridge.onContainerUpdateItem(containerId, slot, item); // [SSP]
    ContainerPtr container = getContainer(containerId);
    if(!container) {
        g_logger.error(stdext::format("[cont] upd descartado: container cid=%d nao registrado", containerId));
        return;
    }

    container->onUpdateItem(slot, item);
}

void Game::processContainerRemoveItem(int containerId, int slot, const ItemPtr& lastItem)
{
    g_stateBridge.onContainerRemoveItem(containerId, slot, lastItem); // [SSP]
    ContainerPtr container = getContainer(containerId);
    if(!container) {
        g_logger.error(stdext::format("[cont] rem descartado: container cid=%d nao registrado", containerId));
        return;
    }

    container->onRemoveItem(slot, lastItem);
}

void Game::processInventoryChange(int slot, const ItemPtr& item)
{
    if(item)
        item->setPosition(Position(65535, slot, 0));

    m_localPlayer->setInventoryItem((Otc::InventorySlot)slot, item);
}

void Game::processChannelList(const std::vector<std::tuple<int, std::string> >& channelList)
{
    g_lua.callGlobalField("g_game", "onChannelList", channelList);
}

void Game::processOpenChannel(int channelId, const std::string& name)
{
    g_lua.callGlobalField("g_game", "onOpenChannel", channelId, name);
}

void Game::processOpenPrivateChannel(const std::string& name)
{
    g_lua.callGlobalField("g_game", "onOpenPrivateChannel", name);
}

void Game::processOpenOwnPrivateChannel(int channelId, const std::string& name)
{
    g_lua.callGlobalField("g_game", "onOpenOwnPrivateChannel", channelId, name);
}

void Game::processCloseChannel(int channelId)
{
    g_lua.callGlobalField("g_game", "onCloseChannel", channelId);
}

void Game::processRuleViolationChannel(int channelId)
{
    g_lua.callGlobalField("g_game", "onRuleViolationChannel", channelId);
}

void Game::processRuleViolationRemove(const std::string& name)
{
    g_lua.callGlobalField("g_game", "onRuleViolationRemove", name);
}

void Game::processRuleViolationCancel(const std::string& name)
{
    g_lua.callGlobalField("g_game", "onRuleViolationCancel", name);
}

void Game::processRuleViolationLock()
{
    g_lua.callGlobalField("g_game", "onRuleViolationLock");
}

void Game::processVipAdd(uint id, const std::string& name, uint status, const std::string& description, int iconId, bool notifyLogin)
{
    m_vips[id] = Vip(name, status, description, iconId, notifyLogin);
    g_lua.callGlobalField("g_game", "onAddVip", id, name, status, description, iconId, notifyLogin);
}

void Game::processVipStateChange(uint id, uint status)
{
    if (m_vips.find(id) == m_vips.end()) return;
    std::get<1>(m_vips[id]) = status;
    g_lua.callGlobalField("g_game", "onVipStateChange", id, status);
}

void Game::processTutorialHint(int id)
{
    g_lua.callGlobalField("g_game", "onTutorialHint", id);
}

void Game::processAddAutomapFlag(const Position& pos, int icon, const std::string& message)
{
    g_lua.callGlobalField("g_game", "onAddAutomapFlag", pos, icon, message);
}

void Game::processRemoveAutomapFlag(const Position& pos, int icon, const std::string& message)
{
    g_lua.callGlobalField("g_game", "onRemoveAutomapFlag", pos, icon, message);
}

void Game::processOpenOutfitWindow(const Outfit& currentOutfit, const std::vector<std::tuple<int, std::string, int>>& outfitList,
                                   const std::vector<std::tuple<int, std::string>>& mountList,
                                   const std::vector<std::tuple<int, std::string>>& wingList,
                                   const std::vector<std::tuple<int, std::string>>& auraList,
                                   const std::vector<std::tuple<int, std::string>>& shaderList,
                                   const std::vector<std::tuple<int, std::string>>& healthBarList,
                                   const std::vector<std::tuple<int, std::string>>& manaBarList)
{
    g_lua.callGlobalField("g_game", "onOpenOutfitWindow", currentOutfit, outfitList, mountList, wingList, auraList, shaderList, healthBarList, manaBarList);
}

void Game::processOpenNpcTrade(const std::vector<std::tuple<ItemPtr, std::string, int, int64_t, int64_t> >& items)
{
    g_lua.callGlobalField("g_game", "onOpenNpcTrade", items);
}

void Game::processPlayerGoods(uint64_t money, const std::vector<std::tuple<ItemPtr, int> >& goods)
{
    g_lua.callGlobalField("g_game", "onPlayerGoods", money, goods);
}

void Game::processCloseNpcTrade()
{
    g_lua.callGlobalField("g_game", "onCloseNpcTrade");
}

void Game::processOwnTrade(const std::string& name, const std::vector<ItemPtr>& items)
{
    g_lua.callGlobalField("g_game", "onOwnTrade", name, items);
}

void Game::processCounterTrade(const std::string& name, const std::vector<ItemPtr>& items)
{
    g_lua.callGlobalField("g_game", "onCounterTrade", name, items);
}

void Game::processCloseTrade()
{
    g_lua.callGlobalField("g_game", "onCloseTrade");
}

void Game::processEditText(uint id, int itemId, int maxLength, const std::string& text, const std::string& writer, const std::string& date)
{
    g_lua.callGlobalField("g_game", "onEditText", id, itemId, maxLength, text, writer, date);
}

void Game::processEditList(uint id, int doorId, const std::string& text)
{
    g_lua.callGlobalField("g_game", "onEditList", id, doorId, text);
}

void Game::processQuestLog(const std::vector<std::tuple<int, std::string, bool> >& questList)
{
    g_lua.callGlobalField("g_game", "onQuestLog", questList);
}

void Game::processQuestLine(int questId, const std::vector<std::tuple<std::string, std::string, int> >& questMissions)
{
    g_lua.callGlobalField("g_game", "onQuestLine", questId, questMissions);
}

void Game::processModalDialog(uint32 id, std::string title, std::string message, std::vector<std::tuple<int, std::string> > buttonList, int enterButton, int escapeButton, std::vector<std::tuple<int, std::string> > choiceList, bool priority)
{
    g_lua.callGlobalField("g_game", "onModalDialog", id, title, message, buttonList, enterButton, escapeButton, choiceList, priority);
}

void Game::processAttackCancel(uint seq)
{
    if(seq == 0 || m_seq == seq)
        cancelAttack();
}

void Game::processWalkCancel(Otc::Direction direction)
{
    m_localPlayer->cancelWalk(direction);
}

void Game::processNewWalkCancel(Otc::Direction dir) 
{
    m_walkId += 1;
    m_localPlayer->cancelNewWalk(dir);
}

void Game::processPredictiveWalkCancel(const Position& pos, Otc::Direction dir)
{
    m_walkPrediction += 1;
    if (m_localPlayer->predictiveCancelWalk(pos, m_walkPrediction, dir)) {
        m_walkId += 1;
    }
}

void Game::processWalkId(uint32_t walkId)
{
    m_walkId = std::max(m_walkId, walkId); // fixes desync
}

// [LOGIN-T] (21/10/2026) Linha do tempo do login em tempo REAL (ms desde o
// loginWorld): o cliente fica com a tela preta e o HUD em -1 ate o mapa aparecer, e
// o log nao tem relogio por linha para dizer onde o tempo vai. Cada marco sai uma
// vez por login.
ticks_t g_loginT0 = 0;
static std::set<std::string> g_loginMarcos;
void sdLoginMarco(const char* nome, int extra)
{
    if (!g_loginT0) return;
    const std::string chave(nome);
    if (g_loginMarcos.count(chave)) return;
    g_loginMarcos.insert(chave);
    g_logger.error(stdext::format("[LOGIN-T] +%d ms  %s%s", (int)(stdext::millis() - g_loginT0), nome,
                                  extra >= 0 ? stdext::format(" (%d)", extra).c_str() : ""));
}
void sdLoginReinicia()
{
    g_loginT0 = stdext::millis();
    g_loginMarcos.clear();
}

void Game::loginWorld(const std::string& account, const std::string& password, const std::string& worldName, const std::string& worldHost, int worldPort, const std::string& characterName, const std::string& authenticatorToken, const std::string& sessionKey, const std::string& recordTo)
{
    sdLoginReinicia();
    sdLoginMarco("loginWorld", -1);
    // 2026-05-17 MIRACLE FIX: WebSocket-based emscripten connections don't always
    // fire onError on clean (code=1000) closes. This leaves m_protocolGame dangling
    // after a server-initiated disconnect, blocking all subsequent login attempts
    // with "Unable to login into a world while already online or logging" — invisible
    // to the user because the exception is caught by lua and silenced. Force clean
    // disconnect before any new login attempt so reconnects always work.
    if(m_protocolGame || isOnline()) {
        g_logger.info("Game::loginWorld: forcing disconnect of stale protocol before re-login");
        processDisconnect();
    }

    if(m_protocolVersion == 0)
        stdext::throw_exception("Must set a valid game protocol version before logging.");

    // reset the new game state
    resetGameStates();

    m_localPlayer = LocalPlayerPtr(new LocalPlayer);
    m_localPlayer->setName(characterName);

    m_protocolGame = ProtocolGamePtr(new ProtocolGame);
    if (!recordTo.empty()) {
        m_protocolGame->setRecorder(PacketRecorderPtr(new PacketRecorder(recordTo)));
    }
    m_protocolGame->login(account, password, worldHost, (uint16)worldPort, characterName, authenticatorToken, sessionKey, worldName);
    m_characterName = characterName;
    m_worldName = worldName;
}

void Game::enterSspMode(const std::string& wsUrl)
{
    // [SSP] Fase 0 do render híbrido: entra em "jogo" sem servidor RubinOT.
    // Não cria ProtocolGame (nenhum wire/XTEA no browser). O g_stateDecoder
    // alimenta g_map a partir do stream sanitizado do relay.
    if (isOnline()) return;
    resetGameStates();

    // features de render iguais às do cellenium + as forçadas no parseMessage +
    // outfits u16 (looktype > 255, ex. 2519).
    setClientVersion(1100);
    setProtocolVersion(1520);
    enableFeature(Otc::GameRubinotProtocol);
    enableFeature(Otc::GameNewCreatureStacking);
    enableFeature(Otc::GameLooktypeU16);

    m_localPlayer = LocalPlayerPtr(new LocalPlayer);
    m_localPlayer->setName("SSP");

    m_online = true;
    enableBotCall();
    g_lua.callGlobalField("g_game", "onGameStart");
    disableBotCall();

    g_stateDecoder.connect(wsUrl);
    g_logger.info(stdext::format("[SSP] enterSspMode -> %s", wsUrl));
}

void Game::playRecord(const std::string& file)
{
    if (m_protocolGame || isOnline())
        stdext::throw_exception("Unable to login into a world while already online or logging.");

    if (m_protocolVersion == 0)
        stdext::throw_exception("Must set a valid game protocol version before logging.");

    auto packetPlayer = PacketPlayerPtr(new PacketPlayer(file));
    if (!packetPlayer)
        stdext::throw_exception("Invalid record file.");

    // reset the new game state
    resetGameStates();

    m_localPlayer = LocalPlayerPtr(new LocalPlayer);
    m_localPlayer->setName("Player");

    m_protocolGame = ProtocolGamePtr(new ProtocolGame);
    m_protocolGame->playRecord(packetPlayer);
    m_characterName = "Player";
    m_worldName = "Record";
}

void Game::cancelLogin()
{
    // send logout even if the game has not started yet, to make sure that the player doesn't stay logged there
    if(m_protocolGame)
        m_protocolGame->sendLogout();

    g_lua.callGlobalField("g_game", "onLogout");
    processDisconnect();
}

void Game::forceLogout()
{
    if(!isOnline())
        return;

    g_lua.callGlobalField("g_game", "onLogout");
    m_protocolGame->sendLogout();
    processDisconnect();
}

void Game::safeLogout()
{
    if(!isOnline())
        return;

    g_lua.callGlobalField("g_game", "onLogout");
    m_protocolGame->sendLogout();

    // 2026-05-17 MIRACLE FIX: Ctrl+Q was slow because safeLogout only sends
    // ClientLogout and then waits for the server to close the connection.
    // miracle's server is slow to acknowledge the logout (and the WS->TCP
    // proxy adds latency), so the client lingered in-game for several
    // seconds — the player kept rendering, predictive-walk state stale, and
    // a stray packet during the wait could reset the outfit (white) /
    // animation (slow motion). Schedule a fallback: if we're still online
    // 1.2s after sending logout, force the disconnect so Ctrl+Q is prompt.
    g_dispatcher.scheduleEvent([] {
        if (g_game.isOnline())
            g_game.processDisconnect();
    }, 1200);
}

void Game::autoWalk(const std::vector<Otc::Direction>& dirs, Position startPos)
{
    // [SSP] sem protocolo: PREWALK LOCAL DE TODA A ROTA (paced pelo próprio
    // stepDuration, cap de ~3 passos pelo canWalk) + manda a rota ao relay. Assim
    // o click anda igual ao teclado: cada passo anima na hora e o OP_CENTRAL só
    // DRENA o prewalk (sem o teleporte de tile-em-tile de quando só o 1o passo
    // era predito e os demais dependiam do central em lote).
    if (m_online && !m_protocolGame && m_localPlayer) {
        if (dirs.empty()) return;
        if (isFollowing()) cancelFollow();
        g_lua.callGlobalField("g_game", "onAutoWalk", dirs);
        g_stateDecoder.sendAutoWalk(dirs, startPos);
        g_stateDecoder.startLocalAutoWalk(dirs);
        return;
    }

    if(!canPerformGameAction())
        return;

    if (dirs.size() == 0)
        return;

    // protocol limits walk path
    if((!g_game.getFeature(Otc::GameNewWalking) || dirs.size() > 4097) && dirs.size() > 127) {
        g_logger.error("Auto walk path too great");
        return;
    }

    if (g_extras.debugWalking) {
        g_logger.info(stdext::format("[%i] Game::autoWalk", (int)g_clock.millis()));
    }

    // must cancel follow before any new walk
    if (isFollowing()) {
        cancelFollow();
    }

    auto it = dirs.begin();
    Otc::Direction direction = *it;

    uint8_t flags = 0x04; // auto walk flag

    TilePtr toTile = g_map.getTile(startPos.translatedToDirection(direction));
    if(startPos == m_localPlayer->getPrewalkingPosition() && toTile && toTile->isWalkable() && !m_localPlayer->isWalking() && m_localPlayer->canWalk(direction, true)) {
        m_localPlayer->preWalk(direction);
        m_localPlayer->startServerWalking();
        flags |= 0x01; // prewalk flag
    }

    g_lua.callGlobalField("g_game", "onAutoWalk", dirs);

    // 2026-05-17 MIRACLE: revert to original — sendNewWalk path proved to
    // be the working path for both keyboard and mouse walks under miracle.
    if (g_game.getFeature(Otc::GameNewWalking))
        m_protocolGame->sendNewWalk(m_walkId, m_walkPrediction, startPos, flags, dirs);
    else
        m_protocolGame->sendAutoWalk(dirs);
}

void Game::walk(Otc::Direction direction, bool withPreWalk)
{
    // [SSP] modo híbrido: sem ProtocolGame no browser. TEM de vir ANTES de
    // canPerformGameAction() (que exige m_protocolGame conectado e barraria aqui).
    // Prewalk local instantâneo (0ms — o feel sem lag) + ação ao relay.
    if (m_online && !m_protocolGame && m_localPlayer) {
        g_lua.callGlobalField("g_game", "onWalk", direction, withPreWalk);
        if (m_localPlayer->canWalk(direction, true))
            m_localPlayer->preWalk(direction);
        g_stateDecoder.sendWalk((int)direction);
        return;
    }

    m_denyBotCall = false;
    if (!canPerformGameAction()) {
        m_denyBotCall = true;
        return;
    }
    if (g_extras.debugWalking) {
        g_logger.info(stdext::format("[%i] Game::walk", (int)g_clock.millis()));
    }

    g_lua.callGlobalField("g_game", "onWalk", direction, withPreWalk);

    // 2026-05-17 MIRACLE: keep ClientNewWalk for keyboard single-step walks.
    // Earlier test showed Duca DID move on screen with sendNewWalk active;
    // routing through the legacy ClientWalkNorth/East/... opcodes broke
    // keyboard walking entirely (user: "no mouse ta andando mas no teclado
    // não"). Miracle's binary accepts ClientNewWalk; do not strip it.
    if (g_game.getFeature(Otc::GameNewWalking)) {
        Position pos = m_localPlayer->getPrewalkingPosition();
        uint8_t flags = 0;
        if (withPreWalk) {
            flags |= 0x01;
        }
        m_protocolGame->sendNewWalk(m_walkId, m_walkPrediction, pos, flags, { direction });
        m_denyBotCall = true;
        return;
    }

    switch(direction) {
    case Otc::North:
        m_protocolGame->sendWalkNorth();
        break;
    case Otc::East:
        m_protocolGame->sendWalkEast();
        break;
    case Otc::South:
        m_protocolGame->sendWalkSouth();
        break;
    case Otc::West:
        m_protocolGame->sendWalkWest();
        break;
    case Otc::NorthEast:
        m_protocolGame->sendWalkNorthEast();
        break;
    case Otc::SouthEast:
        m_protocolGame->sendWalkSouthEast();
        break;
    case Otc::SouthWest:
        m_protocolGame->sendWalkSouthWest();
        break;
    case Otc::NorthWest:
        m_protocolGame->sendWalkNorthWest();
        break;
    default:
        break;
    }
    m_denyBotCall = true;
}

void Game::turn(Otc::Direction direction)
{
    if (m_online && !m_protocolGame && m_localPlayer) {
        if (g_game.getFeature(Otc::GameNewWalking)) m_localPlayer->setDirection(direction);
        g_stateDecoder.sendTurn((int)direction);
        return;
    }
    m_denyBotCall = false;
    if (!canPerformGameAction()) {
        m_denyBotCall = true;
        return;
    }

    if (g_game.getFeature(Otc::GameNewWalking)) {
        m_localPlayer->setDirection(direction);
    }

    switch(direction) {
    case Otc::North:
        m_protocolGame->sendTurnNorth();
        break;
    case Otc::East:
        m_protocolGame->sendTurnEast();
        break;
    case Otc::South:
        m_protocolGame->sendTurnSouth();
        break;
    case Otc::West:
        m_protocolGame->sendTurnWest();
        break;
    default:
        break;
    }
    m_denyBotCall = true;
}

void Game::stop()
{
    if (m_online && !m_protocolGame) {
        if (isFollowing()) cancelFollow();
        g_stateDecoder.sendStop();
        return;
    }
    if (g_extras.debugWalking) {
        g_logger.info(stdext::format("[%i] Game::stop", (int)g_clock.millis()));
    }

    m_denyBotCall = false;
    if (!canPerformGameAction()) {
        m_denyBotCall = true;
        return;
    }

    if(isFollowing())
        cancelFollow(); // can change m_denyBotCall
    m_denyBotCall = false;

    m_protocolGame->sendStop();
    m_denyBotCall = true;
}

void Game::look(const ThingPtr& thing, bool isBattleList)
{
    if (m_online && !m_protocolGame) { if(thing) g_stateDecoder.sendLook(thing); return; }
    if(!canPerformGameAction() || !thing)
        return;

    if(thing->isCreature() && isBattleList && m_protocolVersion >= 961)
        m_protocolGame->sendLookCreature(thing->getId());
    else
        m_protocolGame->sendLook(thing->getPosition(), thing->getId(), thing->getStackPos());
}

void Game::move(const ThingPtr& thing, const Position& toPos, int count)
{
    if (count <= 0)
        count = 1;

    if (m_online && !m_protocolGame) { if(thing && thing->getPosition()!=toPos) g_stateDecoder.sendMove(thing, toPos, count); return; }
    if (!canPerformGameAction() || !thing || thing->getPosition() == toPos)
        return;

    uint id = thing->getId();
    if (thing->isCreature()) {
        CreaturePtr creature = thing->static_self_cast<Creature>();
        id = Proto::Creature;
    }

    m_protocolGame->sendMove(thing->getPosition(), id, thing->getStackPos(), toPos, count);
}

void Game::moveRaw(const Position& pos, int id, int stackpos, const Position& toPos, int count)
{
    if (!canPerformGameAction())
        return;

    m_protocolGame->sendMove(pos, id, stackpos, toPos, count);
}

void Game::moveToParentContainer(const ThingPtr& thing, int count)
{
    if(!canPerformGameAction() || !thing || count <= 0)
        return;

    Position position = thing->getPosition();
    move(thing, Position(position.x, position.y, 254), count);
}

void Game::rotate(const ThingPtr& thing)
{
    if (m_online && !m_protocolGame) { if(thing) g_stateDecoder.sendRotate(thing); return; }
    if(!canPerformGameAction() || !thing)
        return;

    m_protocolGame->sendRotateItem(thing->getPosition(), thing->getId(), thing->getStackPos());
}

void Game::wrap(const ThingPtr& thing)
{
    if (!canPerformGameAction() || !thing)
        return;

    m_protocolGame->sendWrapableItem(thing->getPosition(), thing->getId(), thing->getStackPos());
}

void Game::use(const ThingPtr& thing)
{
    if (m_online && !m_protocolGame) { if(thing) g_stateDecoder.sendUse(thing); return; }
    if(!canPerformGameAction() || !thing)
        return;

    Position pos = thing->getPosition();
    if(!pos.isValid()) // virtual item
        pos = Position(0xFFFF, 0, 0); // inventory item

    // some items, e.g. parcel, are not set as containers but they are.
    // always try to use these items in free container slots.
    m_protocolGame->sendUseItem(pos, thing->getId(), thing->getStackPos(), findEmptyContainerId());

    g_lua.callGlobalField("g_game", "onUse", pos, thing->getId(), thing->getStackPos(), 0);
}

void Game::useInventoryItem(int itemId, int subType)
{
    if(!canPerformGameAction() || !g_things.isValidDatId(itemId, ThingCategoryItem))
        return;

    Position pos = Position(0xFFFF, 0, 0); // means that is a item in inventory

    m_protocolGame->sendUseItem(pos, itemId, 0, subType);

    g_lua.callGlobalField("g_game", "onUse", pos, itemId, 0, subType);
}

void Game::useWith(const ItemPtr& item, const ThingPtr& toThing, int subType)
{
    if (m_online && !m_protocolGame) { if(item && toThing) g_stateDecoder.sendUseWith(item, toThing, subType); return; }
    if(!canPerformGameAction() || !item || !toThing)
        return;

    Position pos = item->getPosition();
    if(!pos.isValid()) // virtual item
        pos = Position(0xFFFF, 0, 0); // means that is an item in inventory

    if(toThing->isCreature() && (g_game.getProtocolVersion() >= 780 || g_game.getFeature(Otc::GameForceAllowItemHotkeys)))
        m_protocolGame->sendUseOnCreature(pos, item->getId(), subType ? subType : item->getStackPos(), toThing->getId());
    else
        m_protocolGame->sendUseItemWith(pos, item->getId(), subType ? subType : item->getStackPos(), toThing->getPosition(), toThing->getId(), toThing->getStackPos());

    g_lua.callGlobalField("g_game", "onUseWith", pos, item->getId(), toThing, subType);
}

void Game::useInventoryItemWith(int itemId, const ThingPtr& toThing, int subType)
{
    if(!canPerformGameAction() || !toThing)
        return;

    Position pos = Position(0xFFFF, 0, 0); // means that is a item in inventory

    if(toThing->isCreature())
        m_protocolGame->sendUseOnCreature(pos, itemId, subType, toThing->getId());
    else
        m_protocolGame->sendUseItemWith(pos, itemId, subType, toThing->getPosition(), toThing->getId(), toThing->getStackPos());

    g_lua.callGlobalField("g_game", "onUseWith", pos, itemId, toThing, subType);
}

ItemPtr Game::findItemInContainers(uint itemId, int subType)
{
    for(auto& it : m_containers) {
        const ContainerPtr& container = it.second;

        if(container) {
            ItemPtr item = container->findItemById(itemId, subType);
            if(item != nullptr)
                return item;
        }
    }
    return nullptr;
}

int Game::open(const ItemPtr& item, const ContainerPtr& previousContainer)
{
    if (m_online && !m_protocolGame) { // [SSP] abrir container (backpack) via relay
        if(!item) return -1;
        int rid = previousContainer ? previousContainer->getId() : findEmptyContainerId();
        g_stateDecoder.sendOpenContainer(item, previousContainer ? previousContainer->getId() : -1);
        return rid;
    }
    if(!canPerformGameAction() || !item)
        return -1;

    int id = 0;
    if(!previousContainer)
        id = findEmptyContainerId();
    else
        id = previousContainer->getId();

    m_protocolGame->sendUseItem(item->getPosition(), item->getId(), item->getStackPos(), id);
    return id;
}

void Game::openParent(const ContainerPtr& container)
{
    if (m_online && !m_protocolGame) { // [SSP]
        if(container) g_stateDecoder.sendUpContainer(container->getId());
        return;
    }
    if(!canPerformGameAction() || !container)
        return;

    m_protocolGame->sendUpContainer(container->getId());
}

void Game::close(const ContainerPtr& container)
{
    if (m_online && !m_protocolGame) { // [SSP]
        if(container) g_stateDecoder.sendCloseContainer(container->getId());
        return;
    }
    if(!canPerformGameAction() || !container)
        return;

    m_protocolGame->sendCloseContainer(container->getId());
}

void Game::refreshContainer(const ContainerPtr& container)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRefreshContainer(container->getId());
}

void Game::attack(CreaturePtr creature, bool cancel)
{
    if (m_online && !m_protocolGame) {
        if (creature == m_localPlayer) return;
        if (creature && creature == m_attackingCreature) creature = nullptr; // toggle
        if (creature && isFollowing()) cancelFollow();
        setAttackingCreature(creature);              // feedback local (quadro vermelho)
        if (m_localPlayer) m_localPlayer->stopAutoWalk();
        g_stateDecoder.sendAttack(creature, cancel);
        return;
    }
    // [ATTACK-BLOQUEADO] (06/09/2026) Este return e SILENCIOSO e foi a peca que
    // faltou para explicar a contradicao do log de hoje: [ALVO] disparou 77 vezes
    // (ou seja m_attackingCreature existia) enquanto [ATTACK-OUT] -- a sonda
    // dentro de sendAttack -- deu ZERO no dia inteiro. Se o pacote 0xA1 nunca sai,
    // o servidor nunca tem alvo e toda magia que exige alvo (exori ico, exori hur,
    // exori gran ico) e recusada em silencio. Sem este log nao da para saber QUAL
    // das seis condicoes do canPerformGameAction bloqueou.
    if(!canPerformGameAction() || creature == m_localPlayer) {
        static int s_bloq = 0;
        if (creature && ++s_bloq <= 40)
            g_logger.error(stdext::format(
                "[ATTACK-BLOQUEADO] #%d alvo=%u online=%d temPlayer=%d playerMorto=%d m_dead=%d "
                "temProto=%d conectado=%d ehOproprioJogador=%d",
                s_bloq, (unsigned)creature->getId(), (int)m_online, (int)(m_localPlayer != nullptr),
                (int)(m_localPlayer && m_localPlayer->isDead()), (int)m_dead,
                (int)(m_protocolGame != nullptr),
                (int)(m_protocolGame && m_protocolGame->isConnected()),
                (int)(creature == m_localPlayer)));
        return;
    }

    // cancel when attacking again
    if(creature && creature == m_attackingCreature)
        creature = nullptr;

    if(creature && isFollowing())
        cancelFollow();

    setAttackingCreature(creature);
    m_localPlayer->stopAutoWalk();

    if(m_protocolVersion >= 963) {
        if(creature)
            m_seq = creature->getId();
    } else
        m_seq++;

    if(!cancel)
        m_protocolGame->sendAttack(creature ? creature->getId() : 0, m_seq);
}

void Game::follow(CreaturePtr creature)
{
    if (m_online && !m_protocolGame) {
        if (creature == m_localPlayer) return;
        if (creature && creature == m_followingCreature) creature = nullptr; // toggle
        if (creature && isAttacking()) cancelAttack();
        setFollowingCreature(creature);
        if (m_localPlayer) m_localPlayer->stopAutoWalk();
        g_stateDecoder.sendFollow(creature);
        return;
    }
    m_denyBotCall = false;
    if (!canPerformGameAction() || creature == m_localPlayer) {
        m_denyBotCall = true;
        return;
    }

    // cancel when following again
    if(creature && creature == m_followingCreature)
        creature = nullptr;

    if(creature && isAttacking())
        cancelAttack();

    setFollowingCreature(creature);
    m_localPlayer->stopAutoWalk();

    if(m_protocolVersion >= 963) {
        if(creature)
            m_seq = creature->getId();
    } else
        m_seq++;

    m_protocolGame->sendFollow(creature ? creature->getId() : 0, m_seq);
    m_denyBotCall = true;
}

void Game::cancelAttackAndFollow()
{
    if(!canPerformGameAction())
        return;

    if(isFollowing())
        setFollowingCreature(nullptr);
    if(isAttacking())
        setAttackingCreature(nullptr);

    m_localPlayer->stopAutoWalk();

    m_protocolGame->sendCancelAttackAndFollow();

    g_lua.callGlobalField("g_game", "onCancelAttackAndFollow");
}

void Game::talk(const std::string& message)
{
    if(!canPerformGameAction() || message.empty())
        return;

    talkChannel(Otc::MessageSay, 0, message);
}

void Game::talkChannel(Otc::MessageMode mode, int channelId, const std::string& message)
{
    if (m_online && !m_protocolGame) { if(!message.empty()) g_stateDecoder.sendTalk((int)mode, channelId, message); return; }
    if(!canPerformGameAction() || message.empty())
        return;

    m_protocolGame->sendTalk(mode, channelId, "", message, m_localPlayer->getPosition(), m_localPlayer->getDirection());
}

void Game::talkPrivate(Otc::MessageMode mode, const std::string& receiver, const std::string& message)
{
    if(!canPerformGameAction() || receiver.empty() || message.empty())
        return;
    m_protocolGame->sendTalk(mode, 0, receiver, message, m_localPlayer->getPosition(), m_localPlayer->getDirection());
}

void Game::openPrivateChannel(const std::string& receiver)
{
    if(!canPerformGameAction() || receiver.empty())
        return;
    m_protocolGame->sendOpenPrivateChannel(receiver);
}

void Game::requestChannels()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRequestChannels();
}

void Game::joinChannel(int channelId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendJoinChannel(channelId);
}

void Game::leaveChannel(int channelId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendLeaveChannel(channelId);
}

void Game::closeNpcChannel()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendCloseNpcChannel();
}

void Game::openOwnChannel()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendOpenOwnChannel();
}

void Game::inviteToOwnChannel(const std::string& name)
{
    if(!canPerformGameAction() || name.empty())
        return;
    m_protocolGame->sendInviteToOwnChannel(name);
}

void Game::excludeFromOwnChannel(const std::string& name)
{
    if(!canPerformGameAction() || name.empty())
        return;
    m_protocolGame->sendExcludeFromOwnChannel(name);
}

void Game::partyInvite(int creatureId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendInviteToParty(creatureId);
}

void Game::partyJoin(int creatureId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendJoinParty(creatureId);
}

void Game::partyRevokeInvitation(int creatureId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRevokeInvitation(creatureId);
}

void Game::partyPassLeadership(int creatureId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendPassLeadership(creatureId);
}

void Game::partyLeave()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendLeaveParty();
}

void Game::partyShareExperience(bool active)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendShareExperience(active);
}

void Game::requestOutfit()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRequestOutfit();
}

void Game::changeOutfit(const Outfit& outfit)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendChangeOutfit(outfit);
}

void Game::addVip(const std::string& name)
{
    if(!canPerformGameAction() || name.empty())
        return;
    m_protocolGame->sendAddVip(name);
}

void Game::removeVip(int playerId)
{
    if(!canPerformGameAction())
        return;

    auto it = m_vips.find(playerId);
    if(it == m_vips.end())
        return;
    m_vips.erase(it);
    m_protocolGame->sendRemoveVip(playerId);
}

void Game::editVip(int playerId, const std::string& description, int iconId, bool notifyLogin)
{
    if(!canPerformGameAction())
        return;

    auto it = m_vips.find(playerId);
    if(it == m_vips.end())
        return;

    std::get<2>(m_vips[playerId]) = description;
    std::get<3>(m_vips[playerId]) = iconId;
    std::get<4>(m_vips[playerId]) = notifyLogin;

    if(getFeature(Otc::GameAdditionalVipInfo))
        m_protocolGame->sendEditVip(playerId, description, iconId, notifyLogin);
}

void Game::setChaseMode(Otc::ChaseModes chaseMode)
{
    if(!canPerformGameAction())
        return;
    if(m_chaseMode == chaseMode)
        return;
    m_chaseMode = chaseMode;
    m_protocolGame->sendChangeFightModes(m_fightMode, m_chaseMode, m_safeFight, m_pvpMode);
    g_lua.callGlobalField("g_game", "onChaseModeChange", chaseMode);
}

void Game::setFightMode(Otc::FightModes fightMode)
{
    if(!canPerformGameAction())
        return;
    if(m_fightMode == fightMode)
        return;
    m_fightMode = fightMode;
    m_protocolGame->sendChangeFightModes(m_fightMode, m_chaseMode, m_safeFight, m_pvpMode);
    g_lua.callGlobalField("g_game", "onFightModeChange", fightMode);
}

void Game::setSafeFight(bool on)
{
    if(!canPerformGameAction())
        return;
    if(m_safeFight == on)
        return;
    m_safeFight = on;
    m_protocolGame->sendChangeFightModes(m_fightMode, m_chaseMode, m_safeFight, m_pvpMode);
    g_lua.callGlobalField("g_game", "onSafeFightChange", on);
}

void Game::setPVPMode(Otc::PVPModes pvpMode)
{
    if(!canPerformGameAction())
        return;
    if(!getFeature(Otc::GamePVPMode))
        return;
    if(m_pvpMode == pvpMode)
        return;
    m_pvpMode = pvpMode;
    m_protocolGame->sendChangeFightModes(m_fightMode, m_chaseMode, m_safeFight, m_pvpMode);
    g_lua.callGlobalField("g_game", "onPVPModeChange", pvpMode);
}

void Game::setUnjustifiedPoints(UnjustifiedPoints unjustifiedPoints)
{
    if(!canPerformGameAction())
        return;
    if(!getFeature(Otc::GameUnjustifiedPoints))
        return;
    if(m_unjustifiedPoints == unjustifiedPoints)
        return;

    m_unjustifiedPoints = unjustifiedPoints;
    g_lua.callGlobalField("g_game", "onUnjustifiedPointsChange", unjustifiedPoints);
}

void Game::setOpenPvpSituations(int openPvpSituations)
{
    if(!canPerformGameAction())
        return;
    if(m_openPvpSituations == openPvpSituations)
        return;

    m_openPvpSituations = openPvpSituations;
    g_lua.callGlobalField("g_game", "onOpenPvpSituationsChange", openPvpSituations);
}


void Game::inspectNpcTrade(const ItemPtr& item)
{
    if(!canPerformGameAction() || !item)
        return;
    m_protocolGame->sendInspectNpcTrade(item->getId(), item->getCount());
}

void Game::buyItem(const ItemPtr& item, int amount, bool ignoreCapacity, bool buyWithBackpack)
{
    if(!canPerformGameAction() || !item)
        return;
    m_protocolGame->sendBuyItem(item->getId(), item->getCountOrSubType(), amount, ignoreCapacity, buyWithBackpack);
}

void Game::sellItem(const ItemPtr& item, int amount, bool ignoreEquipped)
{
    if(!canPerformGameAction() || !item)
        return;
    m_protocolGame->sendSellItem(item->getId(), item->getCountOrSubType(), amount, ignoreEquipped);
}

void Game::closeNpcTrade()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendCloseNpcTrade();
}

void Game::requestTrade(const ItemPtr& item, const CreaturePtr& creature)
{
    if(!canPerformGameAction() || !item || !creature)
        return;
    m_protocolGame->sendRequestTrade(item->getPosition(), item->getId(), item->getStackPos(), creature->getId());
}

void Game::inspectTrade(bool counterOffer, int index)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendInspectTrade(counterOffer, index);
}

void Game::acceptTrade()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendAcceptTrade();
}

void Game::rejectTrade()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRejectTrade();
}

void Game::editText(uint id, const std::string& text)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendEditText(id, text);
}

void Game::editList(uint id, int doorId, const std::string& text)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendEditList(id, doorId, text);
}

void Game::openRuleViolation(const std::string& reporter)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendOpenRuleViolation(reporter);
}

void Game::closeRuleViolation(const std::string& reporter)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendCloseRuleViolation(reporter);
}

void Game::cancelRuleViolation()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendCancelRuleViolation();
}

void Game::reportBug(const std::string& comment)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendBugReport(comment);
}

void Game::reportRuleViolation(const std::string& target, int reason, int action, const std::string& comment, const std::string& statement, int statementId, bool ipBanishment)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRuleViolation(target, reason, action, comment, statement, statementId, ipBanishment);
}

void Game::debugReport(const std::string& a, const std::string& b, const std::string& c, const std::string& d)
{
    m_protocolGame->sendDebugReport(a, b, c, d);
}

// ---- RubinOT: forge e recursos -------------------------------------------
void Game::requestResource(int tipo)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotRequestResource((uint8)tipo);
}

void Game::bestiaryOverview(int tipo, const std::string& nome)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotBestiaryOverview((uint8)tipo, nome);
}

void Game::openCyclopedia()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotOpenCyclopedia();
}

// vocacao chega como double de proposito: a UI manda 0xFFFFFFFF ("todas"), que
// NAO cabe em int -- com int o valor virava 2147483647 e o servidor podia
// recusar o filtro (medido no log: vocacao=2147483647).
// tiposPvp e o 7o argumento do lua (highscores.lua:331..352): os checkboxes de
// World Type, como ids decimais separados por virgula ("", "1", "1,3"). Ele
// FALTAVA aqui, e o luabinder descarta argumento sobrando em silencio
// (luabinder.h:93-99, pop() do topo) -- entao o campo nunca chegava ao fio e o
// servidor lia o u16 da pagina como tamanho de string, engolia o porPagina como
// conteudo e respondia com filtros de lixo (dois pedidos iguais voltaram com
// 5 e com 30 entradas). A chamada de 6 args de show() (:191) continua valida:
// o binder empurra nil e o cast de string devolve "".
void Game::highscore(int acao, int categoria, double vocacao, const std::string& mundo, int pagina, int porPagina, const std::string& tiposPvp)
{
    if(!canPerformGameAction())
        return;
    g_logger.error(stdext::format(
        "[HIGHSCORE] enviando pedido: acao=%d categoria=%d vocacao=%u mundo='%s' pvp='%s' pagina=%d/%d",
        acao, categoria, (unsigned)vocacao, mundo.c_str(), tiposPvp.c_str(), pagina, porPagina));
    m_protocolGame->sendRubinotHighscores((uint8)acao, (uint8)categoria, (uint32)vocacao,
                                          mundo, tiposPvp, (uint16)pagina, (uint8)porPagina);
}

// [PROFICIENCY] Os dois opcodes da evolucao de arma NAO foram mapeados ainda --
// nao ha captura nem RE deles. Chutar numero aqui mandaria lixo para o servidor,
// entao registro e nao envio: a janela abre e mostra os dados locais, e as acoes
// ficam inertes ate o opcode ser capturado.
// [PROFICIENCY] Estes dois eram stubs porque o opcode nao estava mapeado. Agora
// esta: 0xB3, com o byte lido direto do binario -- em rubinot_dx_current.exe o
// VA 0x14087B026 traz `C6 44 18 64 B3` dentro de Game::sendWeaponProficiencyAction
// e o 0x14087B1AE o mesmo dentro do Apply, com a sub-acao 3 em 0x14087B1DE.
// O build antigo concorda.
//
// acao: 0 = pedir dados de UM item, 1 = pedir todos, 2 = RESETAR os perks.
// O 2 apaga perks investidos no servidor -- ele so chega aqui pelo botao Reset
// da janela, que e uma acao explicita do jogador.
void Game::sendWeaponProficiencyAction(int acao, int itemId)
{
    if(!canPerformGameAction())
        return;
    g_logger.error(stdext::format("[PROFICIENCY] enviando acao=%d item=%d", acao, itemId));
    m_protocolGame->sendRubinotWeaponProficiencyAction((uint8)acao, (uint32)itemId);
}

void Game::sendWeaponProficiencyApply(int itemId, const std::map<int, int>& perks)
{
    if(!canPerformGameAction())
        return;
    g_logger.error(stdext::format("[PROFICIENCY] enviando apply item=%d perks=%d",
        itemId, (int)perks.size()));
    m_protocolGame->sendRubinotWeaponProficiencyApply((uint32)itemId, perks);
}

void Game::requestCyclopediaData(int tipo, int pagina, int entradas)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotCyclopediaData((uint8)tipo, (uint16)pagina, (uint16)entradas);
}

// [CHARM] Ainda NAO ha opcode confirmado so para "pedir os charms": os subcodes
// conhecidos do 0xE4 sao 0 unlock, 1 select, 2 remove, 3 reset -- e chutar
// "unlock" GASTARIA pontos de charm do jogador. Entao aqui nao envio nada: o
// openCyclopedia acima e o gatilho, e os dados de charm devem vir junto. Se o
// log mostrar que nao vem, este e o ponto para plugar o pedido certo.
void Game::requestCharmData()
{
    if(!canPerformGameAction())
        return;
    g_logger.info("[CHARM] requestCharmData: sem opcode dedicado confirmado -- dados devem vir do openCyclopedia");
}

void Game::bestiaryMonsterData(int raceId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotBestiaryMonsterData((uint16)raceId);
}

// A UI manda uma LISTA na busca; o protocolo aceita um texto so, entao envio o
// primeiro termo nao vazio (e o que a caixa de busca produz na pratica).
void Game::bestiarySearch(const std::vector<std::string>& termos)
{
    if(!canPerformGameAction())
        return;
    std::string t;
    for(const std::string& x : termos) { if(!x.empty()) { t = x; break; } }
    m_protocolGame->sendRubinotBestiaryOverview(1, t);
}

void Game::charmSelect(int charmId, int raceId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotCharmAction(1, (uint8)charmId, (uint16)raceId);
}

void Game::charmRemove(int charmId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotCharmAction(2, (uint8)charmId, 0);
}

void Game::requestForgeHistory()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotForgeHistory();
}

void Game::sendForgeFusion(int modo, int primeiro, int seg, int segundo, int a, int b)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotForgeFusion((uint8)modo, (uint32)primeiro, (uint8)seg,
                                           (uint32)segundo, (uint8)a, (uint8)b);
}

void Game::sendForgeTransfer(int modo, int primeiro, int seg, int segundo)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotForgeTransfer((uint8)modo, (uint32)primeiro,
                                             (uint8)seg, (uint32)segundo);
}

void Game::sendInspectionObject(int type, int itemId, int subtype)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRubinotInspectionObject((uint8)type, (uint32)itemId, (uint8)subtype);
}

void Game::forcarRedesenhoDoMapa()
{
    if(!canPerformGameAction())
        return;
    // [REDESENHO] Envia SEM depender da feature GameChangeMapAwareRange.
    //
    // Essa feature esta desligada no Cellenium de proposito (ela fazia a UI usar
    // zoom 15 sobre um range de 18x14 e sobrava faixa preta). Só que o
    // sendChangeMapAwareRange tinha um gate na MESMA feature -- entao este
    // pedido virava no-op justamente quando mais precisa: depois de um teleporte.
    //
    // Medido: no barco, o jogador salta 30 tiles, o servidor passa a mandar
    // eventos (0x6A) na area nova, mas NAO reenvia o chao -- o cliente fica com
    // os tiles do lugar antigo e a tela vira preto com criaturas flutuando.
    // Como o pedido nao custa nada e o pior caso e o servidor ignorar (era o que
    // o comentario antigo supunha), passo a enviar e MEDIR se vem 0x4B depois.
    m_protocolGame->sendChangeMapAwareRangeForcado(18, 14);
    g_logger.error("[REDESENHO] pedido de viewport enviado (aguardando 0x4B)");
}

void Game::openDailyReward()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendOpenRewardWall();
}

void Game::dailyRewardHistory()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendDailyRewardHistory();
}

void Game::dailyRewardConfirm(bool fromShrine, const std::map<uint32, uint8>& items)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendDailyRewardConfirm(fromShrine, items);
}

void Game::requestQuestLog()
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRequestQuestLog();
}

void Game::requestQuestLine(int questId)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRequestQuestLine(questId);
}

void Game::equipItem(const ItemPtr& item)
{
    if (!item || !canPerformGameAction())
        return;
    m_protocolGame->sendEquipItem(item->getId(), item->getCountOrSubType());
}

void Game::equipItemId(int itemId, int subType)
{
    if (!canPerformGameAction())
        return;
    m_protocolGame->sendEquipItem(itemId, subType);
}

void Game::mount(bool mount)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendOutfitExtensionStatus(mount ? 1 : 0);
}

void Game::setOutfitExtensions(int mount, int wings, int aura, int shader, int healthBar, int manaBar)
{
    if (!canPerformGameAction())
        return;
    m_protocolGame->sendOutfitExtensionStatus(mount, wings, aura, shader, healthBar, manaBar);
}

void Game::requestItemInfo(const ItemPtr& item, int index)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRequestItemInfo(item->getId(), item->getSubType(), index);
}

// RubinOT: escolha de vocacao na TVocationWindow.
// 1=Knight 2=Paladin 3=Sorcerer 4=Druid 5=Monk -- numeracao propria do fork,
// tirada da tabela estatica do client oficial. Nao e a do OTServ vanilla.
void Game::selectVocation(int vocationId)
{
    // As tres guardas abaixo devolvem SEM AVISO NENHUM. Isso custou uma rodada
    // inteira: clicar no botao funcionava, chamar do script nao, e nao havia
    // como saber qual delas barrava -- nem se alguma barrava. Agora cada saida
    // se identifica.
    if(!canPerformGameAction()) {
        g_logger.error(stdext::format(
            "[voc] BARRADO por canPerformGameAction (online=%d player=%d morto=%d proto=%d conectado=%d)",
            (int)m_online, (int)(bool)m_localPlayer,
            (int)(m_localPlayer && m_localPlayer->isDead()),
            (int)(bool)m_protocolGame,
            (int)(m_protocolGame && m_protocolGame->isConnected())));
        return;
    }
    if(!getFeature(Otc::GameRubinotProtocol)) {
        g_logger.error("[voc] BARRADO: GameRubinotProtocol desligada");
        return;
    }
    if(vocationId < 1 || vocationId > 5) {
        g_logger.error(stdext::format("[voc] BARRADO: id %d fora de 1..5", vocationId));
        return;
    }
    m_protocolGame->sendSelectVocation((uint8)vocationId);
}

void Game::answerModalDialog(uint32 dialog, int button, int choice)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendAnswerModalDialog(dialog, button, choice);
}

void Game::browseField(const Position& position)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendBrowseField(position);
}

void Game::seekInContainer(int cid, int index)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendSeekInContainer(cid, index);
}

void Game::buyStoreOffer(int offerId, int productType, const std::string& name)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendBuyStoreOffer(offerId, productType, name);
}

void Game::requestTransactionHistory(int page, int entriesPerPage)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRequestTransactionHistory(page, entriesPerPage);
}

void Game::requestStoreOffers(const std::string& categoryName, int serviceType)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendRequestStoreOffers(categoryName, serviceType);
}

void Game::openStore(int serviceType)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendOpenStore(serviceType);
}

void Game::transferCoins(const std::string& recipient, int amount)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendTransferCoins(recipient, amount);
}

void Game::openTransactionHistory(int entriesPerPage)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendOpenTransactionHistory(entriesPerPage);
}

void Game::preyAction(int slot, int actionType, int index)
{
    if (!canPerformGameAction())
        return;
    m_protocolGame->sendPreyAction(slot, actionType, index);
}

void Game::preyRequest()
{
    if (!canPerformGameAction())
        return;
    m_protocolGame->sendPreyRequest();
}


void Game::applyImbuement(uint8_t slot, uint32_t imbuementId, bool protectionCharm)
{
    if (!canPerformGameAction())
        return;
    m_protocolGame->sendApplyImbuement(slot, imbuementId, protectionCharm);
}

void Game::clearImbuement(uint8_t slot)
{
    if (!canPerformGameAction())
        return;
    m_protocolGame->sendClearImbuement(slot);
}

void Game::closeImbuingWindow()
{
    if (!canPerformGameAction())
        return;
    m_protocolGame->sendCloseImbuingWindow();
}

void Game::ping()
{
    if(!m_protocolGame || !m_protocolGame->isConnected())
        return;

    if(m_pingReceived != m_pingSent)
        return;

    m_denyBotCall = false;
    m_protocolGame->sendPing();
    m_denyBotCall = true;
    m_pingSent++;
    m_pingTimer.restart();
}

void Game::newPing()
{
    if(!m_protocolGame || !m_protocolGame->isConnected())
        return;

    static uint32_t pingId = 1;
    pingId += 1;
    m_newPingIds[pingId] = stdext::timer();

    m_protocolGame->sendNewPing(pingId, (int16_t)m_ping, (int16_t)g_app.getFps());
    m_newPingEvent = g_dispatcher.scheduleEvent([] {
        g_game.newPing();
    }, m_newPingDelay);
}

void Game::changeMapAwareRange(int xrange, int yrange)
{
    if(!canPerformGameAction())
        return;
    m_protocolGame->sendChangeMapAwareRange(xrange, yrange);
}

bool Game::checkBotProtection()
{
    // Trava do proprio OTCv8 contra si mesmo: com ela ligada, TODA chamada de
    // acao vinda do Lua fora de um evento de input e cancelada -- ou seja todo
    // attack/move/use do cavebot e do DucaBot. Num unico log deram 793
    // cancelamentos e nenhum bot atacava nem catava loot.
    //
    // Desligo aqui, no C++, e nao no Lua: tentei filtrar a feature no
    // parseFeatures do entergame.lua e continuaram 153 cancelamentos, ou seja
    // ela e ligada por outro caminho que eu ainda nao mapeei. Aqui nada
    // sobrescreve. O log abaixo (uma vez por sessao) registra se a feature
    // chegou ligada, para eu descobrir a origem sem ficar no palpite.
    static bool s_logged = false;
    if (!s_logged) {
        s_logged = true;
        g_logger.info(stdext::format("[botprot] feature GameBotProtection=%d (ignorada neste client)",
                                     (int)getFeature(Otc::GameBotProtection)));
    }
    return true;

    if (getFeature(Otc::GameBotProtection)) {
        // accepts calls comming from a stacktrace containing only C++ functions,
        // if the stacktrace contains a lua function, then only accept if the engine is processing an input event
        if (m_denyBotCall && g_lua.isInCppCallback() && !g_app.isOnInputEvent() && !g_dispatcher.isBotSafe()) {
            g_logger.error(g_lua.traceback("caught a lua call to a bot protected game function, the call was cancelled"));
            return false;
        }
    }

    return true;
}

bool Game::canPerformGameAction()
{
    // we can only perform game actions if we meet these conditions:
    // - the game is online
    // - the local player exists
    // - the local player is not dead
    // - we have a game protocol
    // - the game protocol is connected
    // - its not a bot action
    return m_online && m_localPlayer && !m_localPlayer->isDead() && !m_dead && m_protocolGame && m_protocolGame->isConnected() && checkBotProtection();
}

void Game::setProtocolVersion(int version)
{
    if(m_protocolVersion == version)
        return;

    if(isOnline())
        stdext::throw_exception("Unable to change protocol version while online");

    m_protocolVersion = version;

    Proto::buildMessageModesMap(version);

    g_lua.callGlobalField("g_game", "onProtocolVersionChange", version);
}

void Game::setClientVersion(int version)
{
    if(isOnline())
        stdext::throw_exception("Unable to change client version while online");

    m_clientVersion = version;
    g_lua.callGlobalField("g_game", "onClientVersionChange", version);
}

void Game::setAttackingCreature(const CreaturePtr& creature)
{
    if(creature != m_attackingCreature) {
        CreaturePtr oldCreature = m_attackingCreature;
        m_attackingCreature = creature;

        g_lua.callGlobalField("g_game", "onAttackingCreatureChange", creature, oldCreature);
    }
}

void Game::setFollowingCreature(const CreaturePtr& creature)
{
    CreaturePtr oldCreature = m_followingCreature;
    m_followingCreature = creature;

    g_lua.callGlobalField("g_game", "onFollowingCreatureChange", creature, oldCreature);
}

std::string Game::formatCreatureName(const std::string& name)
{
    std::string formatedName = name;
    if(getFeature(Otc::GameFormatCreatureName) && name.length() > 0) {
        bool upnext = true;
        for(uint i=0;i<formatedName.length();++i) {
            char ch = formatedName[i];
            if(upnext) {
                formatedName[i] = stdext::upchar(ch);
                upnext = false;
            }
            if(ch == ' ')
                upnext = true;
        }
    }
    return formatedName;
}

int Game::findEmptyContainerId()
{
    int id = 0;
    while(m_containers[id] != nullptr)
        id++;
    return id;
}

int Game::getOs()
{
    if(m_clientCustomOs >= 0)
        return m_clientCustomOs;

    if(g_app.getOs() == "windows")
        return 20;
    if(g_app.getOs() == "mac")
        return 22;
    if (g_app.getOs() == "android")
        return 23;
    if (g_app.getOs() == "ios")
        return 24;
    if (g_app.getOs() == "web")
        return 25;
    return 21; // linux
}

// Mundo BR do RubinOT = qualquer mundo RubinOT que nao seja o Cellenium (EU).
// Usado para limitar ao BR o que foi copiado do client oficial no Solarian.
bool Game::isRubinotBR()
{
    return getFeature(Otc::GameRubinotProtocol) && !m_worldName.empty() && m_worldName != "Cellenium";
}

// Abertura do client oficial no BR, byte a byte, decifrada de allpkts.pcapng
// (Solarian, 11/09/2026): 0x0F logo apos o login; ~280ms depois um lote com
// modos de luta, map aware range, quest log, item info etc. e os 4 ExtOps
// (0x14/0x10/0x1A/0x00) JUNTOS; 0xF1 ~250ms depois. So o build do 0x00 muda
// (4083 na captura -> 4087, igual ao RSA_TAIL do login).
void Game::sendRubinotBRInit()
{
    if(!m_protocolGame) return;
    auto bytes = [](const char* hex) {
        std::string out;
        for(const char* p = hex; p[0] && p[1]; p += 2) {
            auto nib = [](char c) { return (c >= 'a') ? (c - 'a' + 10) : (c - '0'); };
            out += (char)((nib(p[0]) << 4) | nib(p[1]));
        }
        return out;
    };

    m_protocolGame->sendRawBytes(bytes("0f"));
    g_logger.info("[RubinOT-BR] 0x0F (enter game) sent");

    g_dispatcher.scheduleEvent([this, bytes] {
        if(!m_protocolGame || !m_protocolGame->isConnected()) return;
        static const char* const burst[] = {
            "a0000100", "42130f", "321400", "91000000", "91000000", "f4", "f0",
            "d0000101", "42130f", "32100000", "321a0404006d61696e", "3200fb0f",
            "f30a590c000000ee000000004d5b000000590c000000770c000000820c000000ed00000000d30b000000953f000000530c000000",
            "f300", "f300", "f300", "f300", "f300", "f300", "f300", "f300",
            "c8110d00011300011600011700012b00013b0001780001790001ad0001b20001f000010401010f01011801011f0101210101260101",
        };
        for(const char* h : burst)
            m_protocolGame->sendRawBytes(bytes(h));
        g_logger.info("[RubinOT-BR] init burst sent (ExtOps 0x14+0x10+0x1A+0x00 BUILD=4091)");

        g_dispatcher.scheduleEvent([this, bytes] {
            if(!m_protocolGame || !m_protocolGame->isConnected()) return;
            m_protocolGame->sendRawBytes(bytes("f14700"));
        }, 250);
    }, 280);

    // 0x1C: o client oficial (nb8, Solarian, 02/10) manda UMA vez em T+412s,
    // ~11s antes do kick 0x18 motivo=4 que o WASM leva em ~423s. Bytes exatos
    // da captura; o significado do u32 (0x6f88) ainda nao e conhecido.
    m_rubinotBRSendHB = g_dispatcher.scheduleEvent([this, bytes] {
        if(!m_protocolGame || !m_protocolGame->isConnected()) return;
        m_protocolGame->sendRawBytes(bytes("321c00886f0000"));
        g_logger.info("[RubinOT-BR] ExtOp 0x1C sent (T+412s)");
    }, 412000);
}
