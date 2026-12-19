/*
 * StateBridge — Fase 0 (SPIKE) do streaming híbrido SSP. Ver memória
 * [[hybrid-ssp-client-render]].
 *
 * RELAY (client nativo headless já logado no RubinOT): captura na FRONTEIRA
 * SEMÂNTICA (pós-parse) as mutações de estado causadas pelo servidor, serializa
 * num batch binário SSP/0 e envia por TCP (bridge Node → browser WS). Recebe de
 * volta ações (ACT_WALK) e as executa via g_game (que fala o wire real).
 *
 * Gate: só liga quando FARM_RELAY=1 (m_enabled). No-op em qualquer outro build.
 * m_active é ligado por StateBridgeScope RAII só DURANTE ProtocolGame::parseMessage
 * (captura só o autoritativo do servidor, não o prewalk/predição local). O batch
 * acumulado é enviado no fim do scope (um frame por mensagem do servidor).
 */
#ifndef STATEBRIDGE_H
#define STATEBRIDGE_H

#include "declarations.h"
#include "position.h"
#include <string>
#include <vector>

class Outfit;
class Creature;

class StateBridge
{
public:
    void init();                        // lê env FARM_RELAY, abre o servidor TCP
    bool enabled() const { return m_enabled; }
    void setActive(bool a) { m_active = a; }
    bool active() const { return m_active && m_enabled; }

    // fim do parse de UMA mensagem: envia o batch acumulado
    void flushBatch();

    // quando um browser conecta: manda o estado atual (câmera + mapa + criaturas)
    void sendSnapshot();

    // emite TODO o estado do jogador (stats+skills+speed) lendo os getters.
    // Chamado no snapshot e no fim de cada parse de stats do jogador (live update).
    void emitPlayerState();

    // Métodos-costura (chamados de dentro de Map/etc. quando active()).
    void onSetCentralPosition(const Position& pos);
    void onAddThing(const ThingPtr& thing, const Position& pos, int stackPos);
    void onRemoveThingByPos(const Position& pos, int stackPos);
    void onAddCreature(const CreaturePtr& creature);
    void onRemoveCreatureById(uint32 id);

    // --- Fase 2: cobertura DOWN completa (hooks nos setters, gated por active()) ---
    // LocalPlayer stats/skills (valores já decodificados)
    void onPlrHealth(double h, double max);
    void onPlrMana(double m, double max);
    void onPlrLevel(double l, double pct);
    void onPlrExp(double exp);
    void onPlrMagic(double ml, double pct);
    void onPlrBaseMagic(double b);
    void onPlrSkill(unsigned skill, int level, int pct);
    void onPlrBaseSkill(unsigned skill, int base);
    void onPlrFreeCap(double v);
    void onPlrTotalCap(double v);
    void onPlrSoul(double v);
    void onPlrStamina(double v);
    void onPlrRegen(double v);
    void onPlrOffTrain(double v);
    void onPlrXpBoost(double v);
    void onPlrStates(int states);
    void onPlrVocation(int voc);
    void onPlrPremium(bool p);
    void onPlrBlessings(int b);
    void onPlrSpells(const std::vector<int>& spells);
    // Creature (recebe o Creature* = this do setter)
    void onCreatureHealth(Creature* c);
    void onCreatureMana(Creature* c, int manaPct);
    void onCreatureOutfit(Creature* c);
    void onCreatureSpeed(Creature* c);
    void onCreatureDirection(Creature* c);
    void onCreatureSkull(Creature* c, int v);
    void onCreatureShield(Creature* c, int v);
    void onCreatureEmblem(Creature* c, int v);
    void onCreatureType(Creature* c, int v);
    void onCreatureIcon(Creature* c, int v);
    void onCreatureLight(Creature* c);
    void onCreaturePassable(Creature* c, bool v);
    void onCreatureWalk(Creature* c, const Position& oldPos, const Position& newPos);
    // Inventário / ping / luz de mundo / identidade do jogador
    void onInventory(int slot, const ItemPtr& item);
    void onPing(int ms);
    void onWorldLight(int intensity, int color);
    void onSetPlayer(uint32 id, const std::string& name);
    // fala/chat: reproduz a bolha + linha do console no browser
    void onTalk(const std::string& name, int level, int mode, const std::string& text, int channelId, const Position& pos);
    // containers (backpack): reproduz a janela + itens no browser
    void onContainerOpen(int id, const ItemPtr& containerItem, const std::string& name, int capacity, bool hasParent, bool isUnlocked, bool hasPages, int containerSize, int firstIndex, const std::vector<ItemPtr>& items);
    void onContainerClose(int id);
    void onContainerAddItem(int id, int slot, const ItemPtr& item);
    void onContainerUpdateItem(int id, int slot, const ItemPtr& item);
    void onContainerRemoveItem(int id, int slot, const ItemPtr& lastItem);

private:
    // serialização (append no batch corrente)
    void put8(unsigned v);
    void put16(unsigned v);
    void put32(unsigned v);
    void put64(unsigned long long v);
    void puti16(int v);
    void puti8(int v);
    void putStr(const std::string& s);
    void putStr16(const std::string& s);
    void putOutfit(const Outfit& o);
    void putItem(const ItemPtr& item);   // id + count/subtype (0,0 se nulo)

    bool m_enabled = false;
    bool m_active = false;
    bool m_inited = false;

    std::string m_batch;                // eventos serializados desta mensagem

    // volume por janela (diagnóstico de banda)
    unsigned long m_evTotal = 0, m_bytesTotal = 0;
    long long m_lastReportMs = 0;
    void maybeReport();
};

extern StateBridge g_stateBridge;

// Liga active() só durante o parse de uma mensagem do servidor e envia o batch
// ao sair (RAII: seguro a early-return/exceção).
struct StateBridgeScope {
    StateBridgeScope() { g_stateBridge.setActive(true); }
    ~StateBridgeScope() { g_stateBridge.setActive(false); g_stateBridge.flushBatch(); }
};

#endif
