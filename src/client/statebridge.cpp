/*
 * StateBridge — ver statebridge.h. Serializa a fronteira semântica em SSP/0 e
 * transporta por TCP (bridge Node → browser WS). SPIKE / código descartável.
 *
 * Wire:
 *   DOWN (relay→browser): [u32 batchLen][ eventos ... ]  (um frame por msg do servidor)
 *     ev = [u8 op] + payload:
 *       1 CENTRAL : u16 x, u16 y, u8 z
 *       2 ADDITEM : u32 id, u16 x, u16 y, u8 z, i16 stack, u16 count
 *       3 ADDCRE  : u32 id, u16 x, u16 y, u8 z, i16 stack, u8 dir, u8 hp, u16 outfit, str name
 *       4 REGCRE  : u32 id, str name
 *       5 RMCRE   : u32 id
 *       6 RMPOS   : u16 x, u16 y, u8 z, i16 stack
 *       7 ADDFX   : u32 id, u16 x, u16 y, u8 z
 *   UP (browser→relay): [u32 len][u8 act][payload]
 *       1 ACT_WALK : u8 dir   -> g_game.walk(dir)
 *
 * NENHUM byte do wire RubinOT / XTEA / opcode / serial cruza aqui — só estado.
 * O transporte asio só existe no relay NATIVO; no WASM o StateBridge é inerte
 * (FARM_RELAY nunca setado), então o acceptor nem é compilado.
 */
#include "statebridge.h"
#include "thing.h"
#include "creature.h"
#include "item.h"
#include "game.h"
#include "map.h"
#include "tile.h"
#include "outfit.h"
#include "localplayer.h"
#include "container.h"
#include "const.h"
#include <framework/net/declarations.h>
#include <framework/core/logger.h>
#include <framework/core/clock.h>
#include <cstdlib>
#include <memory>
#include <vector>

StateBridge g_stateBridge;

// ---- opcodes ----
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

static bool s_clientUp = false;   // existe nos dois builds (referenciado em report)

#ifndef __EMSCRIPTEN__
extern asio::io_service g_ioService;

static asio::ip::tcp::acceptor* s_acceptor = nullptr;
static std::shared_ptr<asio::ip::tcp::socket> s_sock;
static uint8_t s_rtmp[2048];
static std::vector<uint8_t> s_rbuf;   // acumula bytes de ACT

static void doAccept();
static void startRead();

// reconstrói um thing a partir da identidade enviada pelo browser
static ThingPtr readThingRelay(const uint8_t*& q, const uint8_t* end)
{
    if (q >= end) return nullptr;
    uint8_t kind = *q++;
    if (kind == 0) { // criatura por id
        if (q+4 > end) return nullptr;
        uint32 id = q[0]|(q[1]<<8)|(q[2]<<16)|((unsigned)q[3]<<24); q+=4;
        return g_map.getCreatureById(id);
    }
    if (kind == 1) { // tile-thing (pos + id + stackpos)
        if (q+8 > end) return nullptr;
        unsigned x=q[0]|(q[1]<<8), y=q[2]|(q[3]<<8), z=q[4]; unsigned id=q[5]|(q[6]<<8); unsigned stack=q[7]; q+=8;
        (void)id;
        if (x == 0xFFFF) {
            if (y & 0x40) { // item dentro de um container: y = 0x40|containerId, z = slot
                ContainerPtr cont = g_game.getContainer((int)(y - 0x40));
                return cont ? cont->getItem((int)z) : ThingPtr();
            }
            LocalPlayerPtr lp = g_game.getLocalPlayer(); // item de inventário (virtual)
            return lp ? lp->getInventoryItem((Otc::InventorySlot)y) : ThingPtr();
        }
        TilePtr tile = g_map.getTile(Position((uint16)x,(uint16)y,(uint8)z));
        return tile ? tile->getThing(stack) : ThingPtr();
    }
    return nullptr; // kind 2 = nulo
}

static void dispatchAct(const uint8_t* p, uint32_t len)
{
    if (len < 1) return;
    const uint8_t* q = p; const uint8_t* end = p + len;
    uint8_t act = *q++;
    auto r8  = [&](){ return q<end ? *q++ : 0u; };
    auto r16 = [&]()->unsigned{ unsigned v=(q+2<=end)?(q[0]|(q[1]<<8)):0; q+=2; return v; };
    auto r32 = [&]()->unsigned{ unsigned v=(q+4<=end)?(q[0]|(q[1]<<8)|(q[2]<<16)|((unsigned)q[3]<<24)):0; q+=4; return v; };
    // lê Position em ORDEM (x,y,z). NÃO usar Position(r16(),r16(),r8()) direto: a
    // ordem de avaliação de argumentos é indefinida em C++ e o gcc/clang nativo
    // avaliava ao contrário -> bytes trocados -> move ia pra posição-lixo.
    auto rpos = [&]()->Position{ unsigned px=r16(); unsigned py=r16(); unsigned pz=r8(); return Position((uint16)px,(uint16)py,(uint8)pz); };
    switch (act) {
        case ACT_WALK: { g_game.walk((Otc::Direction)r8(), true); break; }
        case ACT_TURN: { g_game.turn((Otc::Direction)r8()); break; }
        case ACT_STOP: { g_game.stop(); break; }
        case ACT_AUTOWALK: {
            Position s = rpos();
            unsigned n=r8(); std::vector<Otc::Direction> dirs;
            for(unsigned i=0;i<n;i++) dirs.push_back((Otc::Direction)r8());
            g_game.autoWalk(dirs, s); break;
        }
        case ACT_LOOK:   { ThingPtr t=readThingRelay(q,end); if(t) g_game.look(t); break; }
        case ACT_USE:    { ThingPtr t=readThingRelay(q,end); if(t) g_game.use(t); break; }
        case ACT_USEWITH:{ ThingPtr f=readThingRelay(q,end); ThingPtr to=readThingRelay(q,end); int sub=r16();
                           if(f && f->isItem() && to) g_game.useWith(f->static_self_cast<Item>(), to, sub); break; }
        case ACT_ATTACK: { uint32 id=r32(); bool cancel=r8()!=0; g_game.attack(g_map.getCreatureById(id), cancel); break; }
        case ACT_FOLLOW: { uint32 id=r32(); g_game.follow(g_map.getCreatureById(id)); break; }
        case ACT_ROTATE: { ThingPtr t=readThingRelay(q,end); if(t) g_game.rotate(t); break; }
        case ACT_MOVE:   { ThingPtr t=readThingRelay(q,end); Position to=rpos(); int cnt=r16(); if(t) g_game.move(t,to,cnt); break; }
        case ACT_TALK:   { int mode=r8(); int ch=r16(); unsigned tl=r16(); std::string txt; if(q+tl<=end){ txt.assign((const char*)q, tl); q+=tl; } g_game.talkChannel((Otc::MessageMode)mode, ch, txt); break; }
        case ACT_OPEN:   { ThingPtr t=readThingRelay(q,end); int prev=(int)(int16_t)r16();
                           ContainerPtr pc = prev>=0 ? g_game.getContainer(prev) : nullptr;
                           if(t && t->isItem()) g_game.open(t->static_self_cast<Item>(), pc); break; }
        case ACT_CLOSE:  { int cid=(int)r8(); ContainerPtr c=g_game.getContainer(cid); if(c) g_game.close(c); break; }
        case ACT_UPCONTAINER: { int cid=(int)r8(); ContainerPtr c=g_game.getContainer(cid); if(c) g_game.openParent(c); break; }
        default: break;
    }
}

static void startRead()
{
    auto sock = s_sock;
    if (!sock) return;
    sock->async_read_some(asio::buffer(s_rtmp, sizeof(s_rtmp)),
        [sock](const boost::system::error_code& ec, std::size_t n) {
            if (sock != s_sock) return;             // socket substituido por conexao nova
            if (ec) { s_clientUp = false; return; } // doAccept segue aceitando em loop
            s_rbuf.insert(s_rbuf.end(), s_rtmp, s_rtmp + n);
            for (;;) {
                if (s_rbuf.size() < 4) break;
                uint32_t len = s_rbuf[0] | (s_rbuf[1]<<8) | (s_rbuf[2]<<16) | (s_rbuf[3]<<24);
                if (len == 0 || len > 65536) { s_rbuf.clear(); break; }
                if (s_rbuf.size() < 4 + len) break;
                dispatchAct(s_rbuf.data() + 4, len);
                s_rbuf.erase(s_rbuf.begin(), s_rbuf.begin() + 4 + len);
            }
            startRead();
        });
}

static void doAccept()
{
    if (!s_acceptor) return;
    auto sock = std::make_shared<asio::ip::tcp::socket>(g_ioService);
    s_acceptor->async_accept(*sock, [sock](const boost::system::error_code& ec) {
        if (!ec) {
            // reconexao limpa: o cliente MAIS NOVO vence (solta o antigo)
            if (s_sock && s_sock != sock) { boost::system::error_code ig; s_sock->close(ig); }
            s_sock = sock; s_clientUp = true; s_rbuf.clear();
            g_logger.error("[SSP] cliente conectado (novo) -- enviando snapshot");
            g_stateBridge.sendSnapshot();
            startRead();
        }
        doAccept(); // SEMPRE continua aceitando (mata slot preso por conexao morta)
    });
}
#endif // !__EMSCRIPTEN__

// ---- serialização (compila nos dois; só é exercida no relay) ----
void StateBridge::put8(unsigned v)  { m_batch.push_back((char)(v & 0xFF)); }
void StateBridge::put16(unsigned v) { put8(v); put8(v>>8); }
void StateBridge::put32(unsigned v) { put8(v); put8(v>>8); put8(v>>16); put8(v>>24); }
void StateBridge::puti16(int v)     { put16((unsigned)(int16_t)v & 0xFFFF); }
void StateBridge::putStr(const std::string& s) {
    unsigned n = s.size() > 255 ? 255 : (unsigned)s.size();
    put8(n); m_batch.append(s.data(), n);
}
void StateBridge::put64(unsigned long long v) { put32((unsigned)(v & 0xFFFFFFFFull)); put32((unsigned)(v >> 32)); }
void StateBridge::puti8(int v) { put8((unsigned)(v & 0xFF)); }
void StateBridge::putStr16(const std::string& s) {
    unsigned n = s.size() > 65535 ? 65535 : (unsigned)s.size();
    put16(n); m_batch.append(s.data(), n);
}
void StateBridge::putOutfit(const Outfit& o) {
    put16(o.getId());
    put8(o.getHead()); put8(o.getBody()); put8(o.getLegs()); put8(o.getFeet()); put8(o.getAddons());
    put16(o.getMount()); put16(o.getWings()); put16(o.getAura());
    put8((unsigned)o.getCategory()); put32(o.getAuxId());
}
void StateBridge::putItem(const ItemPtr& it) {
    if(it){ put32(it->getId()); put16(it->getCountOrSubType()); }
    else  { put32(0); put16(0); }
}

// ==== Fase 2: emits de LocalPlayer (valores já decodificados) ====
void StateBridge::onPlrHealth(double h, double max){ if(!active())return; put8(OP_PLR_HEALTH); put32((unsigned)h); put32((unsigned)max); m_evTotal++; }
void StateBridge::onPlrMana(double m, double max){ if(!active())return; put8(OP_PLR_MANA); put32((unsigned)m); put32((unsigned)max); m_evTotal++; }
void StateBridge::onPlrLevel(double l, double pct){ if(!active())return; put8(OP_PLR_LEVEL); put16((unsigned)l); put8((unsigned)pct); m_evTotal++; }
void StateBridge::onPlrExp(double exp){ if(!active())return; put8(OP_PLR_EXP); put64((unsigned long long)exp); m_evTotal++; }
void StateBridge::onPlrMagic(double ml, double pct){ if(!active())return; put8(OP_PLR_MAGIC); put16((unsigned)ml); put8((unsigned)pct); m_evTotal++; }
void StateBridge::onPlrBaseMagic(double b){ if(!active())return; put8(OP_PLR_BASEMAGIC); put16((unsigned)b); m_evTotal++; }
void StateBridge::onPlrSkill(unsigned skill, int level, int pct){ if(!active())return; put8(OP_PLR_SKILL); put8(skill); put16((unsigned)level); put8((unsigned)pct); m_evTotal++; }
void StateBridge::onPlrBaseSkill(unsigned skill, int base){ if(!active())return; put8(OP_PLR_BASESKILL); put8(skill); put16((unsigned)base); m_evTotal++; }
void StateBridge::onPlrFreeCap(double v){ if(!active())return; put8(OP_PLR_FREECAP); put32((unsigned)(v*100.0)); m_evTotal++; }
void StateBridge::onPlrTotalCap(double v){ if(!active())return; put8(OP_PLR_TOTALCAP); put32((unsigned)(v*100.0)); m_evTotal++; }
void StateBridge::onPlrSoul(double v){ if(!active())return; put8(OP_PLR_SOUL); put8((unsigned)v); m_evTotal++; }
void StateBridge::onPlrStamina(double v){ if(!active())return; put8(OP_PLR_STAMINA); put16((unsigned)v); m_evTotal++; }
void StateBridge::onPlrRegen(double v){ if(!active())return; put8(OP_PLR_REGEN); put16((unsigned)v); m_evTotal++; }
void StateBridge::onPlrOffTrain(double v){ if(!active())return; put8(OP_PLR_OFFTRAIN); put16((unsigned)v); m_evTotal++; }
void StateBridge::onPlrXpBoost(double v){ if(!active())return; put8(OP_PLR_XPBOOST); put16((unsigned)v); m_evTotal++; }
void StateBridge::onPlrStates(int states){ if(!active())return; put8(OP_PLR_STATES); put32((unsigned)states); m_evTotal++; }
void StateBridge::onPlrVocation(int voc){ if(!active())return; put8(OP_PLR_VOCATION); put8((unsigned)voc); m_evTotal++; }
void StateBridge::onPlrPremium(bool p){ if(!active())return; put8(OP_PLR_PREMIUM); put8(p?1:0); m_evTotal++; }
void StateBridge::onPlrBlessings(int b){ if(!active())return; put8(OP_PLR_BLESSINGS); put16((unsigned)b); m_evTotal++; }
void StateBridge::onPlrSpells(const std::vector<int>& spells){ if(!active())return; put8(OP_PLR_SPELLS); put16((unsigned)spells.size()); for(int s : spells) put16((unsigned)s); m_evTotal++; }

// ==== emits de Creature (recebe o this do setter) ====
void StateBridge::onCreatureHealth(Creature* c){ if(!active()||!c)return; put8(OP_CRE_HEALTH); put32(c->getId()); put8(c->getHealthPercent()); m_evTotal++; }
void StateBridge::onCreatureMana(Creature* c, int manaPct){ if(!active()||!c)return; put8(OP_CRE_MANA); put32(c->getId()); puti8(manaPct); m_evTotal++; }
void StateBridge::onCreatureOutfit(Creature* c){ if(!active()||!c)return; put8(OP_CRE_OUTFIT); put32(c->getId()); putOutfit(c->getOutfit()); m_evTotal++; }
void StateBridge::onCreatureSpeed(Creature* c){ if(!active()||!c)return; put8(OP_CRE_SPEED); put32(c->getId()); put16(c->getSpeed()); put16(c->getBaseSpeed()); m_evTotal++; }
void StateBridge::onCreatureDirection(Creature* c){ if(!active()||!c)return; put8(OP_CRE_DIR); put32(c->getId()); put8((unsigned)c->getDirection()); m_evTotal++; }
void StateBridge::onCreatureSkull(Creature* c, int v){ if(!active()||!c)return; put8(OP_CRE_SKULL); put32(c->getId()); put8((unsigned)v); m_evTotal++; }
void StateBridge::onCreatureShield(Creature* c, int v){ if(!active()||!c)return; put8(OP_CRE_SHIELD); put32(c->getId()); put8((unsigned)v); m_evTotal++; }
void StateBridge::onCreatureEmblem(Creature* c, int v){ if(!active()||!c)return; put8(OP_CRE_EMBLEM); put32(c->getId()); put8((unsigned)v); m_evTotal++; }
void StateBridge::onCreatureType(Creature* c, int v){ if(!active()||!c)return; put8(OP_CRE_TYPE); put32(c->getId()); put8((unsigned)v); m_evTotal++; }
void StateBridge::onCreatureIcon(Creature* c, int v){ if(!active()||!c)return; put8(OP_CRE_ICON); put32(c->getId()); put8((unsigned)v); m_evTotal++; }
void StateBridge::onCreatureLight(Creature* c){ if(!active()||!c)return; Light l=c->getLight(); put8(OP_CRE_LIGHT); put32(c->getId()); put8(l.intensity); put8(l.color); m_evTotal++; }
void StateBridge::onCreaturePassable(Creature* c, bool v){ if(!active()||!c)return; put8(OP_CRE_PASSABLE); put32(c->getId()); put8(v?1:0); m_evTotal++; }

// ==== inventário / ping / luz de mundo ====
void StateBridge::onInventory(int slot, const ItemPtr& item){
    if(!active())return;
    put8(OP_INV_SET); put8((unsigned)slot);
    if(item){ put32(item->getId()); put16(item->getCountOrSubType()); }
    else    { put32(0); put16(0); }
    m_evTotal++;
}
void StateBridge::onPing(int ms){ if(!m_enabled)return; put8(OP_PING); put16((unsigned)(ms<0?0:ms)); m_evTotal++; }
void StateBridge::onWorldLight(int intensity, int color){ if(!active())return; put8(OP_WORLD_LIGHT); put8((unsigned)intensity); put8((unsigned)color); m_evTotal++; }
void StateBridge::onCreatureWalk(Creature* c, const Position& oldPos, const Position& newPos){
    if(!active()||!c)return;
    put8(OP_CRE_WALK); put32(c->getId());
    put16(oldPos.x); put16(oldPos.y); put8(oldPos.z);
    put16(newPos.x); put16(newPos.y); put8(newPos.z);
    m_evTotal++;
}
void StateBridge::onSetPlayer(uint32 id, const std::string& name){
    // não gated por active(): mandado no snapshot (fora do parse). Só precisa de m_enabled.
    if(!m_enabled)return; put8(OP_SETPLAYER); put32(id); putStr(name); m_evTotal++;
}
void StateBridge::onTalk(const std::string& name, int level, int mode, const std::string& text, int channelId, const Position& pos){
    if(!active())return;
    put8(OP_TALK); putStr(name); put16((unsigned)level); put8((unsigned)mode); put16((unsigned)channelId);
    bool hasPos = pos.isValid();
    put8(hasPos?1:0);
    if(hasPos){ put16(pos.x); put16(pos.y); put8(pos.z); }
    putStr16(text);
    m_evTotal++;
}
// ==== containers (backpack) ====
void StateBridge::onContainerOpen(int id, const ItemPtr& containerItem, const std::string& name, int capacity, bool hasParent, bool isUnlocked, bool hasPages, int containerSize, int firstIndex, const std::vector<ItemPtr>& items){
    if(!active())return;
    put8(OP_CONT_OPEN); put8((unsigned)id); putItem(containerItem); putStr(name); put8((unsigned)capacity);
    put8(hasParent?1:0); put8(isUnlocked?1:0); put8(hasPages?1:0);
    put16((unsigned)containerSize); put16((unsigned)firstIndex);
    unsigned n = items.size()>255?255:(unsigned)items.size(); put8(n);
    for(unsigned i=0;i<n;i++) putItem(items[i]);
    m_evTotal++;
}
void StateBridge::onContainerClose(int id){ if(!active())return; put8(OP_CONT_CLOSE); put8((unsigned)id); m_evTotal++; }
void StateBridge::onContainerAddItem(int id, int slot, const ItemPtr& item){ if(!active())return; put8(OP_CONT_ADD); put8((unsigned)id); put16((unsigned)slot); putItem(item); m_evTotal++; }
void StateBridge::onContainerUpdateItem(int id, int slot, const ItemPtr& item){ if(!active())return; put8(OP_CONT_UPDATE); put8((unsigned)id); put16((unsigned)slot); putItem(item); m_evTotal++; }
void StateBridge::onContainerRemoveItem(int id, int slot, const ItemPtr& lastItem){ if(!active())return; put8(OP_CONT_REMOVE); put8((unsigned)id); put16((unsigned)slot); putItem(lastItem); m_evTotal++; }

void StateBridge::init()
{
    if (m_inited) return;
    m_inited = true;
    const char* e = std::getenv("FARM_RELAY");
    m_enabled = (e && e[0] == '1');
    if (!m_enabled) return;

#ifndef __EMSCRIPTEN__
    int port = 8899;
    const char* pe = std::getenv("FARM_RELAY_PORT");
    if (pe && pe[0]) port = atoi(pe);
    try {
        s_acceptor = new asio::ip::tcp::acceptor(
            g_ioService, asio::ip::tcp::endpoint(asio::ip::address_v4::loopback(), port));
        doAccept();
        g_logger.error(stdext::format("[SSP] StateBridge ATIVO -- servidor TCP em 127.0.0.1:%d", port));
    } catch (const std::exception& ex) {
        g_logger.error(stdext::format("[SSP] falha ao abrir servidor: %s", ex.what()));
        m_enabled = false;
    }
#endif
}

void StateBridge::maybeReport()
{
    long long now = (long long)g_clock.millis();
    if (m_lastReportMs == 0) { m_lastReportMs = now; return; }
    if (now - m_lastReportMs >= 2000) {
        g_logger.error(stdext::format("[SSP] 2s: eventos=%lu bytes=%lu clienteUp=%d",
            m_evTotal, m_bytesTotal, (int)s_clientUp));
        m_evTotal = 0; m_bytesTotal = 0; m_lastReportMs = now;
    }
}

void StateBridge::flushBatch()
{
    // ping periódico (~1s): só o relay mede a latência real; o browser exibe.
    if (m_enabled) {
        static long long s_lastPing = 0;
        long long now = (long long)g_clock.millis();
        if (now - s_lastPing >= 1000) { s_lastPing = now; onPing(g_game.getPing()); }
    }
    if (!m_batch.empty()) {
#ifndef __EMSCRIPTEN__
        if (s_clientUp && s_sock) {
            auto frame = std::make_shared<std::string>();
            uint32_t len = (uint32_t)m_batch.size();
            frame->push_back((char)(len & 0xFF));
            frame->push_back((char)((len>>8) & 0xFF));
            frame->push_back((char)((len>>16) & 0xFF));
            frame->push_back((char)((len>>24) & 0xFF));
            frame->append(m_batch);
            asio::async_write(*s_sock, asio::buffer(*frame),
                [frame](const boost::system::error_code& ec, std::size_t){
                    if (ec) { s_clientUp = false; }
                });
        }
#endif
        m_bytesTotal += m_batch.size();
        m_batch.clear();
    }
    maybeReport();
}

#ifndef __EMSCRIPTEN__
void StateBridge::sendSnapshot()
{
    if (!m_enabled) return;
    Position center = g_map.getCentralPosition();
    if (center.x == 0 && center.y == 0) { g_logger.error("[SSP] snapshot: sem central ainda"); return; }

    setActive(true);
    // identidade do jogador PRIMEIRO (pro browser rotear os eventos do local player)
    { LocalPlayerPtr lp0 = g_game.getLocalPlayer();
      if (lp0) onSetPlayer(lp0->getId(), lp0->getName()); }
    onSetCentralPosition(center);
    // varre a área visível (±9x±7, alguns andares) e reemite cada thing/criatura
    unsigned emitted = 0;
    for (int dz = -2; dz <= 2; dz++) {
        int z = (int)center.z + dz;
        if (z < 0 || z > 15) continue;
        for (int dx = -9; dx <= 9; dx++)
        for (int dy = -7; dy <= 7; dy++) {
            Position p((uint16)(center.x + dx), (uint16)(center.y + dy), (uint8)z);
            const TilePtr& tile = g_map.getTile(p);
            if (!tile) continue;
            for (const ThingPtr& t : tile->getThings()) {
                onAddThing(t, p, -1);
                emitted++;
            }
        }
    }

    // luz do mundo (senão o browser fica no default de dia)
    Light wl = g_map.getLight();
    onWorldLight(wl.intensity, wl.color);

    // estado atual do jogador (stats + skills + speed) + inventário — popular menus de cara
    emitPlayerState();
    LocalPlayerPtr lp = g_game.getLocalPlayer();
    if (lp) {
        for (int slot = 1; slot < Otc::LastInventorySlot; slot++) {
            ItemPtr it = lp->getInventoryItem((Otc::InventorySlot)slot);
            if (it) onInventory(slot, it);
        }
    }

    // containers JÁ ABERTOS (backpack aberta no login) — senão um browser que
    // conecta depois nunca os vê (o open só era emitido no parse do 0x6E).
    for (auto& kv : g_game.getContainers()) {
        const ContainerPtr& cont = kv.second;
        if (!cont) continue;
        std::vector<ItemPtr> its;
        for (const ItemPtr& it : cont->getItems()) its.push_back(it);
        onContainerOpen(cont->getId(), cont->getContainerItem(), cont->getName(), cont->getCapacity(),
                        cont->hasParent(), cont->isUnlocked(), cont->hasPages(), cont->getSize(), cont->getFirstIndex(), its);
    }

    setActive(false);
    flushBatch();
    g_logger.error(stdext::format("[SSP] snapshot enviado: %u things + stats/skills/inv em torno de %d,%d,%d",
        emitted, center.x, center.y, center.z));
}
#endif

void StateBridge::emitPlayerState()
{
    if (!active()) return;
    LocalPlayerPtr lp = g_game.getLocalPlayer();
    if (!lp) return;
    onPlrHealth(lp->getHealth(), lp->getMaxHealth());
    onPlrMana(lp->getMana(), lp->getMaxMana());
    onPlrLevel(lp->getLevel(), lp->getLevelPercent());
    onPlrExp(lp->getExperience());
    onPlrMagic(lp->getMagicLevel(), lp->getMagicLevelPercent());
    onPlrSoul(lp->getSoul());
    onPlrStamina(lp->getStamina());
    onPlrFreeCap(lp->getFreeCapacity());
    onPlrTotalCap(lp->getTotalCapacity());
    onPlrStates(lp->getStates());
    onPlrVocation(lp->getVocation());
    onPlrPremium(lp->isPremium());
    onPlrBlessings(lp->getBlessings());
    onPlrRegen(lp->getRegenerationTime());
    onPlrXpBoost(lp->getStoreXpBoostTime());
    for (unsigned s = 0; s <= 6; s++) { // Fist..Fishing
        onPlrSkill(s, lp->getSkillLevel(s), lp->getSkillLevelPercent(s));
        onPlrBaseSkill(s, lp->getSkillBaseLevel(s));
    }
    onCreatureSpeed(lp.get()); // velocidade do próprio player (anima o passo)
}

// ---- emits (fronteira semântica) ----
void StateBridge::onSetCentralPosition(const Position& pos)
{
    if (!active()) return;
    put8(OP_CENTRAL); put16(pos.x); put16(pos.y); put8(pos.z);
    m_evTotal++;
}

void StateBridge::onAddThing(const ThingPtr& thing, const Position& pos, int stackPos)
{
    if (!active() || !thing) return;
    if (thing->isCreature()) {
        CreaturePtr c = thing->static_self_cast<Creature>();
        put8(OP_ADDCRE); put32(c->getId());
        put16(pos.x); put16(pos.y); put8(pos.z); puti16(stackPos);
        put8((unsigned)c->getDirection()); put8(c->getHealthPercent());
        putOutfit(c->getOutfit());
        put16(c->getSpeed()); put16(c->getBaseSpeed()); // [SSP] senão getStepDuration=0 e a criatura "teleporta" o passo
        putStr(c->getName());
    } else if (thing->isItem()) {
        ItemPtr it = thing->static_self_cast<Item>();
        put8(OP_ADDITEM); put32(thing->getId());
        put16(pos.x); put16(pos.y); put8(pos.z); puti16(stackPos);
        put16(it->getCountOrSubType());
    } else {
        put8(OP_ADDFX); put32(thing->getId());
        put16(pos.x); put16(pos.y); put8(pos.z);
    }
    m_evTotal++;
}

void StateBridge::onRemoveThingByPos(const Position& pos, int stackPos)
{
    if (!active()) return;
    put8(OP_RMPOS); put16(pos.x); put16(pos.y); put8(pos.z); puti16(stackPos);
    m_evTotal++;
}

void StateBridge::onAddCreature(const CreaturePtr& creature)
{
    if (!active() || !creature) return;
    put8(OP_REGCRE); put32(creature->getId()); putStr(creature->getName());
    m_evTotal++;
}

void StateBridge::onRemoveCreatureById(uint32 id)
{
    if (!active()) return;
    put8(OP_RMCRE); put32(id);
    m_evTotal++;
}
