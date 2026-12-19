/*
 * StateDecoder — ver statedecoder.h. Browser: recebe SSP e reconstrói o estado
 * no g_map reaproveitando os métodos do OTClient. SPIKE / descartável.
 */
#include "statedecoder.h"
#include "map.h"
#include "game.h"
#include "localplayer.h"
#include "creature.h"
#include "tile.h"
#include "item.h"
#include "container.h"
#include "effect.h"
#include "outfit.h"
#include "const.h"
#include "thingtype.h"
#include "luavaluecasts_client.h"
#include <framework/core/logger.h>
#include <framework/core/eventdispatcher.h>
#include <framework/luaengine/luainterface.h>
#include <cstring>

#ifdef __EMSCRIPTEN__
#include <emscripten/websocket.h>
#endif

StateDecoder g_stateDecoder;

enum {
    OP_CENTRAL=1, OP_ADDITEM=2, OP_ADDCRE=3, OP_REGCRE=4, OP_RMCRE=5, OP_RMPOS=6, OP_ADDFX=7, OP_SETPLAYER=8,
    OP_PLR_HEALTH=9, OP_PLR_MANA=10, OP_PLR_LEVEL=11, OP_PLR_EXP=12, OP_PLR_MAGIC=13, OP_PLR_BASEMAGIC=14,
    OP_PLR_SKILL=15, OP_PLR_BASESKILL=16, OP_PLR_FREECAP=17, OP_PLR_TOTALCAP=18, OP_PLR_SOUL=19, OP_PLR_STAMINA=20,
    OP_PLR_REGEN=21, OP_PLR_OFFTRAIN=22, OP_PLR_XPBOOST=23, OP_PLR_STATES=24, OP_PLR_VOCATION=25, OP_PLR_PREMIUM=26,
    OP_PLR_BLESSINGS=27, OP_PLR_SPELLS=28,
    OP_CRE_HEALTH=29, OP_CRE_MANA=30, OP_CRE_OUTFIT=31, OP_CRE_SPEED=32, OP_CRE_DIR=33,
    OP_CRE_SKULL=34, OP_CRE_SHIELD=35, OP_CRE_EMBLEM=36, OP_CRE_TYPE=37, OP_CRE_ICON=38, OP_CRE_LIGHT=39,
    OP_CRE_MARK=40, OP_CRE_PASSABLE=41,
    OP_INV_SET=42, OP_WORLD_LIGHT=48, OP_PING=51, OP_CRE_WALK=52, OP_TALK=53,
    OP_CONT_OPEN=54, OP_CONT_CLOSE=55, OP_CONT_ADD=56, OP_CONT_UPDATE=57, OP_CONT_REMOVE=58
};
enum {
    ACT_WALK=1, ACT_AUTOWALK=2, ACT_TURN=3, ACT_STOP=4, ACT_LOOK=5, ACT_USE=6, ACT_USEWITH=7,
    ACT_ATTACK=8, ACT_FOLLOW=9, ACT_ROTATE=10, ACT_MOVE=11, ACT_TALK=12,
    ACT_OPEN=13, ACT_CLOSE=14, ACT_UPCONTAINER=15
};

// ---------- leitura little-endian ----------
static unsigned rd8 (const uint8_t*& p){ return *p++; }
static unsigned rd16(const uint8_t*& p){ unsigned v=p[0]|(p[1]<<8); p+=2; return v; }
static unsigned rd32(const uint8_t*& p){ unsigned v=p[0]|(p[1]<<8)|(p[2]<<16)|((unsigned)p[3]<<24); p+=4; return v; }
static unsigned long long rd64(const uint8_t*& p){ unsigned long long lo=rd32(p); unsigned long long hi=rd32(p); return lo|(hi<<32); }
static int      rdi16(const uint8_t*& p){ return (int16_t)rd16(p); }
static int      rdi8 (const uint8_t*& p){ return (int8_t)rd8(p); }
static std::string rdstr(const uint8_t*& p){ unsigned n=rd8(p); std::string s((const char*)p,n); p+=n; return s; }
static Outfit readOutfit(const uint8_t*& p){
    Outfit o;
    o.setId(rd16(p));
    o.setHead(rd8(p)); o.setBody(rd8(p)); o.setLegs(rd8(p)); o.setFeet(rd8(p)); o.setAddons(rd8(p));
    o.setMount(rd16(p)); o.setWings(rd16(p)); o.setAura(rd16(p));
    o.setCategory((ThingCategory)rd8(p)); o.setAuxId(rd32(p));
    return o;
}
static ItemPtr readItemSD(const uint8_t*& p){ uint32 id=rd32(p); unsigned cnt=rd16(p); return id? Item::create(id,cnt) : ItemPtr(); }

#ifdef __EMSCRIPTEN__
static EMSCRIPTEN_WEBSOCKET_T s_ws = 0;
static EM_BOOL on_msg(int, const EmscriptenWebSocketMessageEvent* e, void*) {
    // ASYNCIFY: NÃO processar aqui (o processamento chama código de jogo que
    // pode dar yield). Só bufferiza; o drain() roda no main loop.
    if (!e->isText) g_stateDecoder.onWsData(e->data, (int)e->numBytes);
    return EM_TRUE;
}
static EM_BOOL on_open(int, const EmscriptenWebSocketOpenEvent*, void*) {
    g_logger.error("[SSP] WebSocket aberto (relay via bridge)");
    return EM_TRUE;
}
static EM_BOOL on_err(int, const EmscriptenWebSocketErrorEvent*, void*) {
    g_logger.error("[SSP] WebSocket erro");
    return EM_TRUE;
}
#endif

void StateDecoder::connect(const std::string& wsUrl)
{
    m_wsUrl = wsUrl;
#ifdef __EMSCRIPTEN__
    EmscriptenWebSocketCreateAttributes attrs = { m_wsUrl.c_str(), nullptr, EM_TRUE };
    s_ws = emscripten_websocket_new(&attrs);
    if (s_ws <= 0) { g_logger.error("[SSP] falha ao criar WebSocket"); return; }
    emscripten_websocket_set_onopen_callback(s_ws, nullptr, on_open);
    emscripten_websocket_set_onerror_callback(s_ws, nullptr, on_err);
    emscripten_websocket_set_onmessage_callback(s_ws, nullptr, on_msg);
    g_logger.error(stdext::format("[SSP] conectando ao relay: %s", m_wsUrl.c_str()));
#endif
    // Drena o buffer no main loop (asyncify-safe), ~60x/s.
    g_dispatcher.cycleEvent([]{ g_stateDecoder.drain(); }, 16);
}

// ---- serialização de ações UP (browser -> relay) ----
static void aput8(std::string& b, unsigned v){ b.push_back((char)(v&0xFF)); }
static void aput16(std::string& b, unsigned v){ aput8(b,v); aput8(b,v>>8); }
static void aput32(std::string& b, unsigned v){ aput8(b,v); aput8(b,v>>8); aput8(b,v>>16); aput8(b,v>>24); }
static void aputstr(std::string& b, const std::string& s){ unsigned n=s.size()>65535?65535:(unsigned)s.size(); aput16(b,n); b.append(s.data(),n); }
// identidade de um thing: [u8 kind] kind0=criatura(u32 id) kind1=tile-thing(pos+u16 id+u8 stack)
static void aputThing(std::string& b, const ThingPtr& t){
    if(t && t->isCreature()){ aput8(b,0); aput32(b,t->getId()); }
    else if(t){ aput8(b,1); Position p=t->getPosition(); aput16(b,p.x); aput16(b,p.y); aput8(b,p.z); aput16(b,t->getId()); aput8(b,(unsigned)t->getStackPos()); }
    else aput8(b,2); // nulo
}
static void sendAct(const std::string& payload){
#ifdef __EMSCRIPTEN__
    if (s_ws <= 0) return;
    std::string frame;
    uint32_t len=(uint32_t)payload.size();
    frame.push_back((char)(len&0xFF)); frame.push_back((char)((len>>8)&0xFF));
    frame.push_back((char)((len>>16)&0xFF)); frame.push_back((char)((len>>24)&0xFF));
    frame += payload;
    emscripten_websocket_send_binary(s_ws, (void*)frame.data(), frame.size());
#else
    (void)payload;
#endif
}

void StateDecoder::sendWalk(int direction){ std::string b; aput8(b,ACT_WALK); aput8(b,direction); sendAct(b); }
void StateDecoder::sendTurn(int direction){ std::string b; aput8(b,ACT_TURN); aput8(b,direction); sendAct(b); }
void StateDecoder::sendStop(){ std::string b; aput8(b,ACT_STOP); sendAct(b); }
void StateDecoder::sendAutoWalk(const std::vector<Otc::Direction>& dirs, const Position& s){
    std::string b; aput8(b,ACT_AUTOWALK); aput16(b,s.x); aput16(b,s.y); aput8(b,s.z);
    unsigned n = dirs.size()>250?250:(unsigned)dirs.size(); aput8(b,n);
    for(unsigned i=0;i<n;i++) aput8(b,(unsigned)dirs[i]);
    sendAct(b);
}
void StateDecoder::sendLook(const ThingPtr& t){ std::string b; aput8(b,ACT_LOOK); aputThing(b,t); sendAct(b); }
void StateDecoder::sendUse(const ThingPtr& t){ std::string b; aput8(b,ACT_USE); aputThing(b,t); sendAct(b); }
void StateDecoder::sendUseWith(const ThingPtr& f, const ThingPtr& to, int subType){ std::string b; aput8(b,ACT_USEWITH); aputThing(b,f); aputThing(b,to); aput16(b,(unsigned)subType); sendAct(b); }
void StateDecoder::sendAttack(const CreaturePtr& c, bool cancel){ std::string b; aput8(b,ACT_ATTACK); aput32(b, c?c->getId():0); aput8(b,cancel?1:0); sendAct(b); }
void StateDecoder::sendFollow(const CreaturePtr& c){ std::string b; aput8(b,ACT_FOLLOW); aput32(b, c?c->getId():0); sendAct(b); }
void StateDecoder::sendRotate(const ThingPtr& t){ std::string b; aput8(b,ACT_ROTATE); aputThing(b,t); sendAct(b); }
void StateDecoder::sendMove(const ThingPtr& t, const Position& toPos, int count){ std::string b; aput8(b,ACT_MOVE); aputThing(b,t); aput16(b,toPos.x); aput16(b,toPos.y); aput8(b,toPos.z); aput16(b,(unsigned)count); sendAct(b); }
void StateDecoder::sendTalk(int mode, int channelId, const std::string& text){ std::string b; aput8(b,ACT_TALK); aput8(b,(unsigned)mode); aput16(b,(unsigned)channelId); aputstr(b,text); sendAct(b); }
void StateDecoder::sendOpenContainer(const ItemPtr& item, int prevContainerId){ std::string b; aput8(b,ACT_OPEN); aputThing(b,item); aput16(b,(unsigned)(int16_t)prevContainerId); sendAct(b); }
void StateDecoder::sendCloseContainer(int containerId){ std::string b; aput8(b,ACT_CLOSE); aput8(b,(unsigned)containerId); sendAct(b); }
void StateDecoder::sendUpContainer(int containerId){ std::string b; aput8(b,ACT_UPCONTAINER); aput8(b,(unsigned)containerId); sendAct(b); }

// ---- autowalk local: prewalka a rota inteira, paced pelo stepDuration ----
// (o relay recebe ACT_AUTOWALK e confirma via OP_CENTRAL, que DRENA cada prewalk;
//  assim o click anda igual ao teclado — sem teleporte tile-a-tile.)
void StateDecoder::stopLocalAutoWalk(){ m_autoDirs.clear(); ++m_autoWalkGen; }

void StateDecoder::startLocalAutoWalk(const std::vector<Otc::Direction>& dirs){
    m_autoDirs.assign(dirs.begin(), dirs.end());
    uint32 gen = ++m_autoWalkGen;          // invalida cadeias de pump antigas
    pumpAutoWalk(gen);
}

void StateDecoder::pumpAutoWalk(uint32 gen){
    if(gen != m_autoWalkGen) return;        // um novo click/teleporte cancelou esta rota
    LocalPlayerPtr lp = g_game.getLocalPlayer();
    if(!lp || m_autoDirs.empty()) return;
    // UM passo por vez, PACED pela duração do passo. Cada preWalk INICIA uma
    // animação; prewalkar vários de uma vez CORTA as anteriores (só o último
    // anima -> teleporte). Espaçar por getStepDuration deixa cada passo animar
    // até o fim antes do próximo, igual ao andar de teclado. NÃO checamos tile no
    // g_map (num walk longo a área à frente pode não estar carregada); predição
    // errada o próprio OP_CENTRAL corrige (rubber-band).
    Otc::Direction d = m_autoDirs.front();
    uint16 dur = 100;
    if(lp->canWalk(d, true)){
        lp->preWalk(d);
        m_autoDirs.pop_front();
        uint16 sd = lp->getStepDuration(false, d);
        dur = sd < 50 ? 50 : sd;             // próximo passo só após ESTE terminar
    } // senão: fila de prewalk cheia (cap) — espera o central drenar (re-tenta 100ms)
    if(!m_autoDirs.empty())
        g_dispatcher.scheduleEvent([gen]{ g_stateDecoder.pumpAutoWalk(gen); }, dur);
}

CreaturePtr StateDecoder::getOrCreateCreature(uint32 id, const std::string& name)
{
    if (id == m_localId) {
        LocalPlayerPtr lp = g_game.getLocalPlayer();
        return lp ? lp->static_self_cast<Creature>() : nullptr;
    }
    auto it = m_creatures.find(id);
    if (it != m_creatures.end()) {
        // se a criatura foi criada por um update (OP_CRE_*) sem nome, e agora o
        // ADDCRE traz o nome, aplica-o (senão jogadores AFK ficam sem nick).
        if (!name.empty() && it->second->getName().empty()) it->second->setName(name);
        return it->second;
    }
    CreaturePtr c = CreaturePtr(new Creature);
    c->setId(id);
    if (!name.empty()) c->setName(name);
    m_creatures[id] = c;
    return c;
}

void StateDecoder::applyEvent(const uint8_t*& p, const uint8_t* end)
{
    unsigned op = rd8(p);
    switch (op) {
        case OP_SETPLAYER: {
            uint32 id = rd32(p); std::string name = rdstr(p);
            m_localId = id;
            LocalPlayerPtr lp = g_game.getLocalPlayer();
            if (lp) { lp->setId(id); lp->setName(name); }
            g_logger.error(stdext::format("[SSP] localPlayer id=%u '%s'", id, name.c_str()));
            break;
        }
        case OP_CENTRAL: {
            unsigned x=rd16(p), y=rd16(p), z=rd8(p);
            Position pos((uint16)x,(uint16)y,(uint8)z);
            LocalPlayerPtr lp = g_game.getLocalPlayer();
            if (lp) {
                Position cur = lp->getPosition();
                bool hasCur = (cur.x!=0 || cur.y!=0);
                int dx=(int)cur.x-(int)pos.x, dy=(int)cur.y-(int)pos.y;
                if(dx<0)dx=-dx; if(dy<0)dy=-dy;
                if (hasCur && cur.x==pos.x && cur.y==pos.y && cur.z==pos.z) {
                    // já está no destino (ADDCRE já moveu, ou central repetido): só câmera
                }
                else if (hasCur && cur.z==pos.z && dx<=1 && dy<=1) {
                    // PASSO ADJACENTE: move o local player como uma criatura via g_map
                    // (removeThing + allowAppearWalk + addThing). Isto AVANÇA o
                    // m_position (o addThing seta a posição) E anima via onAppear ->
                    // LocalPlayer::walk, que reconcilia o prewalk do teclado/pump.
                    // Antes eu só chamava walk(), que NÃO avança m_position -> os
                    // passos 2+ (que chegam via ADDCRE) viam posição velha e
                    // teleportavam. Este é o mesmo caminho do parseCreatureMove nativo.
                    uint16 sd = lp->getStepDuration(); if(sd < 50) sd = 250;
                    g_map.removeThing(lp);
                    lp->allowAppearWalk(sd);
                    g_map.addThing(lp, pos, -1);
                }
                else {
                    // teleporte / floor change / placement inicial
                    stopLocalAutoWalk();
                    static_cast<Creature*>(lp.get())->stopWalk();
                    if (hasCur) g_map.removeThing(lp);
                    lp->setPosition(pos);
                    g_map.addThing(lp, pos, -1);
                }
            }
            g_map.setCentralPosition(pos);
            break;
        }
        case OP_ADDITEM: {
            uint32 id=rd32(p); unsigned x=rd16(p),y=rd16(p),z=rd8(p); int st=rdi16(p); unsigned cnt=rd16(p);
            ItemPtr item = Item::create(id, cnt);
            g_map.addThing(item, Position((uint16)x,(uint16)y,(uint8)z), st);
            break;
        }
        case OP_ADDCRE: {
            uint32 id=rd32(p); unsigned x=rd16(p),y=rd16(p),z=rd8(p); int st=rdi16(p);
            unsigned dir=rd8(p), hp=rd8(p); Outfit o=readOutfit(p);
            unsigned spd=rd16(p), bspd=rd16(p); // [SSP] velocidade: sem isso getStepDuration=0 e o passo teleporta
            std::string name=rdstr(p);
            CreaturePtr c = getOrCreateCreature(id, name);
            if (c) {
                c->setOutfit(o);
                c->setDirection((Otc::Direction)dir);
                c->setHealthPercent((uint8)hp);
                if(bspd) c->setBaseSpeed(bspd);
                if(spd) c->setSpeed((uint16)spd);
                if (id == m_localId) {
                    // POSIÇÃO do local player é dirigida SÓ pelo OP_CENTRAL (move via
                    // g_map + anima). O ADDCRE aqui só atualiza atributos — se
                    // fizesse addThing, teleportaria e mataria a animação do central.
                    // (placement inicial também vem pelo central, no snapshot.)
                } else {
                    g_map.addThing(c, Position((uint16)x,(uint16)y,(uint8)z), st);
                }
            }
            break;
        }
        case OP_REGCRE: {
            uint32 id=rd32(p); std::string name=rdstr(p);
            CreaturePtr c = getOrCreateCreature(id, name);
            if (c && id != m_localId) g_map.addCreature(c);
            break;
        }
        case OP_RMCRE: {
            uint32 id=rd32(p);
            g_map.removeCreatureById(id);
            m_creatures.erase(id);
            break;
        }
        case OP_RMPOS: {
            unsigned x=rd16(p),y=rd16(p),z=rd8(p); int st=rdi16(p);
            g_map.removeThingByPos(Position((uint16)x,(uint16)y,(uint8)z), st);
            break;
        }
        case OP_ADDFX: {
            uint32 id=rd32(p); unsigned x=rd16(p),y=rd16(p),z=rd8(p);
            EffectPtr fx = EffectPtr(new Effect); fx->setId(id);
            g_map.addThing(fx, Position((uint16)x,(uint16)y,(uint8)z), -1);
            break;
        }
        // ===== Fase 2: stats do jogador =====
        case OP_PLR_HEALTH:   { double h=rd32(p),m=rd32(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setHealth(h,m); break; }
        case OP_PLR_MANA:     { double a=rd32(p),m=rd32(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setMana(a,m); break; }
        case OP_PLR_LEVEL:    { double l=rd16(p),pc=rd8(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setLevel(l,pc); break; }
        case OP_PLR_EXP:      { double e=(double)rd64(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setExperience(e); break; }
        case OP_PLR_MAGIC:    { double ml=rd16(p),pc=rd8(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setMagicLevel(ml,pc); break; }
        case OP_PLR_BASEMAGIC:{ double b=rd16(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setBaseMagicLevel(b); break; }
        case OP_PLR_SKILL:    { unsigned s=rd8(p); int l=rd16(p),pc=rd8(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setSkill((uint8_t)s,l,pc); break; }
        case OP_PLR_BASESKILL:{ unsigned s=rd8(p); int b=rd16(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setBaseSkill((uint8_t)s,b); break; }
        case OP_PLR_FREECAP:  { double v=rd32(p)/100.0; LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setFreeCapacity(v); break; }
        case OP_PLR_TOTALCAP: { double v=rd32(p)/100.0; LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setTotalCapacity(v); break; }
        case OP_PLR_SOUL:     { double v=rd8(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setSoul(v); break; }
        case OP_PLR_STAMINA:  { double v=rd16(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setStamina(v); break; }
        case OP_PLR_REGEN:    { double v=rd16(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setRegenerationTime(v); break; }
        case OP_PLR_OFFTRAIN: { double v=rd16(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setOfflineTrainingTime(v); break; }
        case OP_PLR_XPBOOST:  { double v=rd16(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setStoreXpBoostTime(v); break; }
        case OP_PLR_STATES:   { int v=(int)rd32(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setStates(v); break; }
        case OP_PLR_VOCATION: { int v=rd8(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setVocation(v); break; }
        case OP_PLR_PREMIUM:  { bool v=rd8(p)!=0; LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setPremium(v); break; }
        case OP_PLR_BLESSINGS:{ int v=rd16(p); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setBlessings(v); break; }
        case OP_PLR_SPELLS:   { unsigned n=rd16(p); std::vector<int> sp; for(unsigned i=0;i<n;i++) sp.push_back((int)rd16(p)); LocalPlayerPtr lp=g_game.getLocalPlayer(); if(lp) lp->setSpells(sp); break; }
        // ===== atributos de criatura =====
        case OP_CRE_HEALTH:  { uint32 id=rd32(p); unsigned hp=rd8(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setHealthPercent((uint8)hp); break; }
        case OP_CRE_MANA:    { uint32 id=rd32(p); int mp=rdi8(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setManaPercent((int8)mp); break; }
        case OP_CRE_OUTFIT:  { uint32 id=rd32(p); Outfit o=readOutfit(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setOutfit(o); break; }
        case OP_CRE_SPEED:   { uint32 id=rd32(p); unsigned s=rd16(p),bs=rd16(p); CreaturePtr c=getOrCreateCreature(id,""); if(c){ c->setBaseSpeed(bs); c->setSpeed((uint16)s); } break; }
        case OP_CRE_DIR:     { uint32 id=rd32(p); unsigned d=rd8(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setDirection((Otc::Direction)d); break; }
        case OP_CRE_SKULL:   { uint32 id=rd32(p); unsigned v=rd8(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setSkull((uint8)v); break; }
        case OP_CRE_SHIELD:  { uint32 id=rd32(p); unsigned v=rd8(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setShield((uint8)v); break; }
        case OP_CRE_EMBLEM:  { uint32 id=rd32(p); unsigned v=rd8(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setEmblem((uint8)v); break; }
        case OP_CRE_TYPE:    { uint32 id=rd32(p); unsigned v=rd8(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setType((uint8)v); break; }
        case OP_CRE_ICON:    { uint32 id=rd32(p); unsigned v=rd8(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setIcon((uint8)v); break; }
        case OP_CRE_LIGHT:   { uint32 id=rd32(p); Light l; l.intensity=rd8(p); l.color=rd8(p); CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setLight(l); break; }
        case OP_CRE_PASSABLE:{ uint32 id=rd32(p); bool v=rd8(p)!=0; CreaturePtr c=getOrCreateCreature(id,""); if(c) c->setPassable(v); break; }
        case OP_CRE_WALK: {
            uint32 id=rd32(p);
            unsigned ox=rd16(p),oy=rd16(p),oz=rd8(p); Position oldP((uint16)ox,(uint16)oy,(uint8)oz);
            unsigned nx=rd16(p),ny=rd16(p),nz=rd8(p); Position newP((uint16)nx,(uint16)ny,(uint8)nz);
            CreaturePtr c=getOrCreateCreature(id,"");
            if(c && id != m_localId) c->walk(oldP, newP); // o local player anda via OP_CENTRAL/prewalk
            break;
        }
        // ===== inventário / luz / ping =====
        case OP_INV_SET: {
            unsigned slot=rd8(p); uint32 id=rd32(p); unsigned cnt=rd16(p);
            LocalPlayerPtr lp=g_game.getLocalPlayer();
            if(lp){
                ItemPtr item = id? Item::create(id,cnt) : ItemPtr();
                // posição VIRTUAL do inventário (igual ao Game::processInventoryChange):
                // sem isto getPosition() é nil e abrir/mover a partir do inventário
                // manda posição-lixo pro relay -> não resolve (backpack "não abre").
                if(item) item->setPosition(Position((uint16)65535, (uint16)slot, (uint8)0));
                lp->setInventoryItem((Otc::InventorySlot)slot, item);
            }
            break;
        }
        case OP_WORLD_LIGHT: { Light l; l.intensity=rd8(p); l.color=rd8(p); g_map.setLight(l); break; }
        case OP_PING:        { unsigned ms=rd16(p); m_ping=(int)ms; break; }
        case OP_TALK: {
            std::string name=rdstr(p);
            int level=(int)rd16(p);
            unsigned mode=rd8(p);
            int channelId=(int)rd16(p);
            bool hasPos=rd8(p)!=0;
            Position pos;
            if(hasPos){ unsigned qx=rd16(p),qy=rd16(p),qz=rd8(p); pos=Position((uint16)qx,(uint16)qy,(uint8)qz); }
            unsigned tn=rd16(p); std::string text((const char*)p, tn); p+=tn;
            // reproduz idêntico ao relay: bolha sobre a cabeça + linha no console/canal
            // (mesmo corpo do Game::processTalk, que é protected — chamamos o field direto)
            g_lua.callGlobalField("g_game", "onTalk", name, level, (Otc::MessageMode)mode, text, channelId, pos);
            break;
        }
        // ===== containers (backpack): reconstrói a janela via os process* (friend de Game) =====
        case OP_CONT_OPEN: {
            int id=rd8(p); ItemPtr cit=readItemSD(p); std::string name=rdstr(p);
            int cap=rd8(p); bool hasParent=rd8(p)!=0, unlocked=rd8(p)!=0, hasPages=rd8(p)!=0;
            int size=(int)rd16(p), first=(int)rd16(p);
            unsigned nit=rd8(p); std::vector<ItemPtr> items; items.reserve(nit);
            for(unsigned i=0;i<nit;i++) items.push_back(readItemSD(p));
            g_game.processOpenContainer(id, cit, name, cap, hasParent, items, unlocked, hasPages, size, first);
            break;
        }
        case OP_CONT_CLOSE:  { int id=rd8(p); g_game.processCloseContainer(id); break; }
        case OP_CONT_ADD:    { int id=rd8(p); int slot=(int)rd16(p); ItemPtr it=readItemSD(p); g_game.processContainerAddItem(id, it, slot); break; }
        case OP_CONT_UPDATE: { int id=rd8(p); int slot=(int)rd16(p); ItemPtr it=readItemSD(p); g_game.processContainerUpdateItem(id, slot, it); break; }
        case OP_CONT_REMOVE: { int id=rd8(p); int slot=(int)rd16(p); ItemPtr last=readItemSD(p); g_game.processContainerRemoveItem(id, slot, last); break; }
        default:
            g_logger.error(stdext::format("[SSP] opcode desconhecido %u -- descartando frame", op));
            p = end; // aborta o frame
            break;
    }
}

void StateDecoder::onWsData(const uint8_t* data, int len)
{
    // Chamado do callback do WS: só acumula (asyncify — nada de código de jogo aqui).
    m_rbuf.insert(m_rbuf.end(), data, data+len);
}

void StateDecoder::drain()
{
    // Chamado por frame do main loop: processa os frames [u32 len][batch].
    for (;;) {
        if (m_rbuf.size() < 4) break;
        uint32_t flen = m_rbuf[0] | (m_rbuf[1]<<8) | (m_rbuf[2]<<16) | ((uint32_t)m_rbuf[3]<<24);
        if (flen == 0 || flen > 1u<<20) { m_rbuf.clear(); break; }
        if (m_rbuf.size() < 4 + flen) break;
        const uint8_t* p = m_rbuf.data() + 4;
        const uint8_t* end = p + flen;
        while (p < end) applyEvent(p, end);
        m_rbuf.erase(m_rbuf.begin(), m_rbuf.begin() + 4 + flen);
    }
}
