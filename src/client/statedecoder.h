/*
 * StateDecoder — lado BROWSER do streaming híbrido SSP (Fase 0 / SPIKE).
 * Ver [[hybrid-ssp-client-render]].
 *
 * Recebe do relay (via bridge Node → WebSocket) o stream SSP de ESTADO já
 * decodificado e reconstrói os objetos do OTClient (Creature/Item/Effect),
 * aplicando nos MESMOS métodos que o relay usou (g_map.addThing, etc.) — então
 * o render/UI reaproveitados desenham idêntico. Manda de volta ações (ACT_WALK).
 *
 * NÃO contém protocolo wire / XTEA / proxy: só sabe render + estado. No build
 * nativo os métodos são stubs (só o browser roda o decoder).
 */
#ifndef STATEDECODER_H
#define STATEDECODER_H

#include "declarations.h"
#include "position.h"
#include "const.h"
#include <map>
#include <string>
#include <vector>
#include <deque>

class StateDecoder
{
public:
    void connect(const std::string& wsUrl);   // browser: abre o WebSocket
    void onWsData(const uint8_t* data, int len); // do callback do WS: SÓ bufferiza (asyncify)
    void drain();                              // do main loop (g_dispatcher): processa frames
    void sendWalk(int direction);              // ACT_WALK -> relay
    // ações UP (mouse/menu): serializa + manda ao relay que executa via g_game
    void sendAutoWalk(const std::vector<Otc::Direction>& dirs, const Position& startPos);
    void sendTurn(int direction);
    void sendStop();
    void sendLook(const ThingPtr& thing);
    void sendUse(const ThingPtr& thing);
    void sendUseWith(const ThingPtr& fromThing, const ThingPtr& toThing, int subType);
    void sendAttack(const CreaturePtr& creature, bool cancel);
    void sendFollow(const CreaturePtr& creature);
    void sendRotate(const ThingPtr& thing);
    void sendMove(const ThingPtr& thing, const Position& toPos, int count);
    void sendTalk(int mode, int channelId, const std::string& text);
    // containers (backpack)
    void sendOpenContainer(const ItemPtr& item, int prevContainerId);
    void sendCloseContainer(int containerId);
    void sendUpContainer(int containerId);

    void setLocalPlayerId(uint32 id) { m_localId = id; }
    int getPing() const { return m_ping; }

    // autowalk local: prewalka a rota inteira paced (click anda igual ao teclado).
    void startLocalAutoWalk(const std::vector<Otc::Direction>& dirs);
    void pumpAutoWalk(uint32 gen);
    void stopLocalAutoWalk();

private:
    void applyEvent(const uint8_t*& p, const uint8_t* end);
    CreaturePtr getOrCreateCreature(uint32 id, const std::string& name);

    std::string m_wsUrl;
    std::vector<uint8_t> m_rbuf;               // reassembly de [u32 len][batch]
    std::map<uint32, CreaturePtr> m_creatures; // registro local por id
    uint32 m_localId = 0;
    int m_ping = -1;
    bool m_started = false;
    std::deque<Otc::Direction> m_autoDirs;     // passos restantes do autowalk local
    uint32 m_autoWalkGen = 0;                   // invalida pumps antigos (novo click/teleporte)
};

extern StateDecoder g_stateDecoder;

#endif
