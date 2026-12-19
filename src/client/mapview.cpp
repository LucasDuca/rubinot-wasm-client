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

#include "mapview.h"
#include <cstdlib>

#include "creature.h"
#include "map.h"
#include "tile.h"
#include "statictext.h"
#include "animatedtext.h"
#include "missile.h"
#include "lightview.h"
#include "localplayer.h"
#include "game.h"
#include "spritemanager.h"

#include <framework/graphics/graphics.h>
#include <framework/graphics/image.h>
#include <framework/graphics/framebuffermanager.h>
#include <framework/core/eventdispatcher.h>
#include <framework/core/application.h>
#include <framework/core/resourcemanager.h>
#include <framework/graphics/texturemanager.h>
#include <framework/graphics/atlas.h>
#include <framework/graphics/shadermanager.h>

#include <framework/util/extras.h>
#include <framework/stdext/time.h>
#include <framework/core/adaptiverenderer.h>

MapView::MapView()
{
    m_lockedFirstVisibleFloor = -1;
    m_cachedFirstVisibleFloor = 7;
    m_cachedLastVisibleFloor = 7;
    m_minimumAmbientLight = 0;
    m_optimizedSize = Size(g_map.getAwareRange().horizontal(), g_map.getAwareRange().vertical()) * g_sprites.spriteSize();

    setVisibleDimension(Size(15, 11));
}

MapView::~MapView()
{
    VALIDATE(!g_app.isTerminated());
}

void MapView::drawTileTexts(const Rect& rect, const Rect& srcRect)
{
    Position cameraPosition = getCameraPosition();
    Point drawOffset = srcRect.topLeft();
    float horizontalStretchFactor = rect.width() / (float)srcRect.width();
    float verticalStretchFactor = rect.height() / (float)srcRect.height();

    auto player = g_game.getLocalPlayer();
    auto floor = player->getPosition().z;
    for (auto& tile : m_cachedVisibleTiles[floor]) {
        Position tilePos = tile->getPosition();
        Point p = transformPositionTo2D(tilePos, cameraPosition) - drawOffset;
        p.x *= horizontalStretchFactor;
        p.y *= verticalStretchFactor;
        p += rect.topLeft();
        p.y += 5;

        tile->drawTexts(p);
    }
}

void MapView::drawTileWidget(const Rect& rect, const Rect& srcRect)
{
    Position cameraPosition = getCameraPosition();
    Point drawOffset = srcRect.topLeft();
    float horizontalStretchFactor = rect.width() / (float)srcRect.width();
    float verticalStretchFactor = rect.height() / (float)srcRect.height();

    auto player = g_game.getLocalPlayer();
    auto floor = player->getPosition().z;
    for (auto& tile : m_cachedVisibleTiles[floor]) {
        Position tilePos = tile->getPosition();
        if (tilePos.z != player->getPosition().z) continue;

        Point p = transformPositionTo2D(tilePos, cameraPosition) - drawOffset;
        p.x *= horizontalStretchFactor;
        p.y *= verticalStretchFactor;
        p += rect.topLeft();

        size_t drawQueueStart = g_drawQueue->size();
        tile->drawWidget(p);
        g_drawQueue->setClip(drawQueueStart, rect);
    }
}

// [FURO-VISIVEL] (20/10/2026) Sonda do que o jogador ve PRETO. A cada 3 s confere as
// 15x11 celulas da viewport: uma celula e preta quando NENHUM andar de z ate 7 tem
// tile com chao na posicao que cai nela (andar f e desenhado deslocado por z-f).
// Loga so quando a contagem muda e ha >= 3 buracos, com camera/centro/jogador e a
// lista de celulas, para casar com o print sem depender de adivinhar.
extern void sdLoginMarco(const char* nome, int extra);
static void diagFuroVisivel(const Position& cam, const Size& vis)
{
    static ticks_t s_ultimo = 0;
    const ticks_t agora = stdext::millis();
    if (agora - s_ultimo < 3000) return;
    s_ultimo = agora;
    if (!cam.isValid() || cam.z > Otc::SEA_FLOOR) return;
    const int w = vis.width(), h = vis.height();
    int furos = 0; std::string lista;
    for (int dy = -h / 2; dy <= h / 2; ++dy) {
        for (int dx = -w / 2; dx <= w / 2; ++dx) {
            bool tem = false;
            // transformPositionTo2D: celula = (px - cx) + (f - z)  =>  px = cx + dx - (f - z).
            // (a primeira versao desta sonda tinha o sinal trocado e acusava buraco
            // falso em todo andar acima do chao)
            for (int f = cam.z; f <= Otc::SEA_FLOOR && !tem; ++f) {
                const Position p(cam.x + dx - (f - cam.z), cam.y + dy - (f - cam.z), f);
                const TilePtr t = g_map.getTile(p);
                if (t && t->getGround()) tem = true;
            }
            if (!tem) {
                ++furos;
                if (lista.size() < 700) {
                    // conteudo do tile no andar do chao daquela celula (ids): separa "tile
                    // ausente" de "tile com coisas mas sem chao" e mostra o id suspeito
                    const int f7 = Otc::SEA_FLOOR;
                    const Position p7(cam.x + dx - (f7 - cam.z), cam.y + dy - (f7 - cam.z), f7);
                    const TilePtr t7 = g_map.getTile(p7);
                    std::string ids;
                    if (!t7) ids = "SEM-TILE";
                    else {
                        int k = 0;
                        for (const ThingPtr& th : t7->getThings()) { if (++k > 4) break; ids += stdext::format("%u,", (unsigned)th->getId()); }
                        if (ids.empty()) ids = "VAZIO";
                    }
                    lista += stdext::format("(%d,%d:%s)", dx, dy, ids.c_str());
                }
            }
        }
    }
    static int s_antes = -1, s_n = 0;
    if (furos != s_antes && furos >= 3 && ++s_n <= 120) {
        const LocalPlayerPtr lp = g_game.getLocalPlayer();
        const Position pp = lp ? lp->getPosition() : Position();
        g_logger.error(stdext::format(
            "[FURO-VISIVEL] #%d %d de %d celulas sem chao | camera=%s centro=%s jogador=%s | celulas(dx,dy): %s",
            s_n, furos, w * h, stdext::to_string(cam).c_str(),
            stdext::to_string(g_map.getCentralPosition()).c_str(), stdext::to_string(pp).c_str(), lista.c_str()));
    }
    s_antes = furos;
}

void MapView::drawMapBackground(const Rect& rect, const TilePtr& crosshairTile) {
    Position cameraPosition = getCameraPosition();
    if (cameraPosition.isValid() && g_map.getTile(cameraPosition))
        sdLoginMarco("PRIMEIRO QUADRO COM MAPA (tile do jogador existe)", -1);
    diagFuroVisivel(cameraPosition, getVisibleDimension());
    if (m_mustUpdateVisibleTilesCache) {
        updateVisibleTilesCache();
    }

    // [FARM] Desliga a luz no farm: o servidor manda broadcast de dia/noite, e
    // de NOITE (intensity ~40) a superficie renderiza PRETA no blend multiplo --
    // so criaturas (que emitem luz) aparecem. Medido na P1: mapa preto, minimap
    // ok. O bot precisa ENXERGAR pra cacar e nao liga pra ambiencia; sem luz o
    // mapa fica sempre visivel e ainda pula o custo do LightView. Gateado por
    // FARM_NATIVE -> jogador normal mantem a luz.
    static const bool s_farm = std::getenv("FARM_NATIVE") != nullptr;
    if (s_farm) {
        m_drawLight = false;
    } else if (g_game.getFeature(Otc::GameForceLight)) {
        m_drawLight = true;
        m_minimumAmbientLight = 0.05f;
    }

    Rect srcRect = calcFramebufferSource(rect.size());
    g_drawQueue->setFrameBuffer(rect, m_optimizedSize, srcRect);

    if (m_drawLight) {
        Light ambientLight;
        if (cameraPosition.z <= Otc::SEA_FLOOR)
            ambientLight = g_map.getLight();
        if (!m_lightTexture || m_lightTexture->getSize() != m_drawDimension)
            m_lightTexture = TexturePtr(new Texture(m_drawDimension, false, true));
        m_lightView = std::make_unique<LightView>(m_lightTexture, m_drawDimension, rect, srcRect, ambientLight.color,
                                                  std::max<int>(m_minimumAmbientLight * 255, ambientLight.intensity));
    }

    for (int z = m_cachedLastVisibleFloor; z >= m_cachedFirstFadingFloor; --z) {
        float fading = 1.0;
        if (m_floorFading > 0) {
            fading = 0.;
            if (m_floorFading > 0) {
                fading = stdext::clamp<float>((float)m_fadingFloorTimers[z].elapsed_millis() / (float)m_floorFading, 0.f, 1.f);
                if (z < m_cachedFirstVisibleFloor)
                    fading = 1.0 - fading;
            }
            if (fading == 0) break;
        }

        size_t floorStart = g_drawQueue->size();
        drawFloor(z, cameraPosition, crosshairTile);

        if (fading < 0.99)
            g_drawQueue->setOpacity(floorStart, fading);
    }

} 

void MapView::drawFloor(short floor, const Position& cameraPosition, const TilePtr& crosshairTile)
{
    if (floor < 0 || floor > Otc::MAX_Z)
        return;

    auto& tiles = m_cachedVisibleTiles[floor];
    size_t lightFloorStart = m_lightView ? m_lightView->size() : 0;

    // light
    if (m_lightView) {
        for (auto& tile : tiles) {
            Point tileDrawPos = transformPositionTo2D(tile->getPosition(), cameraPosition);
            ItemPtr ground = tile->getGround();
            if (ground && ground->isGround() && !ground->isTranslucent()) {
                m_lightView->setFieldBrightness(tileDrawPos, lightFloorStart, 0);
            }
        }
    }

    if (g_game.getFeature(Otc::GameMapDrawGroundFirst)) {
        // ground
        for (auto& tile : tiles) {
            Point tileDrawPos = transformPositionTo2D(tile->getPosition(), cameraPosition);
            tile->drawGround(tileDrawPos, m_lightView.get());
        }
        // bottom, creatures, top
        for (auto& tile : tiles) {
            Point tileDrawPos = transformPositionTo2D(tile->getPosition(), cameraPosition);

            tile->drawBottom(tileDrawPos, m_lightView.get());

            if (m_crosshair && tile == crosshairTile) {
                g_drawQueue->addTexturedRect(Rect(tileDrawPos, tileDrawPos + g_sprites.spriteSize() - 1),
                                             m_crosshair, Rect(0, 0, m_crosshair->getSize()));
            }

            tile->drawCreatures(tileDrawPos, m_lightView.get());
            tile->drawTop(tileDrawPos, m_lightView.get());
        }
    } else {
        // ground, bottom, creatures, top
        for (auto& tile : tiles) {
            Point tileDrawPos = transformPositionTo2D(tile->getPosition(), cameraPosition);

            if (m_lightView) {
                ItemPtr ground = tile->getGround();
                if (ground && ground->isGround() && !ground->isTranslucent()) {
                    m_lightView->setFieldBrightness(tileDrawPos, lightFloorStart, 0);
                }
            }

            tile->drawGround(tileDrawPos, m_lightView.get());

            tile->drawBottom(tileDrawPos, m_lightView.get());

            if (m_crosshair && tile == crosshairTile) {
                g_drawQueue->addTexturedRect(Rect(tileDrawPos, tileDrawPos + g_sprites.spriteSize() - 1),
                                             m_crosshair, Rect(0, 0, m_crosshair->getSize()));
            }

            tile->drawCreatures(tileDrawPos, m_lightView.get());
            tile->drawTop(tileDrawPos, m_lightView.get());
        }
    }

    for (const MissilePtr& missile : g_map.getFloorMissiles(floor)) {
        missile->draw(transformPositionTo2D(missile->getPosition(), cameraPosition), true, m_lightView.get());
    }
}


void MapView::drawMapForeground(const Rect& rect)
{
    // this could happen if the player position is not known yet
    Position cameraPosition = getCameraPosition();
    if (!cameraPosition.isValid())
        return;

    Rect srcRect = calcFramebufferSource(rect.size());
    Point drawOffset = srcRect.topLeft();
    float horizontalStretchFactor = rect.width() / (float)srcRect.width();
    float verticalStretchFactor = rect.height() / (float)srcRect.height();

    // creatures
    std::vector<std::pair<CreaturePtr, Point>> creatures;
    for (const CreaturePtr& creature : g_map.getSpectatorsInRangeEx(cameraPosition, false, m_visibleDimension.width() / 2, m_visibleDimension.width() / 2 + 1, m_visibleDimension.height() / 2, m_visibleDimension.height() / 2 + 1)) {
        if (!creature->canBeSeen())
            continue;

        PointF jumpOffset = creature->getJumpOffset();
        Point creatureOffset = Point(16 * g_sprites.getOffsetFactor() - creature->getDisplacementX(), -creature->getDisplacementY() - 2 * g_sprites.getOffsetFactor());
        Position pos = creature->getPrewalkingPosition();
        Point p = transformPositionTo2D(pos, cameraPosition) - drawOffset;
        p += (creature->getDrawOffset() + creatureOffset) - Point(jumpOffset.x, jumpOffset.y);
        p.x = p.x * horizontalStretchFactor;
        p.y = p.y * verticalStretchFactor;
        p += rect.topLeft();
        creatures.push_back(std::make_pair(creature, p));
    }

    for (auto& c : creatures) {
        int flags = Otc::DrawIcons;
        if (m_drawNames) { flags |= Otc::DrawNames; }
        if ((!c.first->isLocalPlayer() || m_drawPlayerBars) && !m_drawHealthBarsOnTop) {
            if (m_drawHealthBars) { flags |= Otc::DrawBars; }
            if (m_drawManaBar) { flags |= Otc::DrawManaBar; }
        }
        c.first->drawInformation(c.second, g_map.isCovered(c.first->getPrewalkingPosition(), m_cachedFirstVisibleFloor), rect, flags);
    }

    if (m_lightView) {
        g_drawQueue->add(m_lightView.release());
    }

    // texts
    int limit = g_adaptiveRenderer.textsLimit();
    for (int i = 0; i < 2; ++i) {
        for (const StaticTextPtr& staticText : g_map.getStaticTexts()) {
            Position pos = staticText->getPosition();

            if (pos.z != cameraPosition.z && staticText->getMessageMode() == Otc::MessageNone)
                continue;
            if ((staticText->getMessageMode() != Otc::MessageSay && staticText->getMessageMode() != Otc::MessageYell)) {
                if (i == 0)
                    continue;
            } else if (i == 1)
                continue;

            Point p = transformPositionTo2D(pos, cameraPosition) - drawOffset + Point(8, 0) * g_sprites.getOffsetFactor();
            p.x *= horizontalStretchFactor;
            p.y *= verticalStretchFactor;
            p += rect.topLeft();
            staticText->drawText(p, rect);
            if (--limit == 0)
                break;
        }
    }

    limit = g_adaptiveRenderer.textsLimit();
    for (const AnimatedTextPtr& animatedText : g_map.getAnimatedTexts()) {
        Position pos = animatedText->getPosition();

        if (pos.z != cameraPosition.z)
            continue;

        Point p = transformPositionTo2D(pos, cameraPosition) - drawOffset + Point(16, 8) * g_sprites.getOffsetFactor();
        p.x *= horizontalStretchFactor;
        p.y *= verticalStretchFactor;
        p += rect.topLeft();
        animatedText->drawText(p, rect);
        if (--limit == 0)
            break;
    }

    // tile texts
    drawTileTexts(rect, srcRect);

    // bars on top
    if (m_drawHealthBarsOnTop) {
        for (auto& c : creatures) {
            int flags = 0;
            if ((!c.first->isLocalPlayer() || m_drawPlayerBars)) {
                if (m_drawHealthBars) { flags |= Otc::DrawBars; }
                if (m_drawManaBar) { flags |= Otc::DrawManaBar; }
            }
            c.first->drawInformation(c.second, g_map.isCovered(c.first->getPrewalkingPosition(), m_cachedFirstVisibleFloor), rect, flags);
        }
    }
	
	drawTileWidget(rect, srcRect);
}


void MapView::updateVisibleTilesCache()
{
    int prevFirstVisibleFloor = m_cachedFirstVisibleFloor;
    m_cachedFirstVisibleFloor = calcFirstVisibleFloor(false);
    m_cachedFirstFadingFloor = calcFirstVisibleFloor(true);
    m_cachedLastVisibleFloor = calcLastVisibleFloor();

    VALIDATE(m_cachedFirstVisibleFloor >= 0 && m_cachedLastVisibleFloor >= 0 &&
            m_cachedFirstVisibleFloor <= Otc::MAX_Z && m_cachedLastVisibleFloor <= Otc::MAX_Z);

    if(m_cachedLastVisibleFloor < m_cachedFirstVisibleFloor)
        m_cachedLastVisibleFloor = m_cachedFirstVisibleFloor;

    m_mustUpdateVisibleTilesCache = false;

    // there is no tile to render on invalid positions
    Position cameraPosition = getCameraPosition();
    if (!cameraPosition.isValid()) {
        return;
    }

    // [BOX] A faixa preta e, literalmente, a diferenca entre a camera (posicao
    // de prewalk do jogador, que manda no que e DESENHADO) e o centro do mapa
    // (que manda em onde os tiles foram GRAVADOS). Com os dois alinhados nao ha
    // faixa; dx/dy sao a largura e a altura dela naquele frame. So loga quando
    // divergem, senao seria uma linha por frame.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        const Position central = g_map.getCentralPosition();
        if (central.isValid()) {
            const int dx = (int)cameraPosition.x - (int)central.x;
            const int dy = (int)cameraPosition.y - (int)central.y;
            const int dz = (int)cameraPosition.z - (int)central.z;
            // [BOX] Calcula a FAIXA, nao so a divergencia. Dois defeitos da
            // versao anterior, que e minha:
            //  (1) so emitia quando (dx||dy||dz), entao uma faixa PERMANENTE
            //      causada por painel largo demais -- que existe justamente com
            //      dx=dy=dz=0 -- era literalmente invisivel no log. Passei o dia
            //      procurando uma divergencia que talvez nem seja a causa.
            //  (2) divergencia nao e faixa: a folga entre a janela visivel e o
            //      aware range absorve boa parte dos deslocamentos.
            //
            // A regra foi derivada duas vezes, de forma independente, e as duas
            // fecharam (mapview.cpp:422 vco, :559 recorte de 1 tile, :657
            // transformPositionTo2D; do outro lado protocolgameparse.cpp:8491
            // setFloorDescription grava em [central-left+off, central+right+off]):
            //     oeste = max(0, h - aware.left  - (dx+dz))
            //     leste = max(0, h - aware.right + (dx+dz))
            //     norte = max(0, v - aware.top   - (dy+dz))
            //     sul   = max(0, v - aware.bottom+ (dy+dz))
            // com h=(W-1)/2 e v=(H-1)/2 da dimensao VISIVEL.
            //
            // m_visibleDimension nunca foi logado em lugar nenhum deste client,
            // e e ele que decide se a faixa e permanente: com W=15 (h=7) a folga
            // absorve tudo e nao deveria haver faixa; se o log mostrar W maior,
            // a faixa e de VIEWPORT e nao tem nada a ver com drift de centro.
            const Size vis = m_visibleDimension;
            const AwareRange ar = g_map.getAwareRange();
            // CORRECAO 22/09/2026: a conta usava m_visibleDimension (15x11),
            // mas quem e DESENHADO e m_drawDimension (visivel + (3,3) = 18x14),
            // ancorado na CAMERA via m_virtualCenterOffset. Como o parse escreve
            // exatamente [centro-left, centro+right] x [centro-top, centro+bottom]
            // -- a mesma caixa 18x14, so que ancorada no CENTRO -- a folga entre
            // as duas e ZERO, e a parte descoberta e simplesmente o deslocamento
            // camera-centro. Derivacao: desenhado = [cam-left, cam+right];
            // escrito = [cen-left, cen+right]; cam = cen + dx  =>
            //   descoberto a oeste = max(0, -dx)   descoberto a leste = max(0, +dx)
            // Com a formula antiga (meia-largura 7 contra left 8 / right 9) o
            // resultado dava 0 mesmo com dx=+2, e o medidor jurava que nao havia
            // faixa enquanto o jogador via duas colunas pretas.
            const int dxl = dx + dz, dyl = dy + dz;
            const int oeste = std::max<int>(0, -dxl);
            const int leste = std::max<int>(0,  dxl);
            const int norte = std::max<int>(0, -dyl);
            const int sul   = std::max<int>(0,  dyl);
            (void)vis;
            const bool temFaixa = (oeste | leste | norte | sul) != 0;
            if (dx || dy || dz || temFaixa) {
                static int s_box = 0;
                if (++s_box <= 40 || (s_box % 300) == 0)
                    g_logger.error(stdext::format(
                        "[BOX] #%d camera %s vs centro %s (dx=%+d dy=%+d dz=%+d)"
                        " | visivel=%dx%d aware L%d R%d T%d B%d"
                        " | faixa O=%d L=%d N=%d S=%d",
                        s_box, stdext::to_string(cameraPosition).c_str(),
                        stdext::to_string(central).c_str(), dx, dy, dz,
                        vis.width(), vis.height(), ar.left, ar.right, ar.top, ar.bottom,
                        oeste, leste, norte, sul));
            }
        }
    }

    // fading
    if (!m_lastCameraPosition.isValid() || m_lastCameraPosition.z != cameraPosition.z || m_lastCameraPosition.distance(cameraPosition) >= 3) { 
        for (int iz = m_cachedLastVisibleFloor; iz >= m_cachedFirstFadingFloor; --iz) {
            m_fadingFloorTimers[iz].restart(m_floorFading * 1000);
        }
    } else if (prevFirstVisibleFloor < m_cachedFirstVisibleFloor) { // showing new floor
        for (int iz = prevFirstVisibleFloor; iz < m_cachedFirstVisibleFloor; ++iz) {
            int shift = std::max<int>(0, m_floorFading - m_fadingFloorTimers[iz].elapsed_millis());
            m_fadingFloorTimers[iz].restart(shift * 1000);
        }
    } else if (prevFirstVisibleFloor > m_cachedFirstVisibleFloor) { // hiding floor
        for (int iz = m_cachedFirstVisibleFloor; iz < prevFirstVisibleFloor; ++iz) {
            int shift = std::max<int>(0, m_floorFading - m_fadingFloorTimers[iz].elapsed_millis());
            m_fadingFloorTimers[iz].restart(shift * 1000);
        }
    }

    m_lastCameraPosition = cameraPosition;

    const int numDiagonals = m_drawDimension.width() + m_drawDimension.height() - 1;
    for (auto& cachedVisibleTiles : m_cachedVisibleTiles) {
        cachedVisibleTiles.clear();
    }

    // draw from last floor (the lower) to first floor (the higher)
    for(int iz = m_cachedLastVisibleFloor; iz >= (m_floorFading ? m_cachedFirstFadingFloor : m_cachedFirstVisibleFloor); --iz) {
        for (int diagonal = 0; diagonal < numDiagonals; ++diagonal) {
            // loop current diagonal tiles
            int advance = std::max<int>(diagonal - m_drawDimension.height(), 0);
            for (int iy = diagonal - advance, ix = advance; iy >= 0 && ix < m_drawDimension.width(); --iy, ++ix) {
                // position on current floor
                //TODO: check position limits
                Position tilePos = cameraPosition.translated(ix - m_virtualCenterOffset.x, iy - m_virtualCenterOffset.y);
                // adjust tilePos to the wanted floor
                tilePos.coveredUp(cameraPosition.z - iz);
                if (const TilePtr& tile = g_map.getTile(tilePos)) {
                    if (!tile->isDrawable())
                        continue;
                    m_cachedVisibleTiles[tilePos.z].push_back(tile);
                    tile->calculateCorpseCorrection();
                }
            }
        }
    }
}

void MapView::updateGeometry(const Size& visibleDimension, const Size& optimizedSize)
{
    m_multifloor = true;
    m_visibleDimension = visibleDimension;
    m_drawDimension = visibleDimension + Size(3, 3);
    m_virtualCenterOffset = (m_drawDimension / 2 - Size(1, 1)).toPoint();
    m_visibleCenterOffset = m_virtualCenterOffset;
    m_optimizedSize = m_drawDimension * g_sprites.spriteSize();
    requestVisibleTilesCacheUpdate();
}

void MapView::onTileUpdate(const Position& pos)
{
    requestVisibleTilesCacheUpdate();
}

void MapView::onMapCenterChange(const Position& pos)
{
    requestVisibleTilesCacheUpdate();
}

void MapView::lockFirstVisibleFloor(int firstVisibleFloor)
{
    m_lockedFirstVisibleFloor = firstVisibleFloor;
    requestVisibleTilesCacheUpdate();
}

void MapView::unlockFirstVisibleFloor()
{
    m_lockedFirstVisibleFloor = -1;
    requestVisibleTilesCacheUpdate();
}

void MapView::setVisibleDimension(const Size& visibleDimension)
{
    //if(visibleDimension == m_visibleDimension)
    //    return;

    if(visibleDimension.width() % 2 != 1 || visibleDimension.height() % 2 != 1) {
        g_logger.traceError("visible dimension must be odd");
        return;
    }

    if(visibleDimension < Size(3,3)) {
        g_logger.traceError("reach max zoom in");
        return;
    }

    updateGeometry(visibleDimension, m_optimizedSize);
}

void MapView::optimizeForSize(const Size& visibleSize)
{
    updateGeometry(m_visibleDimension, visibleSize);
}

void MapView::followCreature(const CreaturePtr& creature)
{
    m_follow = true;
    m_followingCreature = creature;
    requestVisibleTilesCacheUpdate();
}

void MapView::setCameraPosition(const Position& pos)
{
    m_follow = false;
    m_customCameraPosition = pos;
    requestVisibleTilesCacheUpdate();
}

Position MapView::getPosition(const Point& point, const Size& mapSize)
{
    Position cameraPosition = getCameraPosition();

    // if we have no camera, its impossible to get the tile
    if(!cameraPosition.isValid())
        return Position();

    Rect srcRect = calcFramebufferSource(mapSize);
    float sh = srcRect.width() / (float)mapSize.width();
    float sv = srcRect.height() / (float)mapSize.height();

    Point framebufferPos = Point(point.x * sh, point.y * sv);
    Point realPos = (framebufferPos + srcRect.topLeft());
    Point centerOffset = realPos / g_sprites.spriteSize();

    Point tilePos2D = getVisibleCenterOffset() - m_drawDimension.toPoint() + centerOffset + Point(2,2);
    if(tilePos2D.x + cameraPosition.x < 0 && tilePos2D.y + cameraPosition.y < 0)
        return Position();

    Position position = Position(tilePos2D.x, tilePos2D.y, 0) + cameraPosition;

    if(!position.isValid())
        return Position();

    return position;
}

Point MapView::getPositionOffset(const Point& point, const Size& mapSize)
{
    Position cameraPosition = getCameraPosition();

    // if we have no camera, its impossible to get the tile
    if (!cameraPosition.isValid())
        return Point(0, 0);

    Rect srcRect = calcFramebufferSource(mapSize);
    float sh = srcRect.width() / (float)mapSize.width();
    float sv = srcRect.height() / (float)mapSize.height();

    Point framebufferPos = Point(point.x * sh, point.y * sv);
    Point realPos = (framebufferPos + srcRect.topLeft());
    return Point(realPos.x % g_sprites.spriteSize(), realPos.y % g_sprites.spriteSize());
}

void MapView::move(int x, int y)
{
    m_moveOffset.x += x;
    m_moveOffset.y += y;

    int32_t tmp = m_moveOffset.x / g_sprites.spriteSize();
    bool requestTilesUpdate = false;
    if(tmp != 0) {
        m_customCameraPosition.x += tmp;
        m_moveOffset.x %= g_sprites.spriteSize();
        requestTilesUpdate = true;
    }

    tmp = m_moveOffset.y / g_sprites.spriteSize();
    if(tmp != 0) {
        m_customCameraPosition.y += tmp;
        m_moveOffset.y %= g_sprites.spriteSize();
        requestTilesUpdate = true;
    }

    if(requestTilesUpdate)
        requestVisibleTilesCacheUpdate();
}

Rect MapView::calcFramebufferSource(const Size& destSize, bool inNextFrame)
{
    float scaleFactor = g_sprites.spriteSize()/(float)g_sprites.spriteSize();
    Point drawOffset = ((m_drawDimension - m_visibleDimension - Size(1,1)).toPoint()/2) * g_sprites.spriteSize();
    if(isFollowingCreature())
        drawOffset += m_followingCreature->getWalkOffset(inNextFrame) * scaleFactor;

    Size srcSize = destSize;
    Size srcVisible = m_visibleDimension * g_sprites.spriteSize();
    srcSize.scale(srcVisible, Fw::KeepAspectRatio);
    drawOffset.x += (srcVisible.width() - srcSize.width()) / 2;
    drawOffset.y += (srcVisible.height() - srcSize.height()) / 2;

    return Rect(drawOffset, srcSize);
}

int MapView::calcFirstVisibleFloor(bool forFading)
{
    int z = 7;
    // return forced first visible floor
    if(m_lockedFirstVisibleFloor != -1) {
        z = m_lockedFirstVisibleFloor;
    } else {
        Position cameraPosition = getCameraPosition();

        // this could happens if the player is not known yet
        if(cameraPosition.isValid()) {
            // avoid rendering multifloors in far views
            if(!m_multifloor) {
                z = cameraPosition.z;
            } else {
                // if nothing is limiting the view, the first visible floor is 0
                int firstFloor = 0;

                // limits to underground floors while under sea level
                if(cameraPosition.z > Otc::SEA_FLOOR)
                    firstFloor = std::max<int>(cameraPosition.z - Otc::AWARE_UNDEGROUND_FLOOR_RANGE, (int)Otc::UNDERGROUND_FLOOR);

                // loop in 3x3 tiles around the camera
                for(int ix = -1; ix <= 1 && firstFloor < cameraPosition.z && !forFading; ++ix) {
                    for(int iy = -1; iy <= 1 && firstFloor < cameraPosition.z; ++iy) {
                        Position pos = cameraPosition.translated(ix, iy);

                        // process tiles that we can look through, e.g. windows, doors
                        if((ix == 0 && iy == 0) || ((std::abs(ix) != std::abs(iy)) && g_map.isLookPossible(pos))) {
                            Position upperPos = pos;
                            Position coveredPos = pos;

                            while(coveredPos.coveredUp() && upperPos.up() && upperPos.z >= firstFloor) {
                                // check tiles physically above
                                TilePtr tile = g_map.getTile(upperPos);
                                if(tile && tile->limitsFloorsView(!g_map.isLookPossible(pos))) {
                                    firstFloor = upperPos.z + 1;
                                    break;
                                }

                                // check tiles geometrically above
                                tile = g_map.getTile(coveredPos);
                                if(tile && tile->limitsFloorsView(g_map.isLookPossible(pos))) {
                                    firstFloor = coveredPos.z + 1;
                                    break;
                                }
                            }
                        }
                    }
                }
                z = firstFloor;
            }
        }
    }

    // just ensure the that the floor is in the valid range
    z = stdext::clamp<int>(z, 0, (int)Otc::MAX_Z);
    return z;
}

int MapView::calcLastVisibleFloor()
{
    if(!m_multifloor)
        return calcFirstVisibleFloor();

    int z = 7;

    Position cameraPosition = getCameraPosition();
    // this could happens if the player is not known yet
    if(cameraPosition.isValid()) {
        // view only underground floors when below sea level
        if(cameraPosition.z > Otc::SEA_FLOOR)
            z = cameraPosition.z + Otc::AWARE_UNDEGROUND_FLOOR_RANGE;
        else
            z = Otc::SEA_FLOOR;
    }

    if(m_lockedFirstVisibleFloor != -1)
        z = std::max<int>(m_lockedFirstVisibleFloor, z);

    // just ensure the that the floor is in the valid range
    z = stdext::clamp<int>(z, 0, (int)Otc::MAX_Z);
    return z;
}

Point MapView::transformPositionTo2D(const Position& position, const Position& relativePosition) {
    return Point((m_virtualCenterOffset.x + (position.x - relativePosition.x) - (relativePosition.z - position.z)) * g_sprites.spriteSize(),
        (m_virtualCenterOffset.y + (position.y - relativePosition.y) - (relativePosition.z - position.z)) * g_sprites.spriteSize());
}


Position MapView::getCameraPosition()
{
    // [CAMERA-PRESA] (07/09/2026) A janela de desenho e ancorada AQUI, mas a
    // caixa de tiles que o servidor descreve e ancorada no centro do mapa.
    // Medido em producao: a camera ficou IDENTICA por 40 quadros seguidos
    // (11 s) enquanto o centro andou 4 tiles -- e foi isso que abriu a faixa
    // preta na borda. Esta sonda existe para pegar a CAUSA (a suspeita e um
    // prewalk iniciado e nunca finalizado, que prende getPrewalkingPosition),
    // porque baixar o limiar da correcao fecha o buraco mas nao explica isto.
    {
        static Position s_ultima;
        static ticks_t s_desde = 0;
        static int s_avisos = 0;
        if (isFollowingCreature()) {
            const Position cam = m_followingCreature->getPrewalkingPosition();
            const Position cen = g_map.getCentralPosition();
            const ticks_t agora = g_clock.millis();
            if (cam != s_ultima) { s_ultima = cam; s_desde = agora; }
            else if (cam.isValid() && cen.isValid() && cam != cen && s_desde &&
                     agora - s_desde > 1500 && s_avisos < 40) {
                s_avisos++;
                const LocalPlayerPtr lp = g_game.getLocalPlayer();
                g_logger.error(stdext::format(
                    "[CAMERA-PRESA] #%d camera parada em %s ha %d ms enquanto o centro esta em %s "
                    "(dx=%+d dy=%+d) | andando=%d preWalk=%d",
                    s_avisos, stdext::to_string(cam).c_str(), (int)(agora - s_desde),
                    stdext::to_string(cen).c_str(), (int)cen.x - (int)cam.x, (int)cen.y - (int)cam.y,
                    lp ? (int)lp->isWalking() : -1, lp ? (int)lp->isPreWalking() : -1));
                s_desde = agora;   // nao repete a cada quadro
            }
        }
    }

    if (isFollowingCreature()) {
        return m_followingCreature->getPrewalkingPosition();
    }

    return m_customCameraPosition;
}

void MapView::setDrawLights(bool enable)
{
    m_drawLight = enable;
}

void MapView::setCrosshair(const std::string& file)     
{
    if (file == "")
        m_crosshair = nullptr;
    else
        m_crosshair = g_textures.getTexture(file);
}

/* vim: set ts=4 sw=4 et: */
