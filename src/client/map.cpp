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

#include "map.h"
#include "game.h"
#include "localplayer.h"
#include "tile.h"
#include "item.h"
#include "missile.h"
#include "statictext.h"
#include "mapview.h"
#include "minimap.h"
#include "statebridge.h"

#include <framework/core/asyncdispatcher.h>
#include <framework/core/eventdispatcher.h>
#include <framework/core/application.h>
#include <framework/util/extras.h>
#include <set>
#include <emscripten.h>

// [FLAGS-AB] (20/10/2026) Liga/desliga cada correcao de mapa para teste A/B.
// Ordem de decisao (1a que valer):
//   1. localStorage 'sd_on_<nome>' = '1' liga / '0' desliga (manual, vale p/ a aba toda);
//   2. senao, pelo NUMERO DO SLOT (?slot=N no index.html), para comparar os slots
//      lado a lado no mesmo minuto e ler a diferenca nos logs:
//        slot 0: nenhuma | slot 1: so ancora | slot 2: so poupa | slot 3: so preserva
//        slot 4+: nenhuma
//   Nomes: 'ancora' ([ANCORA-SHIFT]), 'preserva' ([SKIP-PRESERVA]), 'poupa' ([CENTRO-POUPA-TILE]).
// Medido em 20/10: com as 3 ligadas o mapa ficou com faixas pretas (FURO-VISIVEL 20-32
// celulas); com as 3 desligadas, 0. Este esquema acha qual das tres e a culpada.
static bool sdFlagLigada(const char* nome, int& cache)
{
    if (cache < 0) {
        cache = EM_ASM_INT({
            try {
                var n = UTF8ToString($0);
                var v = localStorage.getItem('sd_on_' + n);
                if (v === '1') return 1;
                if (v === '0') return 0;
                var m = /[?&]slot=(\d+)/.exec(location.search);
                var slot = m ? parseInt(m[1], 10) : -1;
                if (slot === 1) return n === 'ancora' ? 1 : 0;
                if (slot === 2) return n === 'poupa' ? 1 : 0;
                if (slot === 3) return n === 'preserva' ? 1 : 0;
                return 0;
            } catch (e) { return 0; }
        }, nome);
    }
    return cache == 1;
}


Map g_map;
TilePtr Map::m_nulltile = nullptr;

// ---------------------------------------------------------------------------
// [ANGULO-B] Contabilidade do cleanTile da descricao de mapa.
//
// cleanTile e o UNICO ponto do parse que apaga um tile INTEIRO, e ele roda em
// dois lugares da descricao: no inicio de todo setTileDescription e no ramo de
// "skip" do setFloorDescription (quando o servidor diz que o tile esta vazio).
// Se a descricao nova nao trouxer de volta uma criatura que estava naquele
// tile, ela sai da pilha mas continua em m_knownCreatures com a posicao antiga
// -- e como o 0x6D procura por (posicao, stackpos) e NUNCA por id, ela fica
// perdida para sempre. Esse e exatamente o estado "criatura fora do tile".
//
// A auditoria e DIFERIDA para o dispatcher de proposito: a varredura inteira de
// uma descricao (todos os andares, todos os tiles) acontece dentro de UMA
// chamada de parseMessage, sincrona. O evento do dispatcher so roda depois que
// a mensagem inteira foi processada -- entao "voltou" aqui significa exatamente
// "voltou na mesma descricao", que e a pergunta que se quer responder. E o mesmo
// truque que Creature::onDisappear usa para nao confundir remover+readicionar
// (andar/virar) com sumir de verdade.
//
// Leitura do log:
//   apagadas   = quantas criaturas o cleanTile tirou de tiles
//   mesmoTile  = voltaram no tile de onde sairam (redescricao normal)
//   outroTile  = voltaram em outro tile (a criatura andou durante a descricao)
//   ORFAS      = nao voltaram a lugar nenhum -> este e o numero que importa.
//                Se ORFAS ficar em 0 numa sessao com falhas de 0x6D, o
//                cleanTile esta REFUTADO como origem e a causa esta em outro
//                lugar. Se for > 0, cada linha [B-CLEAN] orfa nomeia a criatura
//                e o tile de onde ela sumiu -- e da para cruzar com o
//                "servidor disse <pos>" do [ONDE].
// ---------------------------------------------------------------------------
namespace {
    struct MapDbgCleanEntry { Position from; std::string name; };
    std::map<uint32, MapDbgCleanEntry> g_bCleanPending;
    bool g_bCleanFlushArmed = false;
    int  g_bCleanTiles      = 0; // tiles apagados pelo cleanTile
    int  g_bCleanTilesCre   = 0; // ... que tinham pelo menos uma criatura
    int  g_bCleanCre        = 0; // criaturas apagadas
    int  g_bCreBackSame     = 0; // voltaram no MESMO tile
    int  g_bCreBackElse     = 0; // voltaram em OUTRO tile
    int  g_bCreLost         = 0; // NAO voltaram: orfas
    int  g_bFlushes         = 0;

    void mapDbgCleanFlush()
    {
        g_bCleanFlushArmed = false;
        if(g_bCleanPending.empty())
            return;

        std::string det;
        int lost = 0;
        for(const auto& kv : g_bCleanPending) {
            CreaturePtr c = g_map.getCreatureById(kv.first);
            bool back = false;
            Position cp;
            if(c) {
                cp = c->getPosition();
                if(cp.isValid()) {
                    const TilePtr& t = g_map.getTile(cp);
                    back = (t && t->hasThing(c));
                }
            }
            if(back) {
                if(cp == kv.second.from) g_bCreBackSame++;
                else                     g_bCreBackElse++;
            } else {
                g_bCreLost++;
                lost++;
                if(det.size() < 300)
                    det += stdext::format("'%s'id=%u de %s (agora %s%s) ",
                        kv.second.name.c_str(), (unsigned)kv.first,
                        stdext::to_string(kv.second.from).c_str(),
                        c ? stdext::to_string(cp).c_str() : "<criatura sumiu do mapa>",
                        (c && c->isRemoved()) ? ",removed" : "");
            }
        }
        g_bCleanPending.clear();

        static int s_lostLog = 0;
        if(lost > 0 && (++s_lostLog <= 200 || (s_lostLog % 100) == 0))
            g_logger.error(stdext::format(
                "[B-CLEAN] #%d a descricao apagou %d criatura(s) e NAO trouxe de volta: %s",
                s_lostLog, lost, det.c_str()));

        if((++g_bFlushes % 200) == 0)
            g_logger.error(stdext::format(
                "[B-CLEAN] resumo: descricoes=%d tilesApagados=%d tilesComCriatura=%d "
                "apagadas=%d mesmoTile=%d outroTile=%d ORFAS=%d",
                g_bFlushes, g_bCleanTiles, g_bCleanTilesCre, g_bCleanCre,
                g_bCreBackSame, g_bCreBackElse, g_bCreLost));
    }
}

void Map::init()
{
    resetAwareRange();
    m_animationFlags |= Animation_Show;

    // LUZ DE DIA POR PADRAO -- conserta o "mapa preto apos reload".
    //
    // A struct Light nasce com intensity=0 (thingtype.h). Como Map::m_light nunca
    // e inicializado, um client recem-carregado tem getLight().intensity==0. Na
    // superficie (z<=SEA_FLOOR) o MapView usa exatamente esse valor:
    //   ambient = max(m_minimumAmbientLight*255, getLight().intensity)
    // com m_minimumAmbientLight=0.05 isso da ~13/255 -> a superficie renderiza
    // PRETA, com so as fontes de luz (o proprio jogador) visiveis. Bate pixel a
    // pixel com o print: mapa preto + minimap cheio (estrutura separada) +
    // parse LIMPO (miss=0, MAPDESC=0, [floor] 7->0 completo).
    //
    // O RubinOT manda a luz-de-mundo por broadcast de dia/noite, nao coladinho no
    // login, entao ate o primeiro broadcast a superficie fica preta. Comecar em
    // luz de dia elimina a janela preta; qualquer 0x82 que chegar sobrescreve.
    // So afeta a SUPERFICIE -- underground o MapView ignora getLight() e segue
    // escuro de proposito (cavernas).
    m_light.intensity = 250;
    m_light.color = 215;
}

void Map::terminate()
{
    clean();
}

void Map::addMapView(const MapViewPtr& mapView)
{
    m_mapViews.push_back(mapView);
}

void Map::removeMapView(const MapViewPtr& mapView)
{
    auto it = std::find(m_mapViews.begin(), m_mapViews.end(), mapView);
    if(it != m_mapViews.end())
        m_mapViews.erase(it);
}

void Map::notificateTileUpdate(const Position& pos, bool updateMinimap)
{
    if(!pos.isMapPosition())
        return;

    for(const MapViewPtr& mapView : m_mapViews)
        mapView->onTileUpdate(pos);

    if (!updateMinimap)
        return;

    if (!g_game.getFeature(Otc::GameMinimapLimitedToSingleFloor) || (m_centralPosition.z == pos.z)) {
        g_minimap.updateTile(pos, getTile(pos));
    }
}

void Map::requestVisibleTilesCacheUpdate() {
    for (const MapViewPtr& mapView : m_mapViews)
        mapView->requestVisibleTilesCacheUpdate();
}

void Map::clean()
{
    cleanDynamicThings();

    for(int i=0;i<=Otc::MAX_Z;++i)
        m_tileBlocks[i].clear();

    m_waypoints.clear();

    g_towns.clear();
    g_houses.clear();
    g_creatures.clearSpawns();
    m_tilesRect = Rect(65534, 65534, 0, 0);
}

void Map::cleanDynamicThings()
{
    for(const auto& pair : m_knownCreatures) {
        const CreaturePtr& creature = pair.second;
        removeThing(creature);
    }
    m_knownCreatures.clear();

    for(int i=0;i<=Otc::MAX_Z;++i)
        m_floorMissiles[i].clear();

    cleanTexts();
}

void Map::cleanTexts()
{
    m_animatedTexts.clear();
    m_staticTexts.clear();
}

void Map::addThing(const ThingPtr& thing, const Position& pos, int stackPos)
{
    if(!thing)
        return;

    g_stateBridge.onAddThing(thing, pos, stackPos); // [SSP] fronteira semantica

    // A criatura VOLTOU para um tile, entao ela nao esta mais despejada.
    //
    // m_unawareEvicted so tinha insert e nunca erase: uma criatura que saisse da
    // viewport e voltasse ficava marcada como despejada PARA SEMPRE. Isso e
    // perigoso porque esse conjunto e usado como prova de "o client nao ve mais
    // esta criatura" -- e uma prova que nunca expira acaba acusando criatura
    // viva. Limpar aqui e o par exato do insert: entrou em tile, esta visivel.
    if(thing->isCreature() && !m_unawareEvicted.empty())
        m_unawareEvicted.erase(thing->getId());

    if(thing->isItem() || thing->isCreature() || thing->isEffect()) {
        // (o desanexe do tile anterior -- "um thing so pode estar em um tile" --
        // e feito em Tile::addThing, ver [B-DETACH] em tile.cpp)
        const TilePtr& tile = getOrCreateTile(pos);
        if(tile)
            tile->addThing(thing, stackPos);
        else {
            // [ANGULO-A] getOrCreateTile devolve m_nulltile (nulo) quando
            // !pos.isMapPosition() -- x/y >= 65535 ou z > MAX_Z. Ate agora o
            // thing evaporava aqui SEM UMA LINHA DE LOG. Para uma criatura isso
            // e exatamente "existe no servidor, nao aparece na tela": ela ja foi
            // criada e registrada em m_knownCreatures por getCreature, so nao
            // entrou em nenhum tile.
            m_dbgAddThingNoTile++;
            g_logger.error(stdext::format(
                "[ADDTHING-NOTILE] #%d pos=%s (isMapPosition=%d) stackPos=%d creature=%d id=%u",
                m_dbgAddThingNoTile, stdext::to_string(pos).c_str(),
                (int)pos.isMapPosition(), stackPos, (int)thing->isCreature(),
                (unsigned)thing->getId()));
        }
    } else {
        if(thing->isMissile()) {
            m_floorMissiles[pos.z].push_back(thing->static_self_cast<Missile>());
        } else if(thing->isAnimatedText()) {
            // this code will stack animated texts of the same color
            AnimatedTextPtr animatedText = thing->static_self_cast<AnimatedText>();

            AnimatedTextPtr prevAnimatedText;
            bool merged = false;
			for (auto other : m_animatedTexts) {
				if (other->getPosition() == pos) {
					prevAnimatedText = other;
					if (!g_game.getFeature(Otc::GameDontMergeAnimatedText)) {
						if (other->merge(animatedText)) {
							merged = true;
							break;
						}
					}
				}
			}

            if(!merged) {
                if(prevAnimatedText) {
                    Point offset = prevAnimatedText->getOffset();
                    float t = prevAnimatedText->getTimer().ticksElapsed();
                    int y = 48 * t / (float)Otc::ANIMATED_TEXT_DURATION;
                    offset -= Point(0, y);
                    offset.y = std::min<int>(std::max<int>(0, offset.y + 12), 24);
                    animatedText->setOffset(offset);
                }
                m_animatedTexts.push_back(animatedText);
            }
        } else if(thing->isStaticText()) {
            StaticTextPtr staticText = thing->static_self_cast<StaticText>();

            bool mustAdd = true;
            for(auto other : m_staticTexts) {
                // try to combine messages
                if(other->getPosition() == pos && other->addColoredMessage(staticText->getName(), staticText->getMessageMode(), staticText->getFirstMessage())) {
                    mustAdd = false;
                    break;
                }
            }

            if(mustAdd)
                m_staticTexts.push_back(staticText);
            else
                return;
        }

        thing->setPosition(pos);
        thing->onAppear();

        if (thing->isMissile()) {
            g_lua.callGlobalField("g_map", "onMissle", thing);
        } else if (thing->isAnimatedText()) {
            AnimatedTextPtr animatedText = thing->static_self_cast<AnimatedText>();
            g_lua.callGlobalField("g_map", "onAnimatedText", thing, animatedText->getText());
        } else if (thing->isStaticText()) {
            StaticTextPtr staticText = thing->static_self_cast<StaticText>();
            g_lua.callGlobalField("g_map", "onStaticText", thing, staticText->getText());
        }
    } 

    notificateTileUpdate(pos, thing->isItem());
}

void Map::setTileSpeed(const Position& pos, uint16_t speed, uint8_t blocking) {
    const TilePtr& tile = getOrCreateTile(pos);
    if (tile)
        tile->setSpeed(speed, blocking);
}

ThingPtr Map::getThing(const Position& pos, int stackPos)
{
    if(TilePtr tile = getTile(pos))
        return tile->getThing(stackPos);
    return nullptr;
}

bool Map::removeThing(const ThingPtr& thing)
{
    if(!thing)
        return false;

    bool ret = false;
    if(thing->isMissile()) {
        MissilePtr missile = thing->static_self_cast<Missile>();
        int z = missile->getPosition().z;
        auto it = std::find(m_floorMissiles[z].begin(), m_floorMissiles[z].end(), missile);
        if(it != m_floorMissiles[z].end()) {
            m_floorMissiles[z].erase(it);
            ret = true;
        }
    } else if(thing->isAnimatedText()) {
        AnimatedTextPtr animatedText = thing->static_self_cast<AnimatedText>();
        auto it = std::find(m_animatedTexts.begin(), m_animatedTexts.end(), animatedText);
        if(it != m_animatedTexts.end()) {
            m_animatedTexts.erase(it);
            ret = true;
        }
    } else if(thing->isStaticText()) {
        StaticTextPtr staticText = thing->static_self_cast<StaticText>();
        auto it = std::find(m_staticTexts.begin(), m_staticTexts.end(), staticText);
        if(it != m_staticTexts.end()) {
            m_staticTexts.erase(it);
            ret = true;
        }
    } else if(const TilePtr& tile = thing->getTile())
        ret = tile->removeThing(thing);

    notificateTileUpdate(thing->getPosition(), thing->isItem());
    return ret;
}

bool Map::removeThingByPos(const Position& pos, int stackPos)
{
    g_stateBridge.onRemoveThingByPos(pos, stackPos); // [SSP]
    if(TilePtr tile = getTile(pos))
        return removeThing(tile->getThing(stackPos));
    return false;
}

void Map::colorizeThing(const ThingPtr& thing, const Color& color)
{
    if(!thing)
        return;

    if(thing->isItem())
        thing->static_self_cast<Item>()->setColor(color);
    else if(thing->isCreature()) {
        const TilePtr& tile = thing->getTile();
        VALIDATE(tile);

        const ThingPtr& topThing = tile->getTopThing();
        VALIDATE(topThing);

        topThing->static_self_cast<Item>()->setColor(color);
    }
}

void Map::removeThingColor(const ThingPtr& thing)
{
    if(!thing)
        return;

    if(thing->isItem())
        thing->static_self_cast<Item>()->setColor(Color::alpha);
    else if(thing->isCreature()) {
        const TilePtr& tile = thing->getTile();
        VALIDATE(tile);

        const ThingPtr& topThing = tile->getTopThing();
        VALIDATE(topThing);

        topThing->static_self_cast<Item>()->setColor(Color::alpha);
    }
}

StaticTextPtr Map::getStaticText(const Position& pos)
{
    for(auto staticText : m_staticTexts) {
        // try to combine messages
        if(staticText->getPosition() == pos)
            return staticText;
    }
    return nullptr;
}

const TilePtr& Map::createTile(const Position& pos)
{
    if(!pos.isMapPosition())
        return m_nulltile;
    if(pos.x < m_tilesRect.left())
        m_tilesRect.setLeft(pos.x);
    if(pos.y < m_tilesRect.top())
        m_tilesRect.setTop(pos.y);
    if(pos.x > m_tilesRect.right())
        m_tilesRect.setRight(pos.x);
    if(pos.y > m_tilesRect.bottom())
        m_tilesRect.setBottom(pos.y);
    TileBlock& block = m_tileBlocks[pos.z][getBlockIndex(pos)];
    return block.create(pos);
}

template <typename... Items>
const TilePtr& Map::createTileEx(const Position& pos, const Items&... items)
{
    if(!pos.isValid())
        return m_nulltile;
    const TilePtr& tile = getOrCreateTile(pos);
    auto vec = {items...};
    for(auto it : vec)
        addThing(it, pos);

    return tile;
}

const TilePtr& Map::getOrCreateTile(const Position& pos)
{
    if(!pos.isMapPosition())
        return m_nulltile;
    if(pos.x < m_tilesRect.left())
        m_tilesRect.setLeft(pos.x);
    if(pos.y < m_tilesRect.top())
        m_tilesRect.setTop(pos.y);
    if(pos.x > m_tilesRect.right())
        m_tilesRect.setRight(pos.x);
    if(pos.y > m_tilesRect.bottom())
        m_tilesRect.setBottom(pos.y);
    TileBlock& block = m_tileBlocks[pos.z][getBlockIndex(pos)];
    return block.getOrCreate(pos);
}

const TilePtr& Map::getTile(const Position& pos)
{
    if(!pos.isMapPosition())
        return m_nulltile;
    auto it = m_tileBlocks[pos.z].find(getBlockIndex(pos));
    if(it != m_tileBlocks[pos.z].end())
        return it->second.get(pos);
    return m_nulltile;
}

const TileList Map::getTiles(int floor/* = -1*/)
{
    TileList tiles;
    if(floor > Otc::MAX_Z) {
        return tiles;
    }
    else if(floor < 0) {
        // Search all floors
        for(uint8_t z = 0; z <= Otc::MAX_Z; ++z) {
            for(const auto& pair : m_tileBlocks[z]) {
                const TileBlock& block = pair.second;
                for(const TilePtr& tile : block.getTiles()) {
                    if(tile != nullptr)
                        tiles.push_back(tile);
                }
            }
        }
    }
    else {
        for(const auto& pair : m_tileBlocks[floor]) {
            const TileBlock& block = pair.second;
            for(const TilePtr& tile : block.getTiles()) {
                if(tile != nullptr)
                    tiles.push_back(tile);
            }
        }
    }
    return tiles;
}

extern unsigned g_ctxOpcode;   // definida em tile.cpp ([SEMENTE])

void Map::cleanTile(const Position& pos)
{
    // 0xE1: marcador sintetico -- cleanTile nao vem de opcode.
    const unsigned ctxAnterior = g_ctxOpcode; g_ctxOpcode = 0xE1;
    struct Restaura { unsigned& r; unsigned v; ~Restaura(){ r = v; } } _rt{ g_ctxOpcode, ctxAnterior };
    if(!pos.isMapPosition())
        return;
    auto it = m_tileBlocks[pos.z].find(getBlockIndex(pos));
    if(it != m_tileBlocks[pos.z].end()) {
        TileBlock& block = it->second;
        if(const TilePtr& tile = block.get(pos)) {
            // [ANGULO-B] anota quem esta sendo apagado ANTES de apagar. A
            // conferencia de quem voltou roda no dispatcher, ou seja, depois que
            // a descricao inteira terminou (ver comentario no topo do arquivo).
            {
                g_bCleanTiles++;
                bool hadCre = false;
                for(const ThingPtr& t : tile->getThings()) {
                    if(!t || !t->isCreature())
                        continue;
                    hadCre = true;
                    g_bCleanCre++;
                    const CreaturePtr c = t->static_self_cast<Creature>();
                    MapDbgCleanEntry e;
                    e.from = pos;
                    e.name = c->getName();
                    g_bCleanPending[c->getId()] = e;
                }
                if(hadCre)
                    g_bCleanTilesCre++;
                if(!g_bCleanFlushArmed) {
                    g_bCleanFlushArmed = true;
                    g_dispatcher.addEvent([] { mapDbgCleanFlush(); });
                }
            }

            tile->clean();
            if(tile->canErase())
                block.remove(pos);

            notificateTileUpdate(pos, false);
        }
    }
    for(auto it = m_staticTexts.begin();it != m_staticTexts.end();) {
        const StaticTextPtr& staticText = *it;
        if(staticText->getPosition() == pos && staticText->getMessageMode() == Otc::MessageNone)
            it = m_staticTexts.erase(it);
        else
            ++it;
    }

    if (!g_game.getFeature(Otc::GameMinimapLimitedToSingleFloor) || (m_centralPosition.z == pos.z)) {
        g_minimap.updateTile(pos, getTile(pos));
    }
}

void Map::setShowZone(tileflags_t zone, bool show)
{
    if(show)
        m_zoneFlags |= (uint32)zone;
    else
        m_zoneFlags &= ~(uint32)zone;
}

void Map::setShowZones(bool show)
{
    if(!show)
        m_zoneFlags = 0;
    else if(m_zoneFlags == 0)
        m_zoneFlags = TILESTATE_HOUSE | TILESTATE_PROTECTIONZONE;
}

void Map::setZoneColor(tileflags_t zone, const Color& color)
{
    if((m_zoneFlags & zone) == zone)
        m_zoneColors[zone] = color;
}

Color Map::getZoneColor(tileflags_t flag)
{
    auto it = m_zoneColors.find(flag);
    if(it == m_zoneColors.end())
        return Color::alpha;
    return it->second;
}

void Map::setForceShowAnimations(bool force)
{
    if(force) {
        if(!(m_animationFlags & Animation_Force))
            m_animationFlags |= Animation_Force;
    } else
        m_animationFlags &= ~Animation_Force;
}

bool Map::isForcingAnimations()
{
    return (m_animationFlags & Animation_Force) == Animation_Force;
}

bool Map::isShowingAnimations()
{
    return (m_animationFlags & Animation_Show) == Animation_Show;
}

void Map::setShowAnimations(bool show)
{
    if(show) {
        if(!(m_animationFlags & Animation_Show))
            m_animationFlags |= Animation_Show;
    } else
        m_animationFlags &= ~Animation_Show;
}

std::map<Position, ItemPtr> Map::findItemsById(uint16 clientId, uint32 max)
{
    std::map<Position, ItemPtr> ret;
    uint32 count = 0;
    for(uint8_t z = 0; z <= Otc::MAX_Z; ++z) {
        for(const auto& pair : m_tileBlocks[z]) {
            const TileBlock& block = pair.second;
            for(const TilePtr& tile : block.getTiles()) {
                if(unlikely(!tile || tile->isEmpty()))
                    continue;
                for(const ItemPtr& item : tile->getItems()) {
                    if(item->getId() == clientId) {
                        ret.insert(std::make_pair(tile->getPosition(), item));
                        if(++count >= max)
                            break;
                    }
                }
            }
        }
    }

    return ret;
}

void Map::addCreature(const CreaturePtr& creature)
{
    g_stateBridge.onAddCreature(creature); // [SSP]
    // A COPIA ANTIGA TEM DE SAIR DO TILE -- e a fabrica de fantasma.
    //
    // Esta funcao SOBRESCREVE a entrada do id. Quando o servidor reintroduz uma
    // criatura como "desconhecida" (0x61), o parser instancia um objeto NOVO e
    // chama isto: a partir daqui, toda busca por aquele id devolve o novo. Mas
    // o objeto ANTIGO continuava dentro do m_things de algum tile.
    //
    // O resultado e exatamente o fantasma que o Lucas descreve:
    //   - ele continua sendo DESENHADO, porque o laco de desenho percorre o
    //     m_things do tile e nao consulta o registro de ids;
    //   - ele nunca mais recebe nada. O 0x8C de vida/dano endereca por ID, e o
    //     id agora aponta para o outro objeto -- por isso "leva um dano e os
    //     outros nao mostram": os golpes seguintes vao para a copia nova;
    //   - ele nunca morre, porque o 0x6B que vira cadaver tambem chega na outra;
    //   - e ele ocupa um indice a mais na pilha do tile, deslocando todo
    //     (posicao, stackpos) dali em diante -- que e a origem da criatura
    //     errada ser removida e da troca de identidade.
    //
    // Tirar a antiga do tile e seguro por construcao, e nao por estatistica:
    // ela ja esta inalcancavel: nada no protocolo consegue endereca-la, porque
    // o unico caminho ate ela era o id, e o id agora e do objeto novo. Nao ha
    // como isto apagar criatura viva -- a viva e, por definicao, a que esta no
    // registro. E a diferenca em relacao as tres tentativas que falharam: elas
    // decidiam por tempo/silencio, isto decide por identidade.
    const auto it = m_knownCreatures.find(creature->getId());
    if(it != m_knownCreatures.end() && it->second && it->second != creature) {
        const CreaturePtr antiga = it->second;
        const TilePtr t = getTile(antiga->getPosition());
        if(t && t->hasThing(antiga)) {
            static int s_dup = 0;
            g_logger.error(stdext::format(
                "[DUP-ID] #%d id=%u '%s': objeto NOVO substituiu o antigo, que ainda "
                "estava no tile %s -- removendo a copia orfa (era fantasma garantido)",
                ++s_dup, (unsigned)antiga->getId(), antiga->getName().c_str(),
                stdext::to_string(antiga->getPosition()).c_str()));
            const Position p = antiga->getPosition();
            t->removeThing(antiga);
            notificateTileUpdate(p, false);
        }
    }

    m_knownCreatures[creature->getId()] = creature;
}

CreaturePtr Map::getCreatureById(uint32 id)
{
    auto it = m_knownCreatures.find(id);
    if(it == m_knownCreatures.end())
        return nullptr;
    return it->second;
}

void Map::removeCreatureById(uint32 id)
{
    if(id == 0)
        return;

    g_stateBridge.onRemoveCreatureById(id); // [SSP]

    // EVICTION NAO E REMOCAO DO MUNDO -- a licao que custou o dia 06/08 inteiro.
    //
    // Quem chama isto e o 0x61: quando a lista de "criaturas que o client
    // conhece" do SERVIDOR enche, ele despeja um id para abrir vaga. So isso.
    // A criatura despejada pode continuar NO MUNDO e NA TELA, e os pacotes
    // enderecados por POSICAO (0x6D/0x6B/0x6C) continuam mirando o tile dela.
    //
    // As duas versoes anteriores desta funcao erraram para lados opostos:
    //
    //   1. upstream (apagar so o id): quando o servidor REINTRODUZ a criatura
    //      por 0x61, o client nao a encontra mais por id e cria um SEGUNDO
    //      objeto. O antigo fica ancorado no tile: hp congelado (0x8C por id
    //      nao o alcanca mais), mudo, alvejavel -- o "monstro fantasma" que
    //      prendia o target. Medido em varias sessoes.
    //
    //   2. minha correcao de 10:55 (remover tambem do tile): pior. O servidor
    //      continua enderecando a criatura por posicao, e o tile do client nao
    //      a tem mais -- miss de getMappedThing foi de ~5 para 209 numa unica
    //      sessao densa, com cascata de stackpos corrompido, criaturas
    //      sumindo da tela e ate o proprio jogador desaparecendo.
    //
    // A semantica correta: NAO mexer em nada. Nem no tile, nem no dicionario.
    // Manter a entrada e seguro (e um superconjunto do cache do servidor: 0x62
    // continua funcionando, e o 0x8C por id continua ALCANCANDO a criatura
    // despejada -- o hp dela nao congela mais). E quando o 0x61 de
    // reintroducao chegar, o parse encontra o objeto por id e o REUSA (ramo
    // [DUP] no protocolgameparse) em vez de duplicar -- o addThing re-ancora e
    // o guarda [B-DETACH] tira do tile antigo se ela tiver se movido.
    //
    // Era exatamente por isso que o [DUP] nunca disparava: o erase daqui
    // apagava a entrada ANTES de o reuso poder encontra-la.
    //
    // Quem limpa de verdade continua sendo o removeUnawareThings (fora do
    // aware range) e o 0x6C (morte), ambos ja cobertos.
    static int s_evict = 0;
    if(++s_evict <= 40 || (s_evict % 200) == 0) {
        auto it = m_knownCreatures.find(id);
        g_logger.error(stdext::format(
            "[DUP] eviction #%d: servidor despejou id %u ('%s') da lista de conhecidas "
            "-- mantendo objeto e indice (nada a remover)",
            s_evict, id,
            (it != m_knownCreatures.end() && it->second) ? it->second->getName().c_str() : "?"));
    }
}

void Map::removeUnawareThings()
{
    // 0xE0: despejo por aware range -- a UNICA operacao que tira criatura de
    // um tile sem o servidor mandar. Principal suspeita da semente.
    const unsigned ctxAnterior = g_ctxOpcode; g_ctxOpcode = 0xE0;
    struct Restaura { unsigned& r; unsigned v; ~Restaura(){ r = v; } } _ru{ g_ctxOpcode, ctxAnterior };
    // remove creatures from tiles that we are not aware of anymore
    // MARGEM DE SEGURANCA (RubinOT). Medido no log: o servidor manda 0x6D/0x6C
    // para criaturas a ate dx=+11 do centro, enquanto o aware range do client e
    // L8 R9 T6 B7 (a caixa 18x14 do stream de tiles). Tudo entre 9 e 11 era
    // apagado do tile aqui -- e como o 0x6D busca por POSICAO e nunca por id, a
    // criatura ficava perdida para SEMPRE: sumia da tela e continuava atacando.
    //
    // Guardar a mais e barato e seguro: criatura fora da viewport nao e
    // desenhada, e ela ja ocupa memoria em m_knownCreatures de qualquer jeito.
    // Perder e caro e irreversivel. Por isso a margem, e nao um ajuste do
    // aware range -- mexer no aware range mudaria tambem o que o client
    // considera visivel e o que ele pede ao servidor.
    // MARGEM DESLIGADA (era 4). Eu a introduzi para impedir que criaturas a
    // dx>9 fossem descartadas enquanto o servidor ainda mandava movimento
    // delas. Mas ela guarda criaturas E tiles que o SERVIDOR ja descartou: ao
    // reintroduzi-los como novos, o client fica com copia velha e os indices de
    // stackpos divergem. Medido: as falhas subiram de ~42 para 81 depois dela, e
    // passaram a aparecer tiles sem chao e ate vazios ("6B cura RECUSADA
    // (duplicaria)" num tile [0:CRE] sem ground). Voltando ao comportamento
    // padrao do OTCv8 ate ter medida que justifique outra coisa.
    // MARGEM SEPARADA POR TIPO -- e por que a tentativa anterior falhou.
    //
    // A margem de 4 foi revertida porque UMA variavel alimentava as DUAS
    // lambdas: esta (criaturas) e keepTile (tiles). Proteger a criatura
    // protegia o tile junto, e tile velho preservado e exatamente o que faz o
    // stackpos divergir -- as falhas subiram de ~42 para 81, com tiles sem chao
    // e ate vazios. A causa da regressao eram os TILES, nao as criaturas.
    //
    // Agora as duas sao independentes: marginTile continua 0 (tiles estritos,
    // OTCv8 padrao -- nada muda no lado que regrediu) e so a criatura ganha
    // tolerancia.
    //
    // Por que 2, e nao mais: medido, o despejo errou por UM tile.
    //   [UNAWARE-RM] #4 'Winter Wolf' de 32236 31084 5 (central=32235 31091 5)
    //   top=6 exige y >= 31085; a criatura estava em 31084.
    // Margem 2 cobre o erro de borda com folga sem virar "guardar tudo".
    //
    // A assimetria justifica errar para o lado de guardar: despejar errado
    // custa a criatura PARA SEMPRE (perde a posicao, vira 65535/65535/255, e o
    // 0x6D/0x6C so enderecam por posicao -- porId=0 em todas as sessoes),
    // enquanto guardar a mais custa memoria de uma criatura que ja esta em
    // m_knownCreatures e que, fora da viewport, nem e desenhada. E o mesmo
    // raciocinio de "ABSTENCAO PURA" ja aplicado ao jogador local abaixo.
    // Por que 6, e nao 2 (o valor que eu tinha posto antes e que NAO bastou).
    //
    // Escolhi 2 olhando um unico caso que errava por 1 tile. Errado: os casos
    // reais erram por muito mais. Medido na sessao msn9ckql, com a margem 2 ja
    // ativa -- todos estes AINDA foram despejados:
    //   'Winter Wolf' de 32249 31065 5 (central=32249 31075 5) -> dy=10 vs top 6
    //   'Robert'      de 32234 31073 6 (central=32246 31069 5) -> dx=12 vs L8/R9
    //   'Deer'        de 32236 31063 5 (central=32248 31068 5) -> dx=12
    //   'Halvar'      de 32232 31096 7 (central=32232 31086 5) -> dy=10
    //
    // E a prova de que o servidor ainda as considerava vivas: a MESMA
    // 'Winter Wolf' id=1610733833 aparece no [PRESA] logo depois, hp=100,
    // "ultimoToque=A op=0x6d" -- o servidor estava movendo ela no instante em
    // que o client a jogou fora.
    //
    // Isso confirma o que o comentario acima ja dizia: a caixa do SERVIDOR e
    // maior que a do client (L8 R9 T6 B7). Para dy=10 contra top=6 e preciso
    // margem >= 4; 6 cobre os casos medidos com folga.
    //
    // O risco que fez a margem de 4 ser revertida no passado era dos TILES, e
    // ele nao existe mais: keepTile tem marginTile propria, fixa em 0.
    // 6 TAMBEM NAO BASTOU. Terceira medicao, sessao msnanra2, com margem 6 ja
    // ativa -- e as tres criaturas presas ([PRESA]) sao EXATAMENTE as mesmas
    // que aparecem aqui, correlacao 1:1:
    //   'Winter Wolf'   de 32138 31071 5 (central 32122 31073 5) -> dx=16
    //   'Silver Rabbit' de 32150 31087 5 (central 32146 31073 5) -> dy=14
    //   'Robert'        de 32234 31073 6 (central 32218 31077 5) -> dx=16
    //
    // Ja tentei 2 e 6 escolhendo pelo maior caso visto na sessao anterior, e
    // errei as duas vezes: o alcance real do servidor e maior do que qualquer
    // amostra sugeria (2 -> viu-se 10; 6 -> viu-se 16). Perseguir o maximo
    // observado e um alvo movel.
    //
    // Entao paro de perseguir: 24 nao e "o maior medido + folga", e uma caixa
    // grande o bastante para que o despejo deixe de ser o mecanismo que decide
    // se a criatura existe. O que limita a memoria de verdade nao e isto -- e o
    // 0x6C do servidor, que continua removendo criatura normalmente, e a
    // limpeza de tiles VAZIOS, que segue estrita (marginTile=0).
    //
    // A assimetria continua valendo e agora esta medida tres vezes: despejar
    // errado custa a criatura para sempre (vira fantasma renderizado com
    // hp=100); guardar a mais custa memoria de uma criatura que ja esta em
    // m_knownCreatures e que fora da viewport nem e desenhada.
    const int margin = 24;
    auto awareWithMargin = [&](const Position& pos) {
        if(isAwareOfPosition(pos)) return true;
        if(margin == 0 || !pos.isValid()) return false;
        if(pos.z != m_centralPosition.z && !(pos.z <= Otc::SEA_FLOOR && m_centralPosition.z <= Otc::SEA_FLOOR))
            return false;
        return std::abs(pos.x - m_centralPosition.x) <= m_awareRange.right + margin
            && std::abs(pos.y - m_centralPosition.y) <= m_awareRange.bottom + margin;
    };

    for(const auto& pair : m_knownCreatures) {
        const CreaturePtr& creature = pair.second;

        // NUNCA DESPEJAR O PROPRIO JOGADOR. Bug real, medido:
        //
        //   [UNAWARE-RM] #12 'Cabrito Nitro' id=269969829 de 32280 31072 7
        //                (central=32270 31074 7 aware L8 R9 T6 B7)   dx=+10 > R9
        //
        // O aware box e centrado NO PROPRIO JOGADOR, entao ele nunca pode estar
        // fora dele -- se aparecer fora, e porque m_centralPosition e a posicao
        // dele DIVERGIRAM (o servidor moveu um sem o outro). Despeja-lo nesse
        // momento e o pior desfecho possivel: ele sai da pilha do tile, e como
        // o 0x6D endereca por (posicao, stackpos) e nunca por id, TODO passo
        // dele passa a falhar. Medido: o [mv][PLAYER] sumiu do log por 7723
        // mensagens seguidas (m=966 ate m=8689), e e nesse buraco que se
        // concentram os 501 "no creature found to move" da sessao -- alem do
        // servidor passar a dizer que o indice do jogador contem outra
        // criatura, que e a troca de identidade na tela.
        //
        // A correcao e ABSTENCAO PURA: nao remover. Passa na regra dura porque
        // nenhuma operacao e executada, e e impossivel prejudicar qualquer
        // criatura -- a unica mudanca e o jogador PERMANECER no mapa, que e o
        // unico estado correto para ele.
        if(creature && creature->isLocalPlayer())
            continue;

        // [AWARE-ABSTENCAO] Cellenium/RubinOT: NAO despejar criatura por
        // aware-range -- mesma abstencao pura ja aplicada ao jogador local acima.
        // O despejo (removeThing abaixo) ENCURTA a pilha do tile sem o servidor
        // confirmar com 0x6C; como o servidor conta a criatura na pilha
        // (getStackposOfCreature) e endereca por (pos, stackpos), a pilha curta
        // desloca +k todo indice citado depois -> miss / wrongKind -> a criatura
        // endereçada nunca recebe 0x6D/0x6C/0x6B e congela = monstro INVISIVEL que
        // mata o char (raiz verificada por workflow adversarial). Deixar o 0x6C do
        // servidor ser o UNICO que tira criatura do tile; criatura fora do
        // aware-range esta fora da viewport, entao mante-la em m_things NAO a
        // desenha, e o proprio despejo de tile (abaixo) a remove quando o tile
        // inteiro sai. ABSTENCAO PURA: sem gate de desenho e sem inserir em
        // m_unawareEvicted -- isso reintroduziria o invisivel (a criatura parada
        // nunca dispara addThing, o id ficaria preso no set e o gate a esconderia
        // para sempre).
        if(g_game.getFeature(Otc::GameRubinotProtocol))
            continue;

        if(!awareWithMargin(creature->getPosition())) {
            // [ANGULO-A] ESTA e a unica operacao que tira uma criatura de um tile
            // sem o servidor mandar. Se a caixa de "aware range" do client
            // (left=8 right=9 top=6 bottom=7) nao for identica a do servidor, a
            // criatura sai do tile do client enquanto o servidor continua
            // mandando 0x6D/0x6C para ela -> "no thing at pos" para sempre,
            // porque a busca do 0x6D e por POSICAO, nao por id.
            // Logar so quando a criatura estava REALMENTE em um tile (removeThing
            // devolve true), senao isto vira ruido a cada passo do jogador.
            const Position cpos = creature->getPosition();
            if(removeThing(creature)) {
                m_dbgUnawareCreatureRemovals++;
                // Marca para a reancoragem do 0x6D poder reencontra-la.
                m_unawareEvicted.insert(creature->getId());
                if(m_dbgUnawareCreatureRemovals <= 200 || (m_dbgUnawareCreatureRemovals % 100) == 0)
                    g_logger.error(stdext::format(
                        "[UNAWARE-RM] #%d '%s' id=%u de %s (central=%s aware L%d R%d T%d B%d)",
                        m_dbgUnawareCreatureRemovals, creature->getName().c_str(),
                        (unsigned)creature->getId(), stdext::to_string(cpos).c_str(),
                        stdext::to_string(m_centralPosition).c_str(),
                        m_awareRange.left, m_awareRange.right, m_awareRange.top, m_awareRange.bottom));
            }
        }
    }

    // remove static texts from tiles that we are not aware anymore
    for(auto it = m_staticTexts.begin(); it != m_staticTexts.end();) {
        const StaticTextPtr& staticText = *it;
        if(staticText->getMessageMode() == Otc::MessageNone && !isAwareOfPosition(staticText->getPosition()))
            it = m_staticTexts.erase(it);
        else
            ++it;
    }

    bool extended = g_game.getFeature(Otc::GameBiggerMapCache);
    if(!g_game.getFeature(Otc::GameKeepUnawareTiles)) {
        // [ORFA] AS DUAS CAIXAS TEM QUE SER A MESMA.
        //
        // O laco de cima decidiu GUARDAR a criatura ate right/bottom + margin
        // (13 x 11 no RubinOT). Este laco apagava o TILE ja em
        // isAwareOfPositionForClean = aware + 1 (10 x 8). A faixa entre as duas
        // caixas era uma fabrica silenciosa de criatura orfa:
        //
        //   TileBlock::remove() e "m_tiles[i] = nullptr" -- o Tile e destruido
        //   SEM passar por Tile::clean()/Tile::removeThing(), entao a criatura
        //   que estava nele NAO recebe onDisappear(): fica com m_removed=false
        //   e m_position VALIDO apontando para um tile que nao existe mais, e
        //   fora da lista de qualquer tile.
        //
        // A partir dai ela e irrecuperavel, e sem nenhuma linha de log:
        //   - getMappedThing(pos, stackpos) passa por g_map.getTile(pos), que e
        //     nulo -> todo 0x6D dela falha ("no thing at pos");
        //   - Map::removeThing procura em thing->getTile(), tambem nulo -> nada
        //     mais consegue tira-la;
        //   - e o SERVIDOR nao a reanuncia: para ele a criatura nunca saiu do
        //     campo de visao, entao nao vem 0x6A nem redescricao de tile. Ela
        //     anda invisivel ao lado do jogador ate morrer.
        //
        // Bate com o log: [UNAWARE-RM]=0 (a margem realmente parou de remover),
        // TILE-TRUNC=0, ADDTHING-NOTILE=0, e mesmo assim 28 falhas de 0x6D em
        // rajadas que desenham o caminho continuo de UMA criatura que o client
        // nunca teve (miss#3..#13: 12 passos, o destino de cada um e a posicao
        // citada no seguinte), com "vizinhos do destino: 0" e historico do tile
        // contendo APENAS "desc".
        //
        // Guardar o tile e barato (uma caixa 27x23 em vez de 20x16, e tile fora
        // da viewport nao e desenhado); perder a criatura e irreversivel.
        // marginTile PROPRIA, e NAO a 'margin' das criaturas. Antes as duas
        // lambdas liam a mesma variavel, e foi isso que fez a margem de 4 ser
        // revertida: ela guardava tiles velhos junto com as criaturas, e tile
        // velho reintroduzido e a origem da divergencia de stackpos.
        // Mantida em 0 de proposito -- tiles seguem estritos, exatamente como
        // antes desta mudanca. Se um dia houver medida que justifique afrouxar
        // tile, e AQUI, e o efeito fica isolado do lado das criaturas.
        const int marginTile = 0;

        // [CENTRO-POUPA-TILE] (18/10/2026) CAUSA DO CHAO PRETO NOS SLOTS DE FUNDO.
        // O slot em segundo plano roda a 2 fps: a fila de passos drena atrasada
        // ([PASSO] "previsao pendurada 3000ms", [CAMERA-PRESA] ate 5 s) e o
        // m_centralPosition anda ate 4 tiles longe do jogador ([CENTRO]
        // CORRIGIDO dx=-4/+4). Este laco apaga TODO tile fora da caixa do centro
        // (marginTile=0) e o servidor NAO reenvia chao que ele acha que o client
        // ja tem -- so manda fatias novas quando o jogador anda para terreno novo.
        // Resultado: o [CENTRO] recentra, mas os tiles da faixa que o drift
        // apagou nunca voltam; o bot nao enxerga chao, para, e fica "bugado" ate
        // morrer; o F5 re-loga e tudo reaparece. O slot 1 (foco, 60 fps) quase
        // nao deriva. Com o centro DESLOCADO do jogador (mesmo andar, <=8 tiles)
        // ele nao e confiavel para decidir o que apagar: poupa os tiles. Quando o
        // centro volta ao jogador, o proximo passo normal volta a apagar o que
        // realmente saiu da caixa. Teleporte/troca de andar (distancia grande ou
        // z diferente) continuam apagando como antes.
        bool poupaTiles = false;
        static int s_fPoupa = -1;
        if(g_game.getFeature(Otc::GameRubinotProtocol) && sdFlagLigada("poupa", s_fPoupa)) {
            const LocalPlayerPtr lp = g_game.getLocalPlayer();
            if(lp && lp->getPosition().isValid() && m_centralPosition.isValid()) {
                const Position pp = lp->getPosition();
                const int ddx = std::abs((int)pp.x - (int)m_centralPosition.x);
                const int ddy = std::abs((int)pp.y - (int)m_centralPosition.y);
                if(pp.z == m_centralPosition.z && (ddx > 1 || ddy > 1) && ddx <= 8 && ddy <= 8) {
                    poupaTiles = true;
                    static int s_poupa = 0;
                    if(++s_poupa <= 60 || (s_poupa % 100) == 0)
                        g_logger.error(stdext::format(
                            "[CENTRO-POUPA-TILE] #%d centro %s longe do jogador %s (dx=%d dy=%d) "
                            "-- tiles preservados em vez de apagados",
                            s_poupa, stdext::to_string(m_centralPosition).c_str(),
                            stdext::to_string(pp).c_str(), ddx, ddy));
                }
            }
        }
        auto keepTile = [&](const TilePtr& tile, const Position& pos) {
            if(poupaTiles) return true;
            if(isAwareOfPositionForClean(pos, extended)) return true;

            // SEGUNDA PORTA DO MESMO DESPEJO.
            //
            // Nao adianta o laco de criaturas preservar a criatura (margin=2) se
            // este laco descarta o TILE embaixo dela: o bloco logo abaixo faz
            // "for(c : tile->getCreatures()) tile->removeThing(c)" antes de
            // soltar o tile, entao a criatura sai do mesmo jeito -- so que por
            // outro caminho. Foi exatamente o que a sessao msn8sgxp mostrou:
            // UNAWARE-RM caiu para 0 (o laco de criaturas parou de despejar) e
            // mesmo assim sobraram 14 [ORFA], varios com ultimoToque=R op=0xe0,
            // que e o contexto DESTE despejo. Os dois lacos se anulavam.
            //
            // O comentario da "rede de seguranca" ali embaixo assume que o laco
            // de cima ja tirou a criatura. Depois da margem de criatura essa
            // premissa deixou de valer, e a rede virou a propria fonte do
            // problema.
            //
            // Regra: tile com criatura dentro NAO e descartado. Tiles vazios
            // seguem estritos (marginTile=0), que e o lado que causou a
            // regressao da margem de 4 -- ele nao muda. A excecao vale so para
            // o caso irreversivel: perder a criatura significa posicao
            // 65535/65535/255 e, como o 0x6D/0x6C so enderecam por posicao
            // (porId=0 em todas as sessoes), nenhum pacote a alcanca de novo.
            // Guardar o tile custa memoria; ele nem e desenhado fora da
            // viewport.
            if(tile && !tile->getCreatures().empty())
                return true;

            if(marginTile == 0 || !pos.isValid()) return false;
            if(pos.z != m_centralPosition.z && !(pos.z <= Otc::SEA_FLOOR && m_centralPosition.z <= Otc::SEA_FLOOR))
                return false;
            return std::abs(pos.x - m_centralPosition.x) <= m_awareRange.right + marginTile
                && std::abs(pos.y - m_centralPosition.y) <= m_awareRange.bottom + marginTile;
        };

        // remove tiles that we are not aware anymore
        for(int z = 0; z <= Otc::MAX_Z; ++z) {
            auto& tileBlocks = m_tileBlocks[z];
            for(auto it = tileBlocks.begin(); it != tileBlocks.end();) {
                TileBlock& block = (*it).second;
                bool blockEmpty = true;
                for(const TilePtr& tile : block.getTiles()) {
                    if(!tile)
                        continue;

                    const Position& pos = tile->getPosition();

                    if(!keepTile(tile, pos)) {
                        // [APAGA-CHAO] tile com chao do andar 7 perto do centro sendo solto
                        if(pos.z == Otc::SEA_FLOOR && m_centralPosition.isValid() && m_centralPosition.z == pos.z
                           && std::abs((int)pos.x - (int)m_centralPosition.x) <= 9
                           && std::abs((int)pos.y - (int)m_centralPosition.y) <= 7 && tile->getGround()) {
                            static int s_apu = 0;
                            if(++s_apu <= 60)
                                g_logger.error(stdext::format(
                                    "[APAGA-CHAO] #%d removeUnaware soltou o chao de %s com centro em %s",
                                    s_apu, stdext::to_string(pos).c_str(), stdext::to_string(m_centralPosition).c_str()));
                        }
                        // Rede de seguranca: se ainda houver criatura neste tile
                        // (so acontece fora das duas caixas, quando o laco de
                        // cima ja devia te-la tirado), tira-la ANTES de soltar o
                        // Tile. Assim ela passa por Tile::removeThing ->
                        // onDisappear -> posicao invalidada, que e um estado que
                        // o resto do client sabe reconhecer -- em vez de virar a
                        // orfa silenciosa descrita acima.
                        for(const CreaturePtr& c : tile->getCreatures())
                            tile->removeThing(c);
                        block.remove(pos);
                    } else {
                        blockEmpty = false;
                        // [ORFA-SALVA] mede exatamente o que este fix conserta:
                        // tile que a regra antiga (aware+1) teria apagado e que
                        // ainda tem criatura dentro. Cada linha destas era, na
                        // build anterior, uma criatura orfa PERMANENTE -- e o
                        // contador zerado nas proximas sessoes e a prova de que
                        // a faixa entre as duas caixas era mesmo a fonte das
                        // falhas de 0x6D.
                        if(margin > 0 && tile->hasCreature() && !isAwareOfPositionForClean(pos, extended)) {
                            static int s_orfaSalva = 0;
                            s_orfaSalva++;
                            if(s_orfaSalva <= 60 || (s_orfaSalva % 200) == 0)
                                g_logger.error(stdext::format(
                                    "[ORFA-SALVA] #%d tile %s mantido pela margem (central=%s dx=%d dy=%d) "
                                    "-- a regra antiga o apagaria com criatura dentro",
                                    s_orfaSalva, stdext::to_string(pos).c_str(),
                                    stdext::to_string(m_centralPosition).c_str(),
                                    pos.x - m_centralPosition.x, pos.y - m_centralPosition.y));
                        }
                    }
                }

                if(blockEmpty)
                    it = tileBlocks.erase(it);
                else
                    ++it;
            }
        }
    }
}

void Map::setCentralPosition(const Position& centralPosition)
{
    if(m_centralPosition == centralPosition)
        return;

    g_stateBridge.onSetCentralPosition(centralPosition); // [SSP]

    m_centralPosition = centralPosition;

    removeUnawareThings();

    // this fixes local player position when the local player is removed from the map,
    // the local player is removed from the map when there are too many creatures on his tile,
    // so there is no enough stackpos to the server send him
    g_dispatcher.addEvent([this] {
        LocalPlayerPtr localPlayer = g_game.getLocalPlayer();
        if(!localPlayer || localPlayer->getPosition() == m_centralPosition)
            return;
        TilePtr tile = localPlayer->getTile();
        if(tile && tile->hasThing(localPlayer))
            return;

        // [CLAMP-PLAYER] So forco o jogador para o centro se for uma CORRECAO
        // PEQUENA (<=2 tiles, mesmo andar). Se o centro esta longe do jogador, e
        // DRIFT da prewalk (caminhada travada empurra o centro) ou lixo de parse
        // (ponte) -- e forcar o jogador ate la e exatamente o "personagem saiu do
        // lugar e sumiu" (medido: jogador em 32795 sendo puxado para o centro em
        // 32796,32180, e no caso extremo para 56576,18693,0). A posicao ATUAL do
        // jogador e mais confiavel que o centro deslocado; deixo como esta e o
        // proximo pacote / a guarda [SANIDADE] / o [CENTRO] re-sincronizam. O caso
        // legitimo deste evento (jogador despejado de tile lotado) e uma correcao
        // de 1-2 tiles, entao continua passando.
        {
            const Position pp = localPlayer->getPosition();
            if(pp.isValid() && m_centralPosition.isValid() &&
               (std::abs((int)pp.x - (int)m_centralPosition.x) > 2 ||
                std::abs((int)pp.y - (int)m_centralPosition.y) > 2 ||
                pp.z != m_centralPosition.z)) {
                static int s_cp = 0;
                if(++s_cp <= 40 || (s_cp % 100) == 0)
                    g_logger.error(stdext::format(
                        "[CLAMP-PLAYER] #%d centro %s longe do jogador %s -- NAO forcando (drift/lixo)",
                        s_cp, stdext::to_string(m_centralPosition).c_str(), stdext::to_string(pp).c_str()));
                return;
            }
        }

        Position oldPos = localPlayer->getPosition();
        Position pos = m_centralPosition;
        if(oldPos != pos) {
            if(!localPlayer->isRemoved())
                localPlayer->onDisappear();
            localPlayer->setPosition(pos);
            localPlayer->onAppear();
            g_logger.debug("forced player position update");
        }
    });

    for(const MapViewPtr& mapView : m_mapViews)
        mapView->onMapCenterChange(centralPosition);
}

std::vector<CreaturePtr> Map::getSightSpectators(const Position& centerPos, bool multiFloor)
{
    return getSpectatorsInRangeEx(centerPos, multiFloor, m_awareRange.left - 1, m_awareRange.right - 2, m_awareRange.top - 1, m_awareRange.bottom - 2);
}

std::vector<CreaturePtr> Map::getSpectators(const Position& centerPos, bool multiFloor)
{
    return getSpectatorsInRangeEx(centerPos, multiFloor, m_awareRange.left, m_awareRange.right, m_awareRange.top, m_awareRange.bottom);
}

std::vector<CreaturePtr> Map::getSpectatorsInRange(const Position& centerPos, bool multiFloor, int xRange, int yRange)
{
    return getSpectatorsInRangeEx(centerPos, multiFloor, xRange, xRange, yRange, yRange);
}

std::vector<CreaturePtr> Map::getSpectatorsInRangeEx(const Position& centerPos, bool multiFloor, int minXRange, int maxXRange, int minYRange, int maxYRange)
{
    int minZRange = 0;
    int maxZRange = 0;
    std::vector<CreaturePtr> creatures;

    if(multiFloor) {
        minZRange = centerPos.z - getFirstAwareFloor();
        maxZRange = getLastAwareFloor() - centerPos.z;
    }

    //TODO: optimize
    //TODO: delivery creatures in distance order

    for(int iz=-minZRange; iz<=maxZRange; ++iz) {
        for(int iy=-minYRange; iy<=maxYRange; ++iy) {
            for(int ix=-minXRange; ix<=maxXRange; ++ix) {
                TilePtr tile = getTile(centerPos.translated(ix,iy,iz));
                if(!tile)
                    continue;

                auto tileCreatures = tile->getCreatures();
                creatures.insert(creatures.end(), tileCreatures.rbegin(), tileCreatures.rend());
            }
        }
    }

    return creatures;
}

std::vector<CreaturePtr> Map::getSpectatorsByPattern(const Position& centerPos, const std::string& pattern, Otc::Direction direction)
{
    std::vector<bool> finalPattern(pattern.size(), false);
    std::vector<CreaturePtr> creatures;
    int width = 0, height = 0, lineLength = 0, p = 0;
    for (auto& c : pattern) {
        lineLength += 1;
        if (c == '0' || c == '-') {
            p += 1;
        } else if (c == '1' || c == '+') {
            finalPattern[p++] = true;
        } else if (c == 'N' || c == 'n') {
            finalPattern[p++] = direction == Otc::North;
        } else if (c == 'E' || c == 'e') {
            finalPattern[p++] = direction == Otc::East;
        } else if (c == 'W' || c == 'w') {
            finalPattern[p++] = direction == Otc::West;
        } else if (c == 'S' || c == 's') {
            finalPattern[p++] = direction == Otc::South;
        } else {
            lineLength -= 1;
            if (lineLength > 1) {
                if (width == 0)
                    width = lineLength;
                if (width != lineLength) {
                    g_logger.error(stdext::format("Invalid pattern for getSpectatorsByPattern: %s", pattern));
                    return creatures;
                }
                height += 1;
                lineLength = 0;
            }
        }
    }
    if (lineLength > 0) {
        if (width == 0)
            width = lineLength;
        if (width != lineLength) {
            g_logger.error(stdext::format("Invalid pattern for getSpectatorsByPattern: %s", pattern));
            return creatures;
        }
        height += 1;
    }
    if (width % 2 != 1 || height % 2 != 1) {
        g_logger.error(stdext::format("Invalid pattern for getSpectatorsByPattern, width and height should be odd (height: %i width: %i)", height, width));
        return creatures;
    }

    p = 0;
    for (int y = centerPos.y - height / 2, endy = centerPos.y + height / 2; y <= endy; ++y) {
        for (int x = centerPos.x - width / 2, endx = centerPos.x + width / 2; x <= endx; ++x) {
            if (!finalPattern[p++])
                continue;
            TilePtr tile = getTile(Position(x, y, centerPos.z));
            if (!tile)
                continue;
            auto tileCreatures = tile->getCreatures();
            creatures.insert(creatures.end(), tileCreatures.rbegin(), tileCreatures.rend());
        }
    }
    return creatures;
}

bool Map::isLookPossible(const Position& pos)
{
    TilePtr tile = getTile(pos);
    return tile && tile->isLookPossible();
}

bool Map::isCovered(const Position& pos, int firstFloor)
{
    // check for tiles on top of the postion
    Position tilePos = pos;
    while(tilePos.coveredUp() && tilePos.z >= firstFloor) {
        TilePtr tile = getTile(tilePos);
        // the below tile is covered when the above tile has a full ground
        if(tile && tile->isFullGround())
            return true;
    }
    return false;
}

bool Map::isCompletelyCovered(const Position& pos, int firstFloor)
{
    const TilePtr& checkTile = getTile(pos);
    Position tilePos = pos;
    while(tilePos.coveredUp() && tilePos.z >= firstFloor) {
        bool covered = true;
        bool done = false;
        // check in 2x2 range tiles that has no transparent pixels
        for(int x=0;x<2 && !done;++x) {
            for(int y=0;y<2 && !done;++y) {
                const TilePtr& tile = getTile(tilePos.translated(-x, -y));
                if(!tile || !tile->isFullyOpaque()) {
                    covered = false;
                    done = true;
                } else if(x==0 && y==0 && (!checkTile || checkTile->isSingleDimension())) {
                    done = true;
                }
            }
        }
        if(covered)
            return true;
    }
    return false;
}

bool Map::isAwareOfPosition(const Position& pos, bool extended)
{
    if ((pos.z < getFirstAwareFloor() || pos.z > getLastAwareFloor()) && !extended)
        return false;

    Position groundedPos = pos;
    while (groundedPos.z != m_centralPosition.z) {
        if (groundedPos.z > m_centralPosition.z) {
            if (groundedPos.x == 65535 || groundedPos.y == 65535) // When pos == 65535,65535,15 we cant go up to 65536,65536,14
                break;
            groundedPos.coveredUp();
        } else {
            if (groundedPos.x == 0 || groundedPos.y == 0) // When pos == 0,0,0 we cant go down to -1,-1,1
                break;
            groundedPos.coveredDown();
        }
    }

    if (extended) {
        return m_centralPosition.isInRange(groundedPos, m_awareRange.left * 2,
                                           m_awareRange.right * 2,
                                           m_awareRange.top * 2,
                                           m_awareRange.bottom * 2);
    }
    return m_centralPosition.isInRange(groundedPos, m_awareRange.left,
                                       m_awareRange.right,
                                       m_awareRange.top,
                                       m_awareRange.bottom);
}

bool Map::isAwareOfPositionForClean(const Position& pos, bool extended)
{
    if ((pos.z < getFirstAwareFloor() || pos.z > getLastAwareFloor()) && !extended)
        return false;

    Position groundedPos = pos;
    while (groundedPos.z != m_centralPosition.z) {
        if (groundedPos.z > m_centralPosition.z) {
            if (groundedPos.x == 65535 || groundedPos.y == 65535) // When pos == 65535,65535,15 we cant go up to 65536,65536,14
                break;
            groundedPos.coveredUp();
        } else {
            if (groundedPos.x == 0 || groundedPos.y == 0) // When pos == 0,0,0 we cant go down to -1,-1,1
                break;
            groundedPos.coveredDown();
        }
    }

    if (extended) {
        return m_centralPosition.isInRange(groundedPos, m_awareRange.left * 4,
                                           m_awareRange.right * 4,
                                           m_awareRange.top * 4,
                                           m_awareRange.bottom * 4);
    }
    return m_centralPosition.isInRange(groundedPos, m_awareRange.left + 1,
                                       m_awareRange.right + 1,
                                       m_awareRange.top + 1,
                                       m_awareRange.bottom + 1);
}

void Map::setAwareRange(const AwareRange& range)
{
    m_awareRange = range;
    removeUnawareThings();
}

void Map::resetAwareRange()
{
    AwareRange range;
    range.left = 8;
    range.top = 6;
    range.bottom = 7;
    range.right = 9;
    setAwareRange(range);
}

int Map::getFirstAwareFloor()
{
    if(m_centralPosition.z > Otc::SEA_FLOOR)
        return m_centralPosition.z-Otc::AWARE_UNDEGROUND_FLOOR_RANGE;
    else
        return 0;
}

int Map::getLastAwareFloor()
{
    if(m_centralPosition.z > Otc::SEA_FLOOR)
        return std::min<int>(m_centralPosition.z+Otc::AWARE_UNDEGROUND_FLOOR_RANGE, (int)Otc::MAX_Z);
    else
        return Otc::SEA_FLOOR;
}

std::tuple<std::vector<Otc::Direction>, Otc::PathFindResult> Map::findPath(const Position& startPos, const Position& goalPos, int maxComplexity, int flags)
{
    // pathfinding using A* search algorithm (otclientv8 note: it's dijkstra algorithm)
    // as described in http://en.wikipedia.org/wiki/A*_search_algorithm

    struct SNode {
        SNode(const Position& pos) : cost(0), totalCost(0), pos(pos), prev(nullptr), dir(Otc::InvalidDirection) { }
        float cost;
        float totalCost;
        Position pos;
        SNode *prev;
        Otc::Direction dir;
    };

    struct LessNode {
        bool operator()(std::pair<SNode*, float> a, std::pair<SNode*, float> b) const {
            return b.second < a.second;
        }
    };

    std::tuple<std::vector<Otc::Direction>, Otc::PathFindResult> ret;
    std::vector<Otc::Direction>& dirs = std::get<0>(ret);
    Otc::PathFindResult& result = std::get<1>(ret);

    result = Otc::PathFindResultNoWay;

    if(startPos == goalPos) {
        result = Otc::PathFindResultSamePosition;
        return ret;
    }

    if(startPos.z != goalPos.z) {
        result = Otc::PathFindResultImpossible;
        return ret;
    }

    // check the goal pos is walkable
    if(g_map.isAwareOfPosition(goalPos)) {
        const TilePtr goalTile = getTile(goalPos);
        if(!goalTile || (!goalTile->isWalkable(flags & Otc::PathFindIgnoreCreatures))) {
            return ret;
        }
    }
    else {
        const MinimapTile& goalTile = g_minimap.getTile(goalPos);
        if(goalTile.hasFlag(MinimapTileNotWalkable)) {
            return ret;
        }
    }

    std::unordered_map<Position, SNode*, PositionHasher> nodes;
    std::priority_queue<std::pair<SNode*, float>, std::vector<std::pair<SNode*, float>>, LessNode> searchList;

    SNode *currentNode = new SNode(startPos);
    currentNode->pos = startPos;
    nodes[startPos] = currentNode;
    SNode *foundNode = nullptr;
    while(currentNode) {
        if((int)nodes.size() > maxComplexity) {
            result = Otc::PathFindResultTooFar;
            break;
        }

        // path found
        if(currentNode->pos == goalPos && (!foundNode || currentNode->cost < foundNode->cost))
            foundNode = currentNode;

        // cost too high
        if(foundNode && currentNode->totalCost >= foundNode->cost)
            break;

        for(int i=-1;i<=1;++i) {
            for(int j=-1;j<=1;++j) {
                if(i == 0 && j == 0)
                    continue;

                bool wasSeen = false;
                bool hasCreature = false;
                bool isNotWalkable = true;
                bool isNotPathable = true;
                int speed = 100;

                Position neighborPos = currentNode->pos.translated(i, j);
                if (neighborPos.x < 0 || neighborPos.y < 0) continue;
                if(g_map.isAwareOfPosition(neighborPos)) {
                    wasSeen = true;
                    if(const TilePtr& tile = getTile(neighborPos)) {
                        hasCreature = tile->hasCreature() && (!(flags & Otc::PathFindIgnoreCreatures));
                        isNotWalkable = !tile->isWalkable(flags & Otc::PathFindIgnoreCreatures);
                        isNotPathable = !tile->isPathable();
                        speed = tile->getGroundSpeed();
                    }
                } else {
                    const MinimapTile& mtile = g_minimap.getTile(neighborPos);
                    wasSeen = mtile.hasFlag(MinimapTileWasSeen);
                    isNotWalkable = mtile.hasFlag(MinimapTileNotWalkable);
                    isNotPathable = mtile.hasFlag(MinimapTileNotPathable);
                    if(isNotWalkable || isNotPathable)
                        wasSeen = true;
                    speed = mtile.getSpeed();
                }

                float walkFactor = 0;
                if(neighborPos != goalPos) {
                    if(!(flags & Otc::PathFindAllowNotSeenTiles) && !wasSeen)
                        continue;
                    if(wasSeen) {
                        if(!(flags & Otc::PathFindAllowCreatures) && hasCreature)
                            continue;
                        if(!(flags & Otc::PathFindAllowNonPathable) && isNotPathable)
                            continue;
                        if(!(flags & Otc::PathFindAllowNonWalkable) && isNotWalkable)
                            continue;
                    }
                } else {
                    if(!(flags & Otc::PathFindAllowNotSeenTiles) && !wasSeen)
                        continue;
                    if(wasSeen) {
                        if(!(flags & Otc::PathFindAllowNonWalkable) && isNotWalkable)
                            continue;
                    }
                }

                Otc::Direction walkDir = currentNode->pos.getDirectionFromPosition(neighborPos);
                if(walkDir >= Otc::NorthEast)
                    walkFactor += 3.0f;
                else
                    walkFactor += 1.0f;

                float cost = currentNode->cost + (speed * walkFactor) / 100.0f;

                SNode *neighborNode;
                if(nodes.find(neighborPos) == nodes.end()) {
                    neighborNode = new SNode(neighborPos);
                    nodes[neighborPos] = neighborNode;
                } else {
                    neighborNode = nodes[neighborPos];
                    if(neighborNode->cost <= cost)
                        continue;
                }

                neighborNode->prev = currentNode;
                neighborNode->cost = cost;
                neighborNode->totalCost = neighborNode->cost + neighborPos.distance(goalPos);
                neighborNode->dir = walkDir;
                searchList.push(std::make_pair(neighborNode, neighborNode->totalCost));
            }
        }

        if(!searchList.empty()) {
            currentNode = searchList.top().first;
            searchList.pop();
        } else
            currentNode = nullptr;
    }

    if(foundNode) {
        currentNode = foundNode;
        while(currentNode) {
            dirs.push_back(currentNode->dir);
            currentNode = currentNode->prev;
        }
        dirs.pop_back();
        std::reverse(dirs.begin(), dirs.end());
        result = Otc::PathFindResultOk;
    }

    for(auto it : nodes)
        delete it.second;

    return ret;
}

int Map::getMinimapColor(const Position& pos)
{
    int color = 0;
    if (const TilePtr& tile = getTile(pos)) {
        color = tile->getMinimapColorByte();
    }
    if (color == 0) {
        const MinimapTile& mtile = g_minimap.getTile(pos);
        color = mtile.color;
    }
    return color;
}

bool Map::isPatchable(const Position& pos)
{
    if (const TilePtr& tile = getTile(pos)) {
        return tile->isPathable();
    }
    const MinimapTile& mtile = g_minimap.getTile(pos);
    return !mtile.hasFlag(MinimapTileNotPathable);
}

bool Map::isWalkable(const Position& pos, bool ignoreCreatures)
{
    if (const TilePtr& tile = getTile(pos)) {
        return tile->isWalkable(ignoreCreatures);
    }
    const MinimapTile& mtile = g_minimap.getTile(pos);
    return !mtile.hasFlag(MinimapTileNotPathable);
}

bool Map::isSightClear(const Position& fromPos, const Position& toPos)
{
    if (fromPos == toPos) {
        return true;
    }

    Position start(fromPos.z > toPos.z ? toPos : fromPos);
    Position destination(fromPos.z > toPos.z ? fromPos : toPos);

    const int8_t mx = start.x < destination.x ? 1 : start.x == destination.x ? 0 : -1;
    const int8_t my = start.y < destination.y ? 1 : start.y == destination.y ? 0 : -1;

    int32_t A = destination.y - start.y;
    int32_t B = start.x - destination.x;
    int32_t C = -(A * destination.x + B * destination.y);

    while (start.x != destination.x || start.y != destination.y) {
        int32_t move_hor = std::abs(A * (start.x + mx) + B * (start.y) + C);
        int32_t move_ver = std::abs(A * (start.x) + B * (start.y + my) + C);
        int32_t move_cross = std::abs(A * (start.x + mx) + B * (start.y + my) + C);

        if (start.y != destination.y && (start.x == destination.x || move_hor > move_ver || move_hor > move_cross)) {
            start.y += my;
        }

        if (start.x != destination.x && (start.y == destination.y || move_ver > move_hor || move_ver > move_cross)) {
            start.x += mx;
        }

        auto tile = getTile(Position(start.x, start.y, start.z));
        if (tile && tile->isBlockingProjectile()) {
            return false;
        }
    }

    while (start.z != destination.z) {
        auto tile = getTile(Position(start.x, start.y, start.z));
        if (tile && tile->getThingCount() > 0) {
            return false;
        }
        start.z++;
    }

    return true;
}

bool Map::checkSightLine(const Position& fromPos, const Position& toPos)
{
    if (fromPos.z != toPos.z)
        return false;
    return checkSightLine(fromPos, toPos) || checkSightLine(toPos, fromPos);
}

PathFindResult_ptr Map::newFindPath(const Position& start, const Position& goal, std::shared_ptr<std::list<Node*>> visibleNodes)
{
    auto ret = std::make_shared<PathFindResult>();
    ret->start = start;
    ret->destination = goal;

    if (start == goal) {
        ret->status = Otc::PathFindResultSamePosition;
        return ret;
    }
    if (goal.z != start.z) {
        return ret;
    }

    struct LessNode {
        bool operator()(Node* a, Node* b) const
        {
            return b->totalCost < a->totalCost;
        }
    };

    std::unordered_map<Position, Node*, PositionHasher> nodes;
    std::priority_queue<Node*, std::vector<Node*>, LessNode> searchList;

    if (visibleNodes) {
        for (auto& node : *visibleNodes)
            nodes.emplace(node->pos, node);
    }

    Node* initNode = new Node{ 1, 0, start, nullptr, 0, 0 };
    nodes[start] = initNode;
    searchList.push(initNode);

    int limit = 50000;
    float distance = start.distance(goal);

    Node* dstNode = nullptr;
    while (!searchList.empty() && --limit) {
        Node* node = searchList.top();
        searchList.pop();
        if (node->pos == goal) {
            dstNode = node;
            break;
        }
        if (node->pos.distance(goal) > distance + 10000)
            continue;
        for (int i = -1; i <= 1; ++i) {
            for (int j = -1; j <= 1; ++j) {
                if (i == 0 && j == 0)
                    continue;
                Position neighbor = node->pos.translated(i, j);
                if (neighbor.x < 0 || neighbor.y < 0) continue;
                auto it = nodes.find(neighbor);
                if (it == nodes.end()) {
                    auto blockAndTile = g_minimap.threadGetTile(neighbor);
                    bool wasSeen = blockAndTile.second.hasFlag(MinimapTileWasSeen);
                    bool isNotWalkable = blockAndTile.second.hasFlag(MinimapTileNotWalkable);
                    bool isNotPathable = blockAndTile.second.hasFlag(MinimapTileNotPathable);
                    bool isEmpty = blockAndTile.second.hasFlag(MinimapTileEmpty);
                    float speed = blockAndTile.second.getSpeed();
                    if ((isNotWalkable || isNotPathable || isEmpty) && neighbor != goal) {
                        it = nodes.emplace(neighbor, nullptr).first;
                    } else {
                        if (!wasSeen)
                            speed = 2000;
                        it = nodes.emplace(neighbor, new Node{ speed, 10000000.0f, neighbor, node, node->distance + 1, wasSeen ? 0 : 1 }).first;
                    }
                }
                if (!it->second) // no way
                    continue;
                if (it->second->unseen > 50)
                    continue;

                float diagonal = ((i == 0 || j == 0) ? 1.0f : 3.0f);
                float cost = it->second->cost * diagonal;
                cost += diagonal * (50.0f * std::max<float>(5.0f, it->second->pos.distance(goal))); // heuristic
                if (node->totalCost + cost + 50 < it->second->totalCost) {
                    it->second->totalCost = node->totalCost + cost;
                    it->second->prev = node;
                    if (it->second->unseen)
                        it->second->unseen = node->unseen + 1;
                    it->second->distance = node->distance + 1;
                    searchList.push(it->second);
                }
            }
        }
    }

    if (dstNode) {
        while (dstNode && dstNode->prev) {
            if (dstNode->unseen) {
                ret->path.clear();
            } else {
                ret->path.push_back(dstNode->prev->pos.getDirectionFromPosition(dstNode->pos));
            }
            dstNode = dstNode->prev;
        }
        std::reverse(ret->path.begin(), ret->path.end());
        ret->status = Otc::PathFindResultOk;
    }
    ret->complexity = 50000 - limit;

    for (auto& node : nodes) {
        if (node.second)
            delete node.second;
    }

    return ret;
}

void Map::findPathAsync(const Position& start, const Position& goal, std::function<void(PathFindResult_ptr)> callback)
{
    auto visibleNodes = std::make_shared<std::list<Node*>>();
    for (auto& tile : getTiles(start.z)) {
        if (tile->getPosition() == start)
            continue;
        bool isNotWalkable = !tile->isWalkable(false);
        bool isNotPathable = !tile->isPathable();
        float speed = tile->getGroundSpeed();
        if ((isNotWalkable || isNotPathable) && tile->getPosition() != goal) {
            visibleNodes->push_back(new Node{ speed, 0, tile->getPosition(), nullptr, 0, 0 });
        } else {
            visibleNodes->push_back(new Node{ speed, 10000000.0f, tile->getPosition(), nullptr, 0, 0 });
        }
    }

    g_asyncDispatcher.dispatch([=] {
        auto ret = g_map.newFindPath(start, goal, visibleNodes);
        g_dispatcher.addEvent(std::bind(callback, ret));
    });
}

std::map<std::string, std::tuple<int, int, int, std::string>> Map::findEveryPath(const Position& start, int maxDistance, const std::map<std::string, std::string>& params)
{
    // using Dijkstra's algorithm
    struct LessNode {
        bool operator()(Node* a, Node* b) const
        {
            return b->totalCost < a->totalCost;
        }
    };

    if (g_extras.debugPathfinding) {
        g_logger.info(stdext::format("findEveryPath: %i %i %i - %i", start.x, start.y, start.z, maxDistance));
        for (auto& param : params) {
            g_logger.info(stdext::format("%s - %s", param.first, param.second));
        }
    }

    std::map<std::string, std::string>::const_iterator it;
    it = params.find("ignoreLastCreature");
    bool ignoreLastCreature = it != params.end() && it->second != "0" && it->second != "";
    it = params.find("ignoreCreatures");
    bool ignoreCreatures = it != params.end() && it->second != "0" && it->second != "";
    it = params.find("ignoreNonPathable");
    bool ignoreNonPathable = it != params.end() && it->second != "0" && it->second != "";
    it = params.find("ignoreNonWalkable");
    bool ignoreNonWalkable = it != params.end() && it->second != "0" && it->second != "";
    it = params.find("ignoreStairs");
    bool ignoreStairs = it != params.end() && it->second != "0" && it->second != "";
    it = params.find("ignoreCost");
    bool ignoreCost = it != params.end() && it->second != "0" && it->second != "";
    it = params.find("allowUnseen");
    bool allowUnseen = it != params.end() && it->second != "0" && it->second != "";
    it = params.find("allowOnlyVisibleTiles");
    bool allowOnlyVisibleTiles = it != params.end() && it->second != "0" && it->second != "";
    it = params.find("marginMin");
    bool hasMargin = it != params.end();
    it = params.find("marginMax");
    hasMargin = hasMargin || (it != params.end());


    Position destPos;
    it = params.find("destination");
    if (it != params.end()) {
        std::vector<int32> pos = stdext::split<int32>(it->second, ",");
        if (pos.size() == 3) {
            destPos = Position(pos[0], pos[1], pos[2]);
        }
    }

    Position maxDistanceFromPos;
    int maxDistanceFrom = 0;
    it = params.find("maxDistanceFrom");
    if (it != params.end()) {
        std::vector<int32> pos = stdext::split<int32>(it->second, ",");
        if (pos.size() == 4) {
            maxDistanceFromPos = Position(pos[0], pos[1], pos[2]);
            maxDistanceFrom = pos[3];
        }
    }

    std::map<std::string, std::tuple<int, int, int, std::string>> ret;
    std::unordered_map<Position, Node*, PositionHasher> nodes;
    std::priority_queue<Node*, std::vector<Node*>, LessNode> searchList;

    Node* initNode = new Node{ 1, 0, start, nullptr, 0, 0 };
    nodes[start] = initNode;
    searchList.push(initNode);

    while (!searchList.empty()) {
        Node* node = searchList.top();
        searchList.pop();
        ret[node->pos.toString()] = std::make_tuple(node->totalCost, node->distance,
                                                    node->prev ? node->prev->pos.getDirectionFromPosition(node->pos) : -1,
                                                    node->prev ? node->prev->pos.toString() : "");
        if (node->pos == destPos) {
            if (hasMargin) {
                maxDistance = std::min<int>(node->distance + 4, maxDistance);
            } else {
                break;
            }
        }
        if (node->distance >= maxDistance)
            continue;
        for (int i = -1; i <= 1; ++i) {
            for (int j = -1; j <= 1; ++j) {
                if (i == 0 && j == 0)
                    continue;
                Position neighbor = node->pos.translated(i, j);
                if (neighbor.x < 0 || neighbor.y < 0) continue;
                auto it = nodes.find(neighbor);
                if (it == nodes.end()) {
                    bool wasSeen = false;
                    bool hasCreature = false;
                    bool isNotWalkable = true;
                    bool isNotPathable = true;
                    int mapColor = 0;
                    int speed = 1000;
                    if (g_map.isAwareOfPosition(neighbor)) {
                        if (const TilePtr& tile = getTile(neighbor)) {
                            wasSeen = true;
                            hasCreature = tile->hasBlockingCreature();
                            isNotWalkable = !tile->isWalkable(true);
                            isNotPathable = !tile->isPathable();
                            mapColor = tile->getMinimapColorByte();
                            speed = tile->getGroundSpeed();
                        }
                    } else if (!allowOnlyVisibleTiles) {
                        const MinimapTile& mtile = g_minimap.getTile(neighbor);
                        wasSeen = mtile.hasFlag(MinimapTileWasSeen);
                        isNotWalkable = mtile.hasFlag(MinimapTileNotWalkable);
                        isNotPathable = mtile.hasFlag(MinimapTileNotPathable);
                        mapColor = mtile.color;
                        if (isNotWalkable || isNotPathable)
                            wasSeen = true;
                        speed = mtile.getSpeed();
                    }
                    bool hasStairs = isNotPathable && mapColor >= 210 && mapColor <= 213;
                    bool hasReachedMaxDistance = maxDistanceFrom && maxDistanceFromPos.isValid() && maxDistanceFromPos.distance(neighbor) > maxDistanceFrom;
                    if ((!wasSeen && !allowUnseen) || (hasStairs && !ignoreStairs && neighbor != destPos) || 
                        (isNotPathable && !ignoreNonPathable && neighbor != destPos) || (isNotWalkable && !ignoreNonWalkable) ||
                        hasReachedMaxDistance) {
                        it = nodes.emplace(neighbor, nullptr).first;
                    } else if ((hasCreature && !ignoreCreatures)) {
                        it = nodes.emplace(neighbor, nullptr).first;
                        if (ignoreLastCreature) {
                            ret[neighbor.toString()] = std::make_tuple(node->totalCost + 100, node->distance + 1,
                                                                       node->pos.getDirectionFromPosition(neighbor),
                                                                       node->pos.toString());
                        }
                    } else {
                        it = nodes.emplace(neighbor, new Node{ (float)speed, 10000000.0f, neighbor, node, node->distance + 1, wasSeen ? 0 : 1 }).first;
                    }
                }

                if (!it->second) {
                    continue;
                }

                float diagonal = ((i == 0 || j == 0) ? 1.0f : 3.0f);
                float cost = it->second->cost * diagonal;
                if (ignoreCost)
                    cost = 1;
                if (node->totalCost + cost < it->second->totalCost) {
                    it->second->totalCost = node->totalCost + cost;
                    it->second->prev = node;
                    if (it->second->unseen)
                        it->second->unseen = node->unseen + 1;
                    it->second->distance = node->distance + 1;
                    searchList.push(it->second);
                }
            }
        }
    }

    for (auto& node : nodes) {
        if (node.second)
            delete node.second;
    }

    return ret;
}
