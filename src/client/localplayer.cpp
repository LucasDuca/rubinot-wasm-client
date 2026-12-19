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

#include "localplayer.h"
#include "map.h"
#include "game.h"
#include "statebridge.h"
#include "tile.h"
#include <framework/core/eventdispatcher.h>
#include <framework/graphics/graphics.h>
#include <framework/util/extras.h>

LocalPlayer::LocalPlayer()
{
    m_states = 0;
    m_vocation = 0;
    m_blessings = Otc::BlessingNone;
    m_walkLockExpiration = 0;

    m_skillsLevel.resize(Otc::LastSkill + 1, 0);
    m_skillsBaseLevel.resize(Otc::LastSkill + 1, 0);
    m_skillsLevelPercent.resize(Otc::LastSkill + 1, 0);

    m_health = -1;
    m_maxHealth = -1;
    m_freeCapacity = -1;
    m_experience = -1;
    m_level = -1;
    m_levelPercent = -1;
    m_mana = -1;
    m_maxMana = -1;
    m_magicLevel = -1;
    m_magicLevelPercent = -1;
    m_baseMagicLevel = -1;
    m_soul = -1;
    m_stamina = -1;
    m_baseSpeed = -1;
    m_regenerationTime = -1;
    m_offlineTrainingTime = -1;
    m_storeXpBoostTime = -1;
    m_totalCapacity = -1;
}

void LocalPlayer::draw(const Point& dest, bool animate, LightView* lightView)
{
    Creature::draw(dest, animate, lightView);
}


void LocalPlayer::lockWalk(int millis)
{
    m_walkLockExpiration = std::max<int>(m_walkLockExpiration, (ticks_t) g_clock.millis() + millis);
}

bool LocalPlayer::canWalk(Otc::Direction direction, bool ignoreLock)
{
    // cannot walk while locked
    if ((m_walkLockExpiration != 0 && g_clock.millis() < m_walkLockExpiration) && !ignoreLock)
        return false;

    // paralyzed
    if (m_speed == 0)
        return false;

    // last walk is not done yet
    if (m_walking && (m_walkTimer.ticksElapsed() < getStepDuration()) && !isAutoWalking() && !isServerWalking())
        return false;

    auto tile = g_map.getTile(getPrewalkingPosition(true));
    if (isPreWalking() && (!m_lastPrewalkDone || (tile && tile->isBlocking())))
        return false;

    // cannot walk while already walking
    if ((m_walking && !isAutoWalking() && !isServerWalking()) && (!isPreWalking() || !m_lastPrewalkDone))
        return false;

    // Without new walking limit only to 1 prewalk
    if (!m_preWalking.empty() && !g_game.getFeature(Otc::GameNewWalking))
        return false;

    // Limit pre walking steps
    if (m_preWalking.size() >= g_game.getMaxPreWalkingSteps()) { // max 3 extra steps
        if (m_walkTimer.ticksElapsed() >= getStepDuration() + 300)
            return true;
        return false;
    }

    if (!m_preWalking.empty()) { // disallow diagonal extented prewalking walking
        auto dir = m_position.getDirectionFromPosition(m_preWalking.back());
        if ((dir == Otc::NorthWest || dir == Otc::NorthEast || dir == Otc::SouthWest || dir == Otc::SouthEast)) {
            return false;
        }
        if (!g_map.getTile(getPrewalkingPosition())->isWalkable())
            return false;
    }

    return true;
}

// [PASSO] sonda de confirmacao de passo. Estatico porque so existe um jogador
// local; some junto com as outras sondas quando a causa estiver fechada.
static int s_filaDesde = 0;   // millis em que a fila deixou de estar vazia
static int s_drenados = 0;    // passos confirmados corretamente
static int s_perdidos = 0;    // confirmacoes que nao bateram com a fila
static int s_piorEspera = 0;  // maior latencia de confirmacao ja vista
static int s_descartados = 0; // previsoes penduradas descartadas por tempo

void LocalPlayer::walk(const Position& oldPos, const Position& newPos)
{
    if (g_extras.debugWalking) {
        g_logger.info(stdext::format("[%i] LocalPlayer::walk", (int)g_clock.millis()));
    }

    m_lastAutoWalkRetries = 0;
    // a prewalk was going on
    if (isPreWalking()) {
        for (auto it = m_preWalking.begin(); it != m_preWalking.end(); ++it) {
            if (*it == newPos) {
                // [PASSO] drenou: quanto tempo a fila ficou sem confirmacao
                if (s_filaDesde) {
                    const int espera = (int)g_clock.millis() - s_filaDesde;
                    s_drenados++;
                    if (espera > s_piorEspera) s_piorEspera = espera;
                    if (espera > 1000)
                        g_logger.error(stdext::format("[PASSO] drenagem lenta %ims fila=%i",
                            espera, (int)m_preWalking.size()));
                    s_filaDesde = 0;
                }
                m_preWalking.erase(m_preWalking.begin(), ++it);
                if (!isPreWalking()) // reset pre walking
                    updateWalk();
                return;
            }
        }

        // [PASSO] AQUI o passo se perde: o servidor confirmou uma posicao que nao
        // esta na fila, entao o cliente descarta tudo e se realinha a forca. E a
        // origem candidata da divergencia que carimba as magias com posicao velha.
        {
            s_perdidos++;
            std::string fila;
            for (const Position& p : m_preWalking)
                fila += stdext::format("%i,%i,%i ", p.x, p.y, p.z);
            g_logger.error(stdext::format(
                "[PASSO] PERDIDO #%i servidor %i,%i,%i -> %i,%i,%i | cliente %i,%i,%i | fila(%i): %s| espera=%ims | drenados=%i pior=%ims",
                s_perdidos, oldPos.x, oldPos.y, oldPos.z, newPos.x, newPos.y, newPos.z,
                m_position.x, m_position.y, m_position.z, (int)m_preWalking.size(), fila.c_str(),
                s_filaDesde ? ((int)g_clock.millis() - s_filaDesde) : 0, s_drenados, s_piorEspera));
            s_filaDesde = 0;
        }

        // invalid pre walk
        m_preWalking.clear();
        m_serverWalking = true;
        if (m_serverWalkEndEvent)
            m_serverWalkEndEvent->cancel();

        Creature::walk(oldPos, newPos);
    } else { // no prewalk was going on, this must be an server side automated walk
        m_serverWalking = true;
        if (m_serverWalkEndEvent)
            m_serverWalkEndEvent->cancel();
        m_lastAutoWalkRetries = 0;

        Creature::walk(oldPos, newPos);
    }
}

void LocalPlayer::preWalk(Otc::Direction direction)
{
    Position startPos = m_position;
    if (!m_preWalking.empty())
        startPos = m_preWalking.back();
    Position newPos = startPos.translatedToDirection(direction);

    if (m_serverWalkEndEvent)
        m_serverWalkEndEvent->cancel();

    m_lastPrewalkDone = false;
    if (m_preWalking.empty()) // [PASSO] fila saindo do vazio: comeca a contar a espera
        s_filaDesde = (int)g_clock.millis();
    m_preWalking.push_back(newPos);
    if (m_preWalking.size() > 1)
        g_map.requestVisibleTilesCacheUpdate();

    Creature::walk(startPos, newPos);
}

void LocalPlayer::cancelNewWalk(Otc::Direction dir)
{
    if (g_extras.debugWalking) {
        g_logger.info(stdext::format("[%i] cancelWalk", (int)g_clock.millis()));
    }

    bool clearedPrewalk = !m_preWalking.empty();

    // [PASSO] o servidor recusou o passo: mede se essa recusa chega mesmo, para
    // saber se o descarte por tempo e rede de seguranca ou o unico caminho.
    {
        static int s_recusas = 0;
        if (++s_recusas <= 20)
            g_logger.error(stdext::format("[PASSO] recusa do servidor #%i limpouFila=%i descartadosPorTempo=%i",
                s_recusas, (int)clearedPrewalk, s_descartados));
    }

    m_preWalking.clear();
    g_map.requestVisibleTilesCacheUpdate();

    if (clearedPrewalk) {
        stopWalk();
    }

    m_idleTimer.restart();

    if (retryAutoWalk()) return;

    if (!g_game.isIgnoringServerDirection() || !g_game.getFeature(Otc::GameNewWalking)) {
        setDirection(dir);
    }
    callLuaField("onCancelWalk", dir);
}

bool LocalPlayer::predictiveCancelWalk(const Position& pos, uint32_t predictionId, Otc::Direction dir)
{
    if (g_extras.debugPredictiveWalking) {
        g_logger.info(stdext::format("[%i] predictiveCancelWalk: %i - %i", (int)g_clock.millis(), predictionId, (int)m_preWalking.size()));
    }

    m_walkMatrix.update(pos, predictionId); // for debugging, not used

    for (auto it = m_preWalking.begin(); it != m_preWalking.end(); ++it) {
        if (*it != pos) {
            continue;
        }
        if (g_extras.debugPredictiveWalking) {
            g_logger.info(stdext::format("[%i] predictiveCancelWalk: canceling walk", (int)g_clock.millis()));
        }

        if (it == m_preWalking.begin()) {
            cancelNewWalk(dir);
            return true;
        }
        while (it != m_preWalking.end()) {
            it = m_preWalking.erase(it);
        }

        m_walkTimer.restart();
        m_walkTimer.adjust(-(getStepDuration(true) + 50));
        updateWalk();
        g_map.requestVisibleTilesCacheUpdate();

        return true;
    }

    return false;
}

bool LocalPlayer::retryAutoWalk()
{
    if (m_autoWalkDestination.isValid()) {
        g_game.stop();
        auto self = asLocalPlayer();

        if (m_lastAutoWalkRetries <= 3) {
            if (m_autoWalkContinueEvent)
                m_autoWalkContinueEvent->cancel();
            m_autoWalkContinueEvent = g_dispatcher.scheduleEvent(std::bind(&LocalPlayer::autoWalk, asLocalPlayer(), m_autoWalkDestination, true), 200);
            self->m_lastAutoWalkRetries += 1;
            return true;
        } else {
            self->m_autoWalkDestination = Position();
        }
    }
    return false;
}


bool LocalPlayer::autoWalk(Position destination, bool retry)
{
    // reset state
    m_autoWalkDestination = Position();
    m_lastAutoWalkPosition = Position();
    if (m_autoWalkContinueEvent)
        m_autoWalkContinueEvent->cancel();
    m_autoWalkContinueEvent = nullptr;

    if (!retry)
        m_lastAutoWalkRetries = 0;

    if (destination == getPrewalkingPosition())
        return true;

    m_autoWalkDestination = destination;
    auto self(asLocalPlayer());
    g_map.findPathAsync(getPrewalkingPosition(), destination, [self](PathFindResult_ptr result) {
        if (self->m_autoWalkDestination != result->destination)
            return;
        if (g_extras.debugWalking) {
            g_logger.info(stdext::format("Async path search finished with complexity %i/50000", result->complexity));
        }

        if (result->status != Otc::PathFindResultOk) {
            if (self->m_lastAutoWalkRetries > 0 && self->m_lastAutoWalkRetries <= 3) { // try again in 300, 700, 1200 ms if canceled by server
                self->m_autoWalkContinueEvent = g_dispatcher.scheduleEvent(std::bind(&LocalPlayer::autoWalk, self, result->destination, true), 200 + self->m_lastAutoWalkRetries * 100);
                return;
            }
            self->m_autoWalkDestination = Position();
            self->callLuaField("onAutoWalkFail", result->status);
            return;
        }

        if (!g_game.getFeature(Otc::GameNewWalking) && result->path.size() > 127)
            result->path.resize(127);
        else if (result->path.size() > 4095)
            result->path.resize(4095);

        if (result->path.empty()) {
            self->m_autoWalkDestination = Position();
            self->callLuaField("onAutoWalkFail", result->status);
            return;
        }

        auto finalAutowalkPos = self->getPrewalkingPosition().translatedToDirections(result->path).back();
        if (self->m_autoWalkDestination != finalAutowalkPos) {
            self->m_lastAutoWalkPosition = finalAutowalkPos;
        }

        g_game.autoWalk(result->path, result->start);
    });

    if (!retry)
        lockWalk();
    return true;
}

void LocalPlayer::cancelWalk(Otc::Direction direction)
{
    if (g_game.getFeature(Otc::GameNewWalking)) {
        return;
    }

    return cancelNewWalk(direction);
}

void LocalPlayer::stopAutoWalk()
{
    m_autoWalkDestination = Position();
    m_lastAutoWalkPosition = Position();

    if (m_autoWalkContinueEvent) {
        m_autoWalkContinueEvent->cancel();
        m_autoWalkContinueEvent = nullptr;
    }
}

void LocalPlayer::stopWalk() {
    if (g_extras.debugWalking) {
        g_logger.info(stdext::format("[%i] stopWalk", (int)g_clock.millis()));
    }

    Creature::stopWalk(); // will call terminateWalk

    m_preWalking.clear();
}

void LocalPlayer::updateWalkOffset(uint8 totalPixelsWalked, bool inNextFrame)
{
    // pre walks offsets are calculated in the oposite direction
    if(isPreWalking()) {
        Point& walkOffset = inNextFrame ? m_walkOffsetInNextFrame : m_walkOffset;
        walkOffset = Point(0,0);
        if(m_walkDirection == Otc::North || m_walkDirection == Otc::NorthEast || m_walkDirection == Otc::NorthWest)
            walkOffset.y = -totalPixelsWalked;
        else if(m_walkDirection == Otc::South || m_walkDirection == Otc::SouthEast || m_walkDirection == Otc::SouthWest)
            walkOffset.y = totalPixelsWalked;

        if(m_walkDirection == Otc::East || m_walkDirection == Otc::NorthEast || m_walkDirection == Otc::SouthEast)
            walkOffset.x = totalPixelsWalked;
        else if(m_walkDirection == Otc::West || m_walkDirection == Otc::NorthWest || m_walkDirection == Otc::SouthWest)
            walkOffset.x = -totalPixelsWalked;
    } else
        Creature::updateWalkOffset(totalPixelsWalked, inNextFrame);
}

void LocalPlayer::updateWalk()
{
    if (!m_walking)
        return;

    // Previsao pendurada: se o servidor nao confirmou o passo muito depois do
    // tempo de um passo, a confirmacao nao vem mais. Sem isso o cliente ficava
    // preso na previsao — medido ate 25050ms — desenhando-se um tile fora de
    // onde o servidor o enxerga. Confirmacoes legitimas chegaram entre 17ms e
    // 2466ms, entao o limite fica bem acima da pior confirmacao real e so pega
    // previsao que o servidor recusou. Descartar realinha a camera, que segue
    // getPrewalkingPosition().
    if (isPreWalking() && s_filaDesde && ((int)g_clock.millis() - s_filaDesde) > 3000) {
        g_logger.error(stdext::format("[PASSO] previsao pendurada %ims descartada (fila=%i)",
            (int)g_clock.millis() - s_filaDesde, (int)m_preWalking.size()));
        s_filaDesde = 0;
        s_descartados++;
        m_preWalking.clear();
        g_map.requestVisibleTilesCacheUpdate();
        stopWalk();
        return;
    }

    Creature::updateWalk();

    // terminate walk only when client and server side walk are completed
    if (m_walking && m_walkTimer.ticksElapsed() >= getStepDuration()) {
        m_lastPrewalkDone = true;
        if (!isPreWalking()) {
            terminateWalk();
        }
    }
}

void LocalPlayer::terminateWalk()
{
    if (g_extras.debugWalking) {
        g_logger.info(stdext::format("[%i] terminateWalk", (int)g_clock.millis()));
    }

    Creature::terminateWalk();
    m_idleTimer.restart();
    m_preWalking.clear();
    m_walking = false;

    if(m_serverWalking) {
        if(m_serverWalkEndEvent)
            m_serverWalkEndEvent->cancel();
        auto self = asLocalPlayer();
        m_serverWalkEndEvent = g_dispatcher.scheduleEvent([self] {
            self->m_serverWalking = false;
        }, 100);
    }

    callLuaField("onWalkFinish");
}

void LocalPlayer::onAppear()
{
    Creature::onAppear();

    /* Does not seem to be needed anymore
    // on teleports lock the walk
    if(!m_oldPosition.isInRange(m_position,1,1))
        lockWalk();
    */
}

void LocalPlayer::onPositionChange(const Position& newPos, const Position& oldPos)
{
    Creature::onPositionChange(newPos, oldPos);

    if(newPos == m_autoWalkDestination)
        stopAutoWalk();
    else if(m_autoWalkDestination.isValid() && newPos == m_lastAutoWalkPosition)
        autoWalk(m_autoWalkDestination);

    m_walkMatrix.updatePosition(newPos);

    // [CENTRO-SEGUE] O centro do mapa TEM de acompanhar o jogador.
    //
    // Neste servidor o centro so avanca pelas fatias de mapa (0x65-0x68) que o
    // servidor manda a cada passo. Quando uma confirmacao demora (medido:
    // "[PASSO] previsao pendurada 3004ms descartada"), o centro fica para tras --
    // observei 30 tiles de defasagem so cacando, sem teleporte nenhum. E o pior
    // nao e a camera: a caixa de "aware range" e centrada no centro, entao os
    // tiles em volta do JOGADOR passam a ser considerados fora de alcance e sao
    // DESCARTADOS. Quando o vigia de 1x/s re-centra, eles ja se foram -- tela
    // preta com criaturas flutuando -- e nao ha como pedi-los de volta: medi que
    // o RubinOT IGNORA o ClientChangeMapAwareRange (pedido enviado, zero 0x4B).
    //
    // Corrigir aqui e barato e imediato: assim que a posicao do jogador muda mais
    // que 1 tile do centro, re-centro. Nao mexe no caminho de caminhada normal
    // (passo de 1 tile continua com o centro sendo movido pelas fatias).
    if (g_game.getFeature(Otc::GameRubinotProtocol) && newPos.isValid()) {
        const Position c = g_map.getCentralPosition();
        // [ANDAR-DUPLO] O passo de ANDAR nao e nosso -- e do 0xBE/0xBF.
        //
        // Sem GameMapMovePosition (desligada neste fork), parseFloorChangeUp/Down
        // leem `pos = g_map.getCentralPosition()` e aplicam pos.z-- / pos.z++ por
        // cima. O centro e um ACUMULADOR cujo dono e o servidor. Se re-centrarmos
        // aqui -- que roda no 0x6D, ANTES do 0xBE/0xBF -- esse pacote soma o
        // delta dele numa base ja adiantada e o centro para num andar que o
        // jogador NUNCA ocupou. Medido em jogo:
        //   [CENTRO-SEGUE] centro ...7 -> jogador ...6   (nos movemos p/ z=6)
        //   [ORFA-SALVA]   central=32255 31143 5         (o 0xBE desceu de novo)
        //   [CENTRO-SEGUE] centro ...5 -> jogador ...6   (consertando o estrago)
        // Com o centro no andar fantasma, o despejo do removeUnawareThings roda
        // ancorado no z errado e as fatias 0x65-0x68 sao gravadas no andar errado
        // -- e a fileira que some ao trocar de andar.
        //
        // |dz| > 1 continua conosco: nenhum 0xBE/0xBF pula dois andares de uma
        // vez, entao ali o re-centro e a unica saida e nao ha passo duplo.
        const int dz = std::abs((int)c.z - (int)newPos.z);
        const bool longeXY = std::abs((int)c.x - (int)newPos.x) > 1 ||
                             std::abs((int)c.y - (int)newPos.y) > 1;
        if (c.isValid() && (dz > 1 || (dz == 0 && longeXY))) {
            static int s_cs = 0;
            if (++s_cs <= 30 || (s_cs % 200) == 0)
                g_logger.error(stdext::format(
                    "[CENTRO-SEGUE] #%d centro %s -> jogador %s (evitando descarte de tiles)",
                    s_cs, stdext::to_string(c).c_str(), stdext::to_string(newPos).c_str()));
            g_map.setCentralPosition(newPos);
        }
    }
}

void LocalPlayer::turn(Otc::Direction direction)
{
    Creature::setDirection(direction);
    callLuaField("onTurn", direction);
}

void LocalPlayer::setStates(int states)
{
    if(m_states != states) {
        int oldStates = m_states;
        m_states = states;

        callLuaField("onStatesChange", states, oldStates);
    }
}

void LocalPlayer::setSkill(uint8_t skill, int level, int levelPercent)
{
    if(skill >= m_skillsLevel.size()) {
        m_skillsLevel.resize(skill + 1, 0);
        m_skillsBaseLevel.resize(skill + 1, 0);
        m_skillsLevelPercent.resize(skill + 1, 0);
    }

    int oldLevel = m_skillsLevel[skill];
    int oldLevelPercent = m_skillsLevelPercent[skill];

    if(level != oldLevel || levelPercent != oldLevelPercent) {
        m_skillsLevel[skill] = level;
        m_skillsLevelPercent[skill] = levelPercent;

        callLuaField("onSkillChange", skill, level, levelPercent, oldLevel, oldLevelPercent);
    }
}

void LocalPlayer::setBaseSkill(uint8_t skill, int baseLevel)
{
    if (skill >= m_skillsLevel.size()) {
        m_skillsLevel.resize(skill + 1, 0);
        m_skillsBaseLevel.resize(skill + 1, 0);
        m_skillsLevelPercent.resize(skill + 1, 0);
    }

    int oldBaseLevel = m_skillsBaseLevel[skill];
    if(baseLevel != oldBaseLevel) {
        m_skillsBaseLevel[skill] = baseLevel;

        callLuaField("onBaseSkillChange", skill, baseLevel, oldBaseLevel);
    }
}

void LocalPlayer::setHealth(double health, double maxHealth)
{
    if(m_health != health || m_maxHealth != maxHealth) {
        double oldHealth = m_health;
        double oldMaxHealth = m_maxHealth;
        m_health = health;
        m_maxHealth = maxHealth;

        callLuaField("onHealthChange", health, maxHealth, oldHealth, oldMaxHealth);

        // cannot walk while dying
        if(health == 0) {
            if(isPreWalking())
                stopWalk();
            lockWalk();
        }
    }
}

void LocalPlayer::setFreeCapacity(double freeCapacity)
{
    if(m_freeCapacity != freeCapacity) {
        double oldFreeCapacity = m_freeCapacity;
        m_freeCapacity = freeCapacity;

        callLuaField("onFreeCapacityChange", freeCapacity, oldFreeCapacity);
    }
}

void LocalPlayer::setTotalCapacity(double totalCapacity)
{
    if(m_totalCapacity != totalCapacity) {
        double oldTotalCapacity = m_totalCapacity;
        m_totalCapacity = totalCapacity;

        callLuaField("onTotalCapacityChange", totalCapacity, oldTotalCapacity);
    }
}

void LocalPlayer::setExperience(double experience)
{
    if(m_experience != experience) {
        double oldExperience = m_experience;
        m_experience = experience;

        callLuaField("onExperienceChange", experience, oldExperience);
    }
}

void LocalPlayer::setLevel(double level, double levelPercent)
{
    if(m_level != level || m_levelPercent != levelPercent) {
        double oldLevel = m_level;
        double oldLevelPercent = m_levelPercent;
        m_level = level;
        m_levelPercent = levelPercent;

        callLuaField("onLevelChange", level, levelPercent, oldLevel, oldLevelPercent);
    }
}

void LocalPlayer::setMana(double mana, double maxMana)
{
    if(m_mana != mana || m_maxMana != maxMana) {
        double oldMana = m_mana;
        double oldMaxMana = m_maxMana;
        m_mana = mana;
        m_maxMana = maxMana;

        callLuaField("onManaChange", mana, maxMana, oldMana, oldMaxMana);
    }
}

void LocalPlayer::setMagicLevel(double magicLevel, double magicLevelPercent)
{
    if(m_magicLevel != magicLevel || m_magicLevelPercent != magicLevelPercent) {
        double oldMagicLevel = m_magicLevel;
        double oldMagicLevelPercent = m_magicLevelPercent;
        m_magicLevel = magicLevel;
        m_magicLevelPercent = magicLevelPercent;

        callLuaField("onMagicLevelChange", magicLevel, magicLevelPercent, oldMagicLevel, oldMagicLevelPercent);
    }
}

void LocalPlayer::setBaseMagicLevel(double baseMagicLevel)
{
    if(m_baseMagicLevel != baseMagicLevel) {
        double oldBaseMagicLevel = m_baseMagicLevel;
        m_baseMagicLevel = baseMagicLevel;

        callLuaField("onBaseMagicLevelChange", baseMagicLevel, oldBaseMagicLevel);
    }
}

void LocalPlayer::setSoul(double soul)
{
    if(m_soul != soul) {
        double oldSoul = m_soul;
        m_soul = soul;

        callLuaField("onSoulChange", soul, oldSoul);
    }
}

void LocalPlayer::setStamina(double stamina)
{
    if(m_stamina != stamina) {
        double oldStamina = m_stamina;
        m_stamina = stamina;

        callLuaField("onStaminaChange", stamina, oldStamina);
    }
}

void LocalPlayer::setInventoryItem(Otc::InventorySlot inventory, const ItemPtr& item)
{
    if(inventory >= Otc::LastInventorySlot) {
        g_logger.traceError("invalid slot");
        return;
    }

    if(m_inventoryItems[inventory] != item) {
        ItemPtr oldItem = m_inventoryItems[inventory];
        m_inventoryItems[inventory] = item;

        callLuaField("onInventoryChange", inventory, item, oldItem);
        g_stateBridge.onInventory((int)inventory, item); // [SSP]
    }
}

void LocalPlayer::setVocation(int vocation)
{
    if(m_vocation != vocation) {
        int oldVocation = m_vocation;
        m_vocation = vocation;

        callLuaField("onVocationChange", vocation, oldVocation);
    }
}

void LocalPlayer::setPremium(bool premium)
{
    if(m_premium != premium) {
        m_premium = premium;

        callLuaField("onPremiumChange", premium);
    }
}

void LocalPlayer::setRegenerationTime(double regenerationTime)
{
    if(m_regenerationTime != regenerationTime) {
        double oldRegenerationTime = m_regenerationTime;
        m_regenerationTime = regenerationTime;

        callLuaField("onRegenerationChange", regenerationTime, oldRegenerationTime);
    }
}

void LocalPlayer::setOfflineTrainingTime(double offlineTrainingTime)
{
    if(m_offlineTrainingTime != offlineTrainingTime) {
        double oldOfflineTrainingTime = m_offlineTrainingTime;
        m_offlineTrainingTime = offlineTrainingTime;

        callLuaField("onOfflineTrainingChange", offlineTrainingTime, oldOfflineTrainingTime);
    }
}

void LocalPlayer::setStoreXpBoostTime(double storeXpBoostTime)
{
    if(m_storeXpBoostTime != storeXpBoostTime) {
        double oldStoreXpBoostTime = m_storeXpBoostTime;
        m_storeXpBoostTime = storeXpBoostTime;

        callLuaField("onStoreXpBoostChange", storeXpBoostTime, oldStoreXpBoostTime);
    }
}

void LocalPlayer::setSpells(const std::vector<int>& spells)
{
    if(m_spells != spells) {
        std::vector<int> oldSpells = m_spells;
        m_spells = spells;

        callLuaField("onSpellsChange", spells, oldSpells);
    }
}

void LocalPlayer::setBlessings(int blessings)
{
    if(blessings != m_blessings) {
        int oldBlessings = m_blessings;
        m_blessings = blessings;

        callLuaField("onBlessingsChange", blessings, oldBlessings);
    }
}

bool LocalPlayer::hasSight(const Position& pos)
{
    return m_position.isInRange(pos, g_map.getAwareRange().left - 1, g_map.getAwareRange().top - 1);
}
