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

#include "tile.h"
#include <map>
#include <set>
#include <algorithm>
#include <framework/core/clock.h>
#include <framework/core/eventdispatcher.h>
#include "item.h"
#include "thingtypemanager.h"
#include "map.h"
#include "game.h"
#include "localplayer.h"
#include "effect.h"
#include "protocolgame.h"
#include "lightview.h"
#include "spritemanager.h"
#include <framework/graphics/fontmanager.h>
#include <framework/util/extras.h>
#include <framework/core/adaptiverenderer.h>

Tile::Tile(const Position& position) :
    m_position(position),
    m_drawElevation(0),
    m_minimapColor(0),
    m_flags(0)
{
}


// ---------------------------------------------------------------------------
// [FANTASMA] Conta criaturas que continuam sendo DESENHADAS depois de saírem do
// mapa. Com o protocolo limpo (1 falha de posicao na ultima sessao) e o bug
// ainda na tela, o desenho e o unico suspeito que sobra -- mas ha DOIS caminhos
// que desenham criatura (m_things e m_walkingCreatures) e ate agora nao havia
// como saber por qual o fantasma entra. Este contador separa os dois.
//
// Nao loga por frame (seriam milhares por segundo): acumula e resume 1x/s.
// ---------------------------------------------------------------------------
// [SEMENTE] Qual operacao esta mexendo no mapa NESTE instante.
//
// Definidos aqui (nao static) para o parser e o Map poderem escrever. Codigos
// sinteticos para o que NAO vem de opcode: 0xE0 = despejo por aware range,
// 0xE1 = cleanTile. Sao as duas unicas operacoes que tiram criatura de um tile
// sem o servidor ter mandado.
unsigned g_ctxOpcode = 0;
unsigned g_ctxMsg    = 0;

namespace {
    // Ultima operacao que adicionou ou removeu cada criatura de um tile.
    // 'A' = addThing, 'R' = removeThing.
    struct TouchRec { unsigned op = 0, msg = 0; Position pos; char act = '?'; };
    std::map<uint32, TouchRec> g_touch;
}

// [Build 2] Acessor do ultimo toque de uma criatura, para a recuperacao do 0x6D
// (parseCreatureMove) desambiguar a orfa INVISIVEL por RECENCIA (msg) +
// PROXIMIDADE (pos). g_touch e file-local (anon ns), entao a exposicao para
// outra TU e por esta funcao de linkagem externa. Devolve false se a criatura
// nunca foi tocada. Declarada extern la no protocolgameparse.cpp.
bool dbgUltimoToque(uint32 id, Position& pos, unsigned& msg, unsigned& op) {
    auto it = g_touch.find(id);
    if (it == g_touch.end())
        return false;
    pos = it->second.pos;
    msg = it->second.msg;
    op = it->second.op;
    return true;
}

namespace {
    struct FantasmaInfo { std::string nome; uint32 id; bool removida; bool posInvalida; bool andando; };
    std::map<uint32, FantasmaInfo> g_fantasmas;
    ticks_t g_fantasmaUltimoDump = 0;

    // Devolve TRUE quando a criatura nao deve ser desenhada.
    //
    // Deixou de ser so contador. O log de 06/08 fechou a causa do sintoma
    // "matei o monstro, o corpo caiu, e ele continua de pe na tela":
    //
    //   [FANTASMA] 1 desenhada(s) apos sair do mapa: 0 via m_walkingCreatures,
    //   1 via m_things | 'Polar Bear'id=1612007696[things,removida,posInvalida]
    //
    // 61 segundos seguidos com a MESMA criatura. Ela esta marcada 'removida' e
    // com posicao invalida -- ou seja, o 0x6C do servidor chegou e foi executado
    // (a sessao teve 0 "unable to remove") -- mas o objeto continuou dentro do
    // m_things de algum tile, e o laco de desenho nao olha o estado dela: pega
    // tudo que for criatura e manda desenhar.
    //
    // Uma criatura marcada como removida NAO existe mais no mapa; desenha-la e
    // errado em qualquer cenario, entao o guarda nao depende de descobrir COMO
    // a entrada obsoleta ficou ali (isso segue em aberto -- ver o detach no
    // parseTileRemoveThing, que ataca a origem).
    bool fantasmaNota(const CreaturePtr& c, bool viaWalking)
    {
        if(!c || c->isLocalPlayer())
            return false;
        const bool removida = c->isRemoved();
        const bool posInv   = !c->getPosition().isValid();

        // ORFA DA LISTA DE WALKING -- o caso que o teste "removida || posInv"
        // NAO pega, e que e o do print do usuario ("o corpo continua vivo, dá
        // pra andar por cima e o target fica preso").
        //
        // Medido: as mortes saem com "walking=1" no dump do tile, ou seja a
        // criatura morre ANDANDO. O Tile desenha m_walkingCreatures num laco
        // separado de m_things, e quem limpa esse registro e o stopWalk() --
        // que roda dentro do evento ADIADO de Creature::onDisappear
        // (g_dispatcher.addEvent). Esse evento e CANCELADO pelo
        // Creature::onAppear, que qualquer re-adicao da criatura dispara.
        // Cancelado o evento, m_removed nunca vira true e a posicao nunca e
        // invalidada: a criatura fica com a cara de viva, fora do m_things do
        // tile, mas ainda desenhada pela lista de walking.
        //
        // "Estar na lista de walking sem estar andando" e, por definicao, um
        // registro orfao -- criatura viva em movimento tem m_walking==true.
        // Nao depende de m_removed nem da posicao, entao pega a janela inteira.
        // ORFA-WALK desativado: era especulativo e podia esconder criatura
        // valida no primeiro frame de um passo. Fica so o caso solido --
        // criatura marcada como removida ou sem posicao NAO deve ser
        // desenhada, e isso e verdade em qualquer cenario.
        (void)viaWalking;

        // [MORTA] O DISCRIMINADOR REAL: o servidor disse, ENDERECANDO POR ID,
        // que esta criatura esta em 0% de vida.
        //
        // Por que NAO e "saiu da pilha" -- as duas tentativas revertidas hoje:
        // o fantasma que resta NAO SAI da pilha. Medido nas 4 sessoes recentes:
        // [FANTASMA]=0 e [ORFA] com valida=1 removida=0 = 1 no total (e essa e
        // hp=100, outro caso). O orfaDump aqui embaixo ja calcula exatamente o
        // predicado de ancoragem, 1x/s, sobre todas as criaturas conhecidas --
        // e nao acha o fantasma. Qualquer guarda de ancoragem seria no-op.
        //
        // O log mostra o oposto: ela fica DENTRO do m_things com o cadaver do
        // lado, no tile 32286 31057 7 da sessao mskr8bzi:
        //   n=4 [0:item6582/p0 1:CRE#'Winter Wolf'/p4 2:item2886/p2 3:item5997/p5]
        // 582 dos 592 [ghost] do log NUNCA tiveram um 0x6C que os removesse.
        //
        // E o "look devolveu o cadaver" NAO provava saida da pilha: Game::look
        // manda o stackpos do CLIENTE e quem descreve e o SERVIDOR, olhando a
        // pilha DELE naquele indice. Uma criatura sobrando desloca o indice e a
        // resposta vira o corpo -- artefato do proprio bug.
        //
        // Por que 0% e confiavel num bug que e todo indice errado: a vida chega
        // no 0x8C, endereçado por creatureId u32 -- o unico canal desta cadeia
        // imune a divergencia de (posicao, stackpos). A unica forma de mentir
        // seria "vida foi a 0 e voltou", ja instrumentado como [D-revive]:
        // ZERO ocorrencias em 2.476.790 linhas de log.
        //
        // NAO apaga nada: a criatura continua no m_things, o cadaver continua
        // sendo item separado, o loot nao e tocado. Isto so decide DESENHAR ou
        // nao, e reavalia a cada frame -- um 0x8C com vida > 0 devolve o desenho
        // no mesmo frame.
        //
        // E NAO pode causar o pisca do passo: o predicado nao le pilha, tile,
        // posicao nem lista de caminhada. Criatura viva tem hp > 0 o passo
        // inteiro, e o jogador ja saiu no isLocalPlayer() la em cima.
        const bool morta = c->isDead();

        if(!removida && !posInv && !morta)
            return false;   // criatura sa: desenha normal
        g_fantasmas[c->getId()] = FantasmaInfo{ c->getName(), (uint32)c->getId(),
                                                removida, posInv, viaWalking };
        return true;
    }

    // [QUADRADO] Quem realmente esta com o quadrado na tela, 1x por segundo.
    //
    // Medido em 06/08: 66 pacotes 0xA3 chegaram e em TODOS o
    // g_game.getAttackingCreature() estava nulo ([ALVO]=0). Ou seja o alvo do
    // C++ nunca fica preso -- e mesmo assim o usuario ve o quadrado vermelho
    // travado numa criatura. Logo o quadrado vem do Lua: o
    // modules/game_battle chama showStaticSquare/hideStaticSquare por conta
    // propria (no alvo, no seguido e no "hovered" do mouse), e o core nem sabe.
    //
    // Este dump quebra o impasse sem chutar: diz o alvo do core E toda criatura
    // que esta com o quadrado ligado, com o estado dela. Se aparecer criatura
    // com quadrado ligado enquanto o alvo do core e nulo, a correcao e no Lua e
    // nao no C++ -- e o log passa a dizer QUAL criatura e em que estado.
    void quadradoDump()
    {
        std::string det;
        int n = 0;
        for(const auto& pair : g_map.dbgKnownCreatures()) {
            const CreaturePtr& c = pair.second;
            if(!c || !c->isStaticSquareVisible())
                continue;
            n++;
            // FORA-DO-TILE e o campo que discrimina o caso que sobrou.
            //
            // O 0x6D/0x6C/0x6B do servidor procuram a criatura por (posicao,
            // stackpos) -- nunca por id. Se ela tem posicao valida mas NAO esta
            // na pilha daquele tile, o servidor continua mandando pacotes e o
            // client nunca os encontra: a criatura congela com vida cheia,
            // continua desenhada e alvejavel, e nada mais a alcanca. Do lado de
            // fora e indistinguivel de "o servidor parou de falar dela", que foi
            // a leitura errada que me levou aos paliativos.
            //
            // Com este campo o log separa as duas de vez: "foraDoTile" significa
            // que o pacote CHEGA e erra o alvo (bug de indice/ancoragem);
            // sem ele, significa silencio real do servidor.
            const TilePtr ct = g_map.getTile(c->getPosition());
            const bool foraDoTile = !(ct && ct->getThingStackPos(c) >= 0);
            if(det.size() < 320)
                det += stdext::format("'%s'id=%u hp=%d@%s%s%s%s%s ", c->getName().c_str(),
                                      (unsigned)c->getId(), (int)c->getHealthPercent(),
                                      stdext::to_string(c->getPosition()).c_str(),
                                      foraDoTile ? ",FORA-DO-TILE" : "",
                                      c->isRemoved() ? ",removida" : "",
                                      c->getPosition().isValid() ? "" : ",posInvalida",
                                      c->isWalking() ? ",andando" : "");
        }
        const CreaturePtr alvo = g_game.getAttackingCreature();

        // ALVO CONGELADO = criatura que so existe no client.
        //
        // Medido em 06/08, com o alvo travado na tela:
        //   alvoDoCore=CRE#1610761045'Winter Wolf' | id=1610761045 hp=100
        // sem "removida", sem "posInvalida", sem "andando". Ou seja: para o
        // client aquele lobo esta vivo, parado e com vida cheia -- e o servidor
        // nao manda NADA sobre ele. Nem 0x6D, nem 0x8C, nem 0x6C, nem 0xA3.
        // Por isso nenhuma das limpezas anteriores pegava: todas dependiam de
        // algum pacote chegar, e o sintoma e justamente o silencio.
        //
        // O sinal honesto e esse silencio, mas so vale com o alvo: uma criatura
        // qualquer parada pode estar so ociosa. Uma criatura que voce esta
        // ATACANDO e que nao muda de vida nem de posicao por segundos seguidos
        // nao esta la -- se estivesse, o ataque tiraria vida dela. Por isso a
        // regra e restrita ao alvo do core e exige os TRES imoveis: id, vida e
        // posicao.
        // CEIFADOR REMOVIDO EM 06/08 19:2x -- ele APAGAVA monstro de verdade.
        //
        // A regra era: criatura a <=6 tiles do jogador que nao mude vida nem
        // posicao por 30s (10s se fosse o alvo) sai do mapa. A intencao era
        // conter o congelado; o efeito colateral e obvio em retrospecto e o
        // usuario o descreveu como "monstros ficam sumindo, inicialmente nao
        // tinha isso":
        //   - monstro parado (ocioso, preso atras de parede, sem rota ate voce)
        //     nao muda vida nem posicao -- e apagado depois de 30s;
        //   - pior ainda no alvo: voce mira um monstro e caminha ate ele; se
        //     nao acertar nenhum golpe em 10s, o client o apaga.
        //
        // Ou seja: eu trocava um sintoma raro (alvo preso) por um constante
        // (monstro sumindo). Paliativo que cria bug pior que o que trata nao
        // deve existir. A causa do congelado segue em aberto e vai ser
        // investigada pelo rastro [nasce]/[mv], sem apagar nada do mapa.

        // ALVO MUDO: soltar a MIRA, nunca apagar a criatura.
        //
        // Esta e a diferenca em relacao ao ceifador acima, que teve de sair por
        // apagar monstro real. Aqui nada sai do mapa: se a criatura existir, ela
        // continua desenhada e o bot mira nela de novo no proximo ciclo, e a
        // luta segue como se nada tivesse acontecido. O custo de errar e um
        // reticker; o do ceifador era um monstro desaparecendo da tela.
        //
        // O criterio tambem e outro, e nao e "tempo parado". E "o servidor nao
        // enderecou esta criatura NENHUMA vez em 10s" -- e ela e o seu alvo.
        // Monstro vivo que voce esta atacando recebe 0x8C de vida e 0x6D de
        // passo o tempo todo; e por isso que criatura ociosa (o caso que o
        // ceifador matava) nao cai aqui: ociosa continua recebendo pacotes, so
        // nao muda de vida nem de lugar. Silencio total de pacote e outra coisa,
        // e so acontece com copia que existe apenas no client.
        //
        // LIMIARES ENCURTADOS EM 07/08 (eram 10s/15s). O primeiro par foi chute
        // conservador; o log mostrou o mecanismo funcionando exatamente como
        // previsto -- Polar Bear id=1611507869 solto aos 10310ms, removido aos
        // 15346ms, laco encerrado numa remocao so. O que sobrou de ruim foi o
        // TEMPO: 15s de alvo preso e inaceitavel cacando. Como monstro real
        // alvejado responde em fracao de segundo, 4s/8s continua com margem
        // larga e corta a espera pela metade.
        if(alvo && !alvo->isLocalPlayer() && alvo->ultimoPacoteMs() > 0) {
            const ticks_t mudoHa = g_clock.millis() - alvo->ultimoPacoteMs();
            if(mudoHa > 4000) {
                static int s_mudo = 0;
                g_logger.error(stdext::format(
                    "[ALVO-MUDO] #%d soltando a mira de '%s' id=%u @%s: o servidor "
                    "nao a enderecou por %dms (a criatura fica no mapa)",
                    ++s_mudo, alvo->getName().c_str(), (unsigned)alvo->getId(),
                    stdext::to_string(alvo->getPosition()).c_str(), (int)mudoHa));
                alvo->hideStaticSquare();
                // Adiado de proposito: cancelar ataque dentro do desenho/parse ja
                // fez o personagem sumir e a camera ir para o lugar errado.
                g_dispatcher.addEvent([] { g_game.cancelAttack(); });
            }

            // SEGUNDO ESTAGIO: soltar a mira nao resolve sozinho -- MEDIDO.
            //
            // Log de 07/08 00:1x: [ALVO-MUDO] #3..#6 para a MESMA criatura
            // (id=1611485007), com o silencio CRESCENDO -- 15179, 16190, 17208,
            // 19232ms. Ou seja: eu solto a mira e o bot a pega de volta no ciclo
            // seguinte, porque ela continua no mapa. O laco nao fecha.
            //
            // Por que agora da para remover, se o ceifador que apagava monstro
            // real teve de sair: aquele decidia por "vida e posicao paradas",
            // que monstro ocioso satisfaz. Aqui a condicao e outra e o proprio
            // primeiro estagio a torna auto-verificavel -- para chegar aqui a
            // criatura precisa continuar em silencio ABSOLUTO enquanto esta
            // sendo alvejada. Monstro real alvejado faz o servidor responder
            // (0x8C de vida, 0x6D de passo), e qualquer resposta zera o relogio.
            // Um monstro real nao consegue atravessar este segundo estagio.
            // DESLIGADO EM 07/08 -- ESTAVA APAGANDO MONSTRO VIVO.
            //
            // Custou uma morte do jogador cacando lava lurker: os monstros
            // sumiam da tela no meio da luta. O log fecha o caso sem margem:
            // 75 remocoes numa sessao, e as de numero #16 e #18 tem o MESMO id
            // (Winter Wolf 1611552496) -- ou seja, a criatura foi removida, o
            // servidor a reintroduziu (prova de que estava viva) e eu a removi
            // outra vez.
            //
            // O erro nao foi o limiar, foi a premissa. Eu tratei "nao vi pacote"
            // como "nao existe pacote", mas marcarPacoteDoServidor() so e
            // chamado em getMappedThing e parseCreatureHealth: tudo que chega
            // por outro caminho nao carimba nada, e a criatura parece muda sem
            // estar. Baixar o limiar de 15s para 8s so acelerou o estrago.
            //
            // Fica so o primeiro estagio (soltar a mira), que nao apaga nada e
            // se autocorrige. Reativar isto exige antes provar que o carimbo
            // cobre TODOS os pacotes que enderecam uma criatura -- e a prova e
            // um contador por opcode, nao um raciocinio.
            if(false) {
                static int s_rm = 0;
                g_logger.error(stdext::format(
                    "[ALVO-MUDO] REMOVENDO #%d '%s' id=%u @%s: %dms de silencio "
                    "absoluto sendo alvo -- copia que so existe no client",
                    ++s_rm, alvo->getName().c_str(), (unsigned)alvo->getId(),
                    stdext::to_string(alvo->getPosition()).c_str(), (int)mudoHa));
                const CreaturePtr morto = alvo;
                g_dispatcher.addEvent([morto] { g_map.removeThing(morto); });
            }
        }

        if(!n)
            return;
        g_logger.error(stdext::format(
            "[QUADRADO] %d criatura(s) com quadrado ligado | alvoDoCore=%s | %s",
            n, alvo ? stdext::format("CRE#%u'%s'", (unsigned)alvo->getId(),
                                     alvo->getName().c_str()).c_str()
                    : "NENHUM",
            det.c_str()));
    }

    // [ORFA] A MEDICAO QUE APONTA A SEMENTE -- nao muda comportamento nenhum.
    //
    // Uma criatura ORFA e aquela cuja propria posicao NAO a contem: ou o tile
    // de m_position nao a tem na pilha, ou a posicao nem e valida. Nesse estado
    // ela e inalcancavel, porque TODO endereçamento do servidor e por
    // (posicao, stackpos) -- getMappedThing porId=0 em todas as sessoes. E o
    // estado absorvente que produz fantasma, alvo preso, dano que nao aparece e
    // criatura que some.
    //
    // O que decide sozinho: o histograma de op= nestas linhas. Se dominar 0xE0,
    // a semente e o despejo por aware range. Se dominar um opcode do servidor,
    // e o parser daquele opcode. Sem hipotese, sem palpite.
    //
    // Uma linha por criatura, na PRIMEIRA vez -- depois disso e eco. Rearma
    // quando ela volta para a pilha, para medir tambem reincidencia.
    void orfaDump()
    {
        static std::set<uint32> s_logada;
        for(const auto& pair : g_map.dbgKnownCreatures()) {
            const CreaturePtr& c = pair.second;
            if(!c || c->isLocalPlayer())
                continue;
            const Position cp = c->getPosition();
            const TilePtr t = cp.isValid() ? g_map.getTile(cp) : nullptr;
            // FILTRO 1 -- morte normal NAO e anomalia. Medido: 11 das 14
            // primeiras linhas eram op=0x6c com hp=0 e removida=1, ou seja o
            // monstro morreu e o servidor mandou remover. Contar isso como orfa
            // foi falso positivo meu e escondeu o sinal real.
            if(c->isRemoved() && c->getHealthPercent() == 0)
                continue;

            if(t && t->getThingStackPos(c) >= 0) {
                s_logada.erase(c->getId());

                // FILTRO 2 -- O FANTASMA VISIVEL, que o teste acima NAO pega.
                //
                // Ele esta DENTRO de um tile e por isso e desenhado; a varredura
                // de orfa so olhava quem esta fora. O que o denuncia e outra
                // coisa: esta na pilha, parece viva (hp>0, nao removida), mas o
                // servidor nao a endereca ha muito tempo. Como todo
                // enderecamento e por posicao e porId=0, isso significa que os
                // pacotes dela estao indo para outro lugar.
                const int mudo = c->mudoHaMs();
                if(mudo > 10000 && !c->isRemoved() && c->getHealthPercent() > 0) {
                    static std::set<uint32> s_presaLogada;
                    if(s_presaLogada.insert(c->getId()).second) {
                        const TouchRec& rp = g_touch[c->getId()];
                        // IRMAS: outras criaturas com o MESMO NOME que o
                        // client conhece, com o silencio de cada uma. Se existir
                        // uma irma RECEBENDO pacotes enquanto esta esta muda,
                        // esta provado que o client tem duas copias para um
                        // monstro so -- e o id da irma diz qual e a viva.
                        std::string irmas;
                        for(const auto& par2 : g_map.dbgKnownCreatures()) {
                            const CreaturePtr& o = par2.second;
                            if(!o || o == c || o->isLocalPlayer()) continue;
                            if(o->getName() != c->getName()) continue;
                            if(irmas.size() < 240)
                                irmas += stdext::format("id=%u hp=%d mudo=%dms @%s  ",
                                    (unsigned)o->getId(), (int)o->getHealthPercent(),
                                    o->mudoHaMs(), stdext::to_string(o->getPosition()).c_str());
                        }
                        g_logger.error(stdext::format(
                            "[IRMAS] de '%s' id=%u: %s", c->getName().c_str(),
                            (unsigned)c->getId(), irmas.empty() ? "(nenhuma)" : irmas.c_str()));

                        g_logger.error(stdext::format(
                            "[PRESA] '%s' id=%u hp=%d @%s idx=%d mudoHa=%dms "
                            "| ultimoToque=%c op=0x%02x m=%u em=%s",
                            c->getName().c_str(), (unsigned)c->getId(),
                            (int)c->getHealthPercent(), stdext::to_string(cp).c_str(),
                            t->getThingStackPos(c), mudo, rp.act, rp.op, rp.msg,
                            stdext::to_string(rp.pos).c_str()));
                    }
                }
                continue;
            }
            if(!s_logada.insert(c->getId()).second)
                continue;
            const TouchRec& r = g_touch[c->getId()];
            // [Build 1 #1] evicted=1 => a orfa foi despejada pelo PROPRIO client
            // por aware range (esta em m_unawareEvicted). Combinado com op= (quem
            // tocou por ultimo) classifica cada orfa: evicted=1 => aware-range
            // (0xE0, recuperavel pela tentativa-3); evicted=0 com op=0x6d/6c/6b =>
            // detach por divergencia de stackpos (a SEMENTE, o grosso das 312).
            // Mede, antes de mexer no miolo, qual origem domina.
            const int evicted = g_map.dbgUnawareEvicted().count(c->getId()) ? 1 : 0;
            g_logger.error(stdext::format(
                "[ORFA] '%s' id=%u hp=%d pos=%s valida=%d removida=%d tileExiste=%d evicted=%d "
                "| ultimoToque=%c op=0x%02x m=%u em=%s",
                c->getName().c_str(), (unsigned)c->getId(), (int)c->getHealthPercent(),
                stdext::to_string(cp).c_str(), (int)cp.isValid(), (int)c->isRemoved(),
                (int)(bool)t, evicted, r.act, r.op, r.msg, stdext::to_string(r.pos).c_str()));
        }
    }

    // [CENTRO] A POSICAO CENTRAL DO MAPA x A POSICAO DO JOGADOR.
    //
    // O [DESLOC] provou que a posicao LOGICA do jogador nunca diverge do que o
    // servidor cita (0 ocorrencias). Mas o usuario VE o personagem 1 sqm fora
    // do lugar -- entao o que esta deslocado e o CENTRO DO VIEWPORT, nao ele.
    //
    // Isso nao e cosmetico. m_centralPosition e o centro da caixa de aware
    // range (Map::removeUnawareThings), entao um centro errado faz o client
    // despejar criaturas que estao na frente do jogador -- e criatura despejada
    // que o servidor ainda enderec,a e exatamente o monstro fantasma que fica de
    // pe sem receber dano. Ja houve flagrante: central=32270 31074 com o
    // jogador em 32280 31072, DEZ tiles de diferenca, e o proprio jogador foi
    // despejado do mapa naquele momento.
    //
    // Aqui so medimos, 1x/s: quanto o centro esta longe do jogador.
    // [DESALINHO] A UNICA causa que sobrou depois que a IDA fechou as outras.
    //
    // Duas hipoteses ja cairam por verificacao, e nenhuma delas precisa ser
    // testada de novo:
    //   - "[nasce] a cada passo e anomalia": NAO e. parseCreatureMove faz
    //     removeThing(antigo) e so depois addThing(novo), e o m_position so
    //     muda no fim do addThing -- entao o predicado do [nasce] e verdadeiro
    //     em TODO movimento normal. Medido: 38 [nasce] para 20 movimentos.
    //   - "o servidor usa indice filtrado e nos usamos bruto": NAO usa. No
    //     client oficial (rubinot_dx.exe) o handler do 0x6C chama getStackPos
    //     com a flag em ZERO -- indice bruto, igual ao nosso. Existe um modo
    //     filtrado no binario, mas so 2 de 19 chamadas o usam e nenhuma delas e
    //     de handler de tile.
    //
    // Sobrou a MONTAGEM da pilha. E ela tem duas causas possiveis, que pedem
    // correcoes INCOMPATIVEIS entre si:
    //   (a) ordem de insercao divergente -- a criatura esta no tile certo, mas
    //       em indice diferente do que o servidor pensa;
    //   (b) copia orfa -- a criatura esta listada num tile que NAO e o do seu
    //       m_position, entao o guarda anti-copia (B-DETACH, que procura em
    //       thing->getTile()) olha o lugar errado e a copia fica para sempre.
    //
    // Este dump distingue as duas, que e a decisao que falta. Nao corrige nada.
    void desalinhoDump()
    {
        static std::set<uint32> s_logada;
        int nForaDoProprioTile = 0;

        for(const auto& pair : g_map.dbgKnownCreatures()) {
            const CreaturePtr& c = pair.second;
            if(!c || c->isLocalPlayer())
                continue;
            const Position cp = c->getPosition();
            if(!cp.isValid())
                continue;   // sem posicao e o caso do [ORFA], ja medido

            const TilePtr proprio = g_map.getTile(cp);
            if(proprio && proprio->getThingStackPos(c) >= 0) {
                s_logada.erase(c->getId());
                continue;   // coerente: esta no tile que o m_position aponta
            }

            // Nao esta no proprio tile. ONDE ela esta? Varre um raio pequeno --
            // o suficiente para achar copia deixada para tras num passo, sem
            // custo de varrer o mapa inteiro.
            ++nForaDoProprioTile;
            std::string achada;
            const int R = 3;
            for(int dx = -R; dx <= R && achada.empty(); ++dx) {
                for(int dy = -R; dy <= R && achada.empty(); ++dy) {
                    if(dx == 0 && dy == 0) continue;
                    const Position vp(cp.x + dx, cp.y + dy, cp.z);
                    const TilePtr t = g_map.getTile(vp);
                    if(!t) continue;
                    const int idx = t->getThingStackPos(c);
                    if(idx >= 0)
                        achada = stdext::format("%s[%d] (dx=%+d dy=%+d)",
                                                stdext::to_string(vp).c_str(), idx, dx, dy);
                }
            }

            if(!s_logada.insert(c->getId()).second)
                continue;   // ja logada, nao repete

            g_logger.error(stdext::format(
                "[DESALINHO] '%s' id=%u hp=%d m_position=%s mas o tile de la %s | "
                "listada em: %s | removida=%d",
                c->getName().c_str(), (uint32)c->getId(), (int)c->getHealthPercent(),
                stdext::to_string(cp).c_str(),
                proprio ? "NAO a contem" : "NEM EXISTE",
                achada.empty() ? "NENHUM tile num raio de 3 (perdida)" : achada.c_str(),
                (int)c->isRemoved()));
        }

        // resumo periodico: se este numero for 0 a sessao inteira enquanto o
        // fantasma acontece, a causa e (a) ordem de insercao, nao (b) copia orfa.
        static int s_tick = 0;
        if((++s_tick % 30) == 0)
            g_logger.error(stdext::format(
                "[DESALINHO] resumo: criaturas fora do proprio tile agora = %d",
                nForaDoProprioTile));
    }

    void centroDump()
    {
        const LocalPlayerPtr p = g_game.getLocalPlayer();
        if(!p) return;
        const Position pp = p->getPosition();
        const Position pc = g_map.getCentralPosition();
        if(!pp.isValid() || !pc.isValid()) return;
        const int dx = (int)pc.x - (int)pp.x;
        const int dy = (int)pc.y - (int)pp.y;
        const int dz = (int)pc.z - (int)pp.z;
        if(dx == 0 && dy == 0 && dz == 0)
            return;   // alinhado: o caso normal, nao polui o log

        // CORRECAO: com o jogador PARADO, o centro TEM de ser a posicao dele.
        //
        // Medido: [CENTRO] #4/#5/#6 com dx=+1 dy=-1 e "andando=0 preWalk=0" --
        // parado, sem predicao nenhuma, e o centro deslocado, identico segundo
        // apos segundo. Desvios observados chegam a dx=-5 dy=+2. Nao e a
        // predicao local: e drift que entrou e nunca saiu.
        //
        // Consequencias que isso explica de uma vez: o personagem aparece fora
        // do lugar; a caixa de aware range (centrada em m_centralPosition)
        // despeja criatura que esta na frente do jogador; e criatura despejada
        // que o servidor ainda endereca vira o monstro que fica de pe, nao toma
        // dano e prende o alvo.
        //
        // A guarda de !andando && !preWalking e o que torna isto seguro: durante
        // um passo o centro se move ANTES do jogador de proposito (e o que faz a
        // tela rolar suave), e forcar ali causaria tremor a cada passo -- do
        // mesmo tipo que a correcao da lista de caminhada causou hoje de manha.
        // Parado nao ha animacao em curso, entao nao ha nada com que brigar: a
        // unica leitura correta e centro == jogador.
        // FIX #6 (Build 3): antes o self-heal so rodava PARADO. Mas o bot anda
        // sem parar (waypoints) e, quando a caminhada TRAVA ("not enough room"),
        // a prewalk avanca o centro sem o jogador acompanhar -> o centro deriva
        // (medido: dy=-5 com andando=1) e NUNCA corrige, porque nunca fica
        // parado. Resultado: a aware box (centrada no centro) fica deslocada ->
        // dropa os tiles de tras (FAIXA PRETA embaixo) E despeja criatura na
        // frente do jogador (MONSTRO INVISIVEL). Os dois sintomas, a MESMA raiz.
        //
        // Agora corrige tambem ANDANDO quando o drift e GRANDE (>3 tiles). O lead
        // legitimo da prewalk e 1-2 tiles (era por isso que o gate original
        // evitava tremor por pequenos desvios); >3 nunca e prewalk legitima -- o
        // unico jeito de chegar la e a caminhada travada. Snap so no drift grande
        // = zero tremor no passo normal, e conserta o estado travado.
        const bool paradoDeslocado = !p->isWalking() && !p->isPreWalking();
        // [FOLGA-REAL] (07/09/2026) O limiar era >3, um numero solto. A folga
        // REAL entre a janela desenhada (ancorada na CAMERA) e a caixa descrita
        // (ancorada no CENTRO) e de 1 tile a oeste/norte e 2 a leste/sul, entao
        // o buraco preto na borda nasce ja em |d|>=2 -- e ficava tres tiles sem
        // ninguem corrigir enquanto o bot anda, porque andando so valia o >3.
        // Medido em producao: com dx=+3 aparece 1 coluna preta a leste; com
        // dx=+4 dy=+3, duas colunas e uma linha; e a camera chegou a ficar
        // congelada 11 s enquanto o centro andava 4 tiles.
        // Corrigir a partir de 2 nao briga com a predicao: o adiantamento
        // legitimo da prewalk e de no maximo 1 tile (LocalPlayer::
        // getPrewalkingPosition devolve m_position com 1 passo na fila), entao
        // o passo normal nunca aciona este ramo -- zero tremor.
        const bool abreBuraco = std::abs(dx) > 1 || std::abs(dy) > 1;
        if(paradoDeslocado || abreBuraco) {
            static int s_fix = 0;
            if(++s_fix <= 60 || (s_fix % 50) == 0)
                g_logger.error(stdext::format(
                    "[CENTRO] CORRIGIDO #%d por %s: centro deslocado (dx=%+d dy=%+d dz=%+d) andando=%d "
                    "-- recentrando em %s",
                    s_fix, paradoDeslocado ? "parado" : "folga-real", dx, dy, dz,
                    (int)p->isWalking(), stdext::to_string(pp).c_str()));
            g_map.setCentralPosition(pp);

            // Salto GRANDE: recentrar sozinho nao basta. Para desvio de 1-2
            // tiles os tiles ja estao carregados (o aware range e 18x14), mas
            // num salto de 24 tiles -- medido: "CORRIGIDO #20 ... dx=-24
            // dy=+25" -- a camera vai parar numa area cujos tiles NUNCA
            // chegaram, e o que aparece e um retangulo preto em volta do
            // jogador. Entao pedimos ao servidor que re-transmita a viewport,
            // mesmo recurso usado na correcao de troca de andar.
            //
            // Com espera de 2 s entre pedidos: sem isso, enquanto o centro
            // estivesse deslocado isto dispararia a cada quadro.
            if(std::abs(dx) > 8 || std::abs(dy) > 6) {
                static ticks_t ultimoPedido = 0;
                const ticks_t agora = g_clock.millis();
                if(agora - ultimoPedido > 2000) {
                    ultimoPedido = agora;
                    g_logger.error(stdext::format(
                        "[CENTRO] salto de %+d,%+d -- pedindo re-envio da viewport", dx, dy));
                    g_game.forcarRedesenhoDoMapa();
                }
            }
        }
        static int s_c = 0;
        if(++s_c <= 200 || (s_c % 50) == 0)
            g_logger.error(stdext::format(
                "[CENTRO] #%d centro do mapa em %s mas o jogador em %s "
                "(dx=%+d dy=%+d dz=%+d) | andando=%d preWalk=%d",
                s_c, stdext::to_string(pc).c_str(), stdext::to_string(pp).c_str(),
                dx, dy, dz, (int)p->isWalking(), (int)p->isPreWalking()));
    }

    void fantasmaDump()
    {
        const ticks_t agora = g_clock.millis();
        if(agora - g_fantasmaUltimoDump < 1000)
            return;
        g_fantasmaUltimoDump = agora;
        quadradoDump();
        orfaDump();
        centroDump();
        desalinhoDump();
        if(g_fantasmas.empty())
            return;
        int viaWalk = 0, viaThings = 0;
        std::string det;
        for(const auto& kv : g_fantasmas) {
            const FantasmaInfo& f = kv.second;
            if(f.andando) viaWalk++; else viaThings++;
            if(det.size() < 300)
                det += stdext::format("'%s'id=%u[%s%s%s%s] ", f.nome.c_str(), f.id,
                                      f.andando ? "walkingCreatures" : "things",
                                      f.removida ? ",removida" : "",
                                      f.posInvalida ? ",posInvalida" : "",
                                      // orfa = estava na lista de walking sem
                                      // estar andando, e nem removida nem com
                                      // posicao invalida: a janela em que o
                                      // evento adiado de onDisappear nunca rodou.
                                      (f.andando && !f.removida && !f.posInvalida)
                                          ? ",ORFA-WALK" : "");
        }
        g_logger.error(stdext::format(
            "[FANTASMA] %d desenhada(s) apos sair do mapa: %d via m_walkingCreatures, "
            "%d via m_things | %s", (int)g_fantasmas.size(), viaWalk, viaThings, det.c_str()));
        g_fantasmas.clear();
    }
}

void Tile::drawGround(const Point& dest, LightView* lightView)
{
    m_topDraws = 0;
    m_drawElevation = 0;
    if (m_fill != Color::alpha) {
        g_drawQueue->addFilledRect(Rect(dest, g_sprites.spriteSize(), g_sprites.spriteSize()), m_fill);
        return;
    }

    // ground
    for (const ThingPtr& thing : m_things) {
        if (!thing->isGround() && !thing->isGroundBorder() && (g_game.getFeature(Otc::GameMapDrawGroundFirst) || !thing->isOnBottom()))
            break;
        if (thing->isHidden())
            continue;

        thing->draw(dest - m_drawElevation * g_sprites.getOffsetFactor(), true, lightView);
        m_drawElevation = std::min<uint8_t>(m_drawElevation + thing->getElevation(), Otc::MAX_ELEVATION);
    }
}

void Tile::drawBottom(const Point& dest, LightView* lightView)
{
    if (m_fill != Color::alpha)
        return;

    // bottom things, only when GameMapDrawGroundFirst is active
    if (g_game.getFeature(Otc::GameMapDrawGroundFirst)) {
        bool afterBottom = false;
        for (const ThingPtr& thing : m_things) {
            if (thing->isOnBottom())
                afterBottom = true;
            if (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom())
                break;
            if (thing->isHidden() || !afterBottom)
                continue;

            thing->draw(dest - m_drawElevation * g_sprites.getOffsetFactor(), true, lightView);
            m_drawElevation = std::min<uint8_t>(m_drawElevation + thing->getElevation(), Otc::MAX_ELEVATION);
        }
    }

    // common items, reverse order
    int redrawPreviousTopW = 0, redrawPreviousTopH = 0;
    for (auto it = m_things.rbegin(); it != m_things.rend(); ++it) {
        const ThingPtr& thing = *it;
        if (thing->isOnTop() || thing->isOnBottom() || thing->isGroundBorder() || thing->isGround() || thing->isCreature())
            break;
        if (thing->isHidden())
            continue;

        thing->draw(dest - m_drawElevation * g_sprites.getOffsetFactor() , true, lightView);
        m_drawElevation = std::min<uint8_t>(m_drawElevation + thing->getElevation(), Otc::MAX_ELEVATION);

        if (thing->isLyingCorpse()) {
            redrawPreviousTopW = std::max<int>(thing->getWidth() - 1, redrawPreviousTopW);
            redrawPreviousTopH = std::max<int>(thing->getHeight() - 1, redrawPreviousTopH);
        }
    }

    if (!g_game.getFeature(Otc::GameMapIgnoreCorpseCorrection)) {
        for (int x = -redrawPreviousTopW; x <= 0; ++x) {
            for (int y = -redrawPreviousTopH; y <= 0; ++y) {
                if (x == 0 && y == 0)
                    continue;
                if (const TilePtr& tile = g_map.getTile(m_position.translated(x, y))) {
                    tile->drawCreatures(dest + Point(x * g_sprites.spriteSize(), y * g_sprites.spriteSize()), lightView);
                    tile->drawTop(dest + Point(x * g_sprites.spriteSize(), y * g_sprites.spriteSize()), lightView);
                }
            }
        }
    }

    if (lightView && hasTranslucentLight()) {
        lightView->addLight(dest + Point(16, 16), 215, 1);
    }
}

void Tile::drawCreatures(const Point& dest, LightView* lightView)
{
    if (m_fill != Color::alpha)
        return;
    if (m_topDraws < m_topCorrection)
        return;

    // walking creatures
    for (const CreaturePtr& creature : m_walkingCreatures) {
        if (fantasmaNota(creature, true))
            continue;   // [FANTASMA] removida do mapa: nao desenha
        if (creature->isHidden())
            continue;
        Point creatureDest(dest.x + ((creature->getPrewalkingPosition().x - m_position.x) * g_sprites.spriteSize() - m_drawElevation * g_sprites.getOffsetFactor()),
                           dest.y + ((creature->getPrewalkingPosition().y - m_position.y) * g_sprites.spriteSize() - m_drawElevation * g_sprites.getOffsetFactor()));
        creature->draw(creatureDest, true, lightView);
    }

    // creatures
    std::vector<CreaturePtr> creaturesToDraw;
    int limit = g_adaptiveRenderer.creaturesLimit();
    for (auto& thing : m_things) {
        if (!thing->isCreature() || thing->isHidden())
            continue;
        if (limit-- <= 0)
            break;
        CreaturePtr creature = thing->static_self_cast<Creature>();
        if (fantasmaNota(creature, false))
            continue;   // [FANTASMA] removida do mapa: nao desenha
        if (!creature || creature->isWalking())
            continue;
        creature->draw(dest - m_drawElevation * g_sprites.getOffsetFactor(), true, lightView);
    }
}

void Tile::drawTop(const Point& dest, LightView* lightView)
{
    fantasmaDump();
    if (m_fill != Color::alpha)
        return;
    if (m_topDraws++ < m_topCorrection)
        return;

    // walking creatures
    for (const CreaturePtr& creature : m_walkingCreatures) {
        if (fantasmaNota(creature, true))
            continue;   // [FANTASMA] removida do mapa: nao desenha
        if (creature->isHidden())
            continue;
        Point creatureDest(dest.x + ((creature->getPrewalkingPosition().x - m_position.x) * g_sprites.spriteSize() - m_drawElevation * g_sprites.getOffsetFactor()),
                   dest.y + ((creature->getPrewalkingPosition().y - m_position.y) * g_sprites.spriteSize() - m_drawElevation * g_sprites.getOffsetFactor()));
        creature->draw(creatureDest, true, lightView);
    }

    // creatures
    std::vector<CreaturePtr> creaturesToDraw;
    int limit = g_adaptiveRenderer.creaturesLimit();
    for (auto& thing : m_things) {
        if (!thing->isCreature() || thing->isHidden())
            continue;
        if (limit-- <= 0)
            break;
        CreaturePtr creature = thing->static_self_cast<Creature>();
        if (fantasmaNota(creature, false))
            continue;   // [FANTASMA] removida do mapa: nao desenha
        if (!creature || creature->isWalking())
            continue;
        creature->draw(dest - m_drawElevation * g_sprites.getOffsetFactor(), true, lightView);
    }

    // effects
    // 06/09/2026: a janela era `min(size-1, limite)` percorrida de limit ate 0, ou
    // seja quando havia MAIS efeitos que o limite (7-10 no WASM, nao 20) os
    // descartados eram os de INDICE ALTO -- e efeito normal entra por push_back,
    // logo os descartados eram os MAIS NOVOS. Num tile que acumula efeitos, a
    // magia que acabou de sair ficava invisivel enquanto sobreviviam os antigos ja
    // no fim da animacao. Agora a janela pega as ULTIMAS entradas; sem truncamento
    // (n <= lim) o comportamento e identico ao de antes, inclusive a ordem de
    // desenho (indice maior primeiro, menor por cima).
    const int nEfx = (int)m_effects.size();
    const int limEfx = std::min<int>(nEfx, g_adaptiveRenderer.effetsLimit() + 1);
    for (int i = nEfx - 1; i >= nEfx - limEfx; --i) {
        if (m_effects[i]->isHidden())
            continue;
        m_effects[i]->draw(dest - m_drawElevation * g_sprites.getOffsetFactor(), m_position.x - g_map.getCentralPosition().x, m_position.y - g_map.getCentralPosition().y, true, lightView);
    }

    // top
    for (const ThingPtr& thing : m_things) {
        if (!thing->isOnTop() || thing->isHidden())
            continue;
        thing->draw(dest, true, lightView);
    }
}


void Tile::calculateCorpseCorrection() {
    m_topCorrection = 0;

    if (g_game.getFeature(Otc::GameMapIgnoreCorpseCorrection))
        return;

    int redrawPreviousTopW = 0, redrawPreviousTopH = 0;
    for(auto it = m_things.rbegin(); it != m_things.rend(); ++it) {
        const ThingPtr& thing = *it;
        if(!thing->isLyingCorpse()) {
            continue;
        }
        if (thing->isHidden())
            continue;
        redrawPreviousTopW = std::max<int>(thing->getWidth() - 1, redrawPreviousTopW);
        redrawPreviousTopH = std::max<int>(thing->getHeight() - 1, redrawPreviousTopH);
    }

    for (int x = -redrawPreviousTopW; x <= 0; ++x) {
        for (int y = -redrawPreviousTopH; y <= 0; ++y) {
            if (x == 0 && y == 0)
                continue;
            if (const TilePtr& tile = g_map.getTile(m_position.translated(x, y)))
                tile->m_topCorrection += 1;
        }
    }
}

void Tile::drawTexts(Point dest)
{
    if (m_timerText && g_clock.millis() < m_timer) {
        if (m_text && m_text->hasText())
            dest.y -= 8;
        m_timerText->setText(stdext::format("%.01f", (m_timer - g_clock.millis()) / 1000.));
        m_timerText->drawText(dest, Rect(dest.x - 64, dest.y - 64, 128, 128));
        dest.y += 16;
    }

    if (m_text && m_text->hasText()) {
        m_text->drawText(dest, Rect(dest.x - 64, dest.y - 64, 128, 128));
    }
}

void Tile::drawWidget(Point dest)
{
    if (!m_widget)
        return;
    
    Rect dest_rect = m_widget->getRect();
    dest.x += m_widget->getMarginLeft();
    dest.x -= m_widget->getMarginRight();
    dest.y += m_widget->getMarginTop();
    dest.y -= m_widget->getMarginBottom();
    dest_rect = Rect(dest - Point(dest_rect.width() / 2 - g_sprites.spriteSize(), dest_rect.height() / 2 - g_sprites.spriteSize()), dest_rect.width(), dest_rect.height());
    m_widget->setRect(dest_rect);
    m_widget->draw(dest_rect, Fw::ForegroundPane);
}

void Tile::clean()
{
    while(!m_things.empty())
        removeThing(m_things.front());
    
    if (m_widget) {
        m_widget->destroy();
        m_widget = nullptr;
    }
}

void Tile::addWalkingCreature(const CreaturePtr& creature)
{
    m_walkingCreatures.push_back(creature);
}

void Tile::removeWalkingCreature(const CreaturePtr& creature)
{
    auto it = std::find(m_walkingCreatures.begin(), m_walkingCreatures.end(), creature);
    if(it != m_walkingCreatures.end())
        m_walkingCreatures.erase(it);
}

void Tile::addThing(const ThingPtr& thing, int stackPos)
{
    if(!thing)
        return;

    // [ANGULO-B] UM THING SO PODE ESTAR EM UM TILE.
    //
    // Tile::addThing nunca desanexou o thing do tile anterior: o upstream conta
    // com o servidor sempre mandar a remocao antes da adicao. Neste fork isso
    // NAO vale -- ha pelo menos tres caminhos que readicionam um thing que ainda
    // esta na lista de outro tile:
    //   - 0x6B com o marcador 0x63 (turn de criatura): se o indice citado ja
    //     divergiu, o client remove o thing errado daquele tile e insere ali a
    //     criatura, que continua listada no tile de verdade;
    //   - 0x6A de criatura JA CONHECIDA (reentrada no campo de visao);
    //   - o proprio tile stream, que readiciona criaturas conhecidas.
    //
    // O estado que sobra e o que quebra todo o resto:
    //   - o tile antigo fica com um FANTASMA (uma coisa a mais que o servidor),
    //     e todo (posicao, stackpos) daquele tile passa a errar o alvo;
    //   - a criatura passa a ter m_position = tile novo, enquanto o servidor
    //     ainda a cita no tile velho;
    //   - Map::removeThing procura pelo m_position do thing, nao pelo tile que o
    //     servidor citou -- entao a proxima remocao mexe no tile errado, ou
    //     falha, e era dai que saiam os "unable to remove creature" /
    //     "unable to remove thing" que precedem cada sequencia de falhas de 0x6D.
    //
    // Desanexar aqui e seguro: acontece ANTES do setPosition()/onAppear() la
    // embaixo, entao o onDisappear() disparado pela remocao e cancelado pelo
    // onAppear() -- a criatura nao e marcada como removida nem perde a posicao.
    // Efeitos ficam de fora porque vivem em m_effects e sao objetos novos a cada
    // pacote (nunca sao reaproveitados entre tiles).
    if(!thing->isEffect()) {
        const TilePtr prevTile = thing->getTile();   // = g_map.getTile(thing->getPosition())

        // [nasce] DESLIGADO -- era ruido, nao sinal.
        //
        // A ideia original era marcar "criatura colocada num tile sem estar
        // listada em tile nenhum antes" como assinatura de nascimento anormal.
        // Isso esta ERRADO: parseCreatureMove faz removeThing(tile antigo) e so
        // depois addThing(tile novo), e o m_position da criatura so e atualizado
        // no FIM do addThing. Entao, em todo movimento normal, prevTile e o tile
        // de onde ela acabou de sair -- que ja nao a contem -- e o predicado
        // dispara.
        //
        // Confirmado por contagem: 38 [nasce] para 20 movimentos (6D=20) numa
        // sessao. Uma linha por passo de cada criatura na tela, escondendo os
        // logs que diagnosticam de fato.
        //
        // Mantido comentado, e nao apagado, porque o raciocinio acima e o que
        // impede alguem de reintroduzir a mesma instrumentacao achando que
        // achou um sinal.
        //
        // if(thing->isCreature() && !thing->isLocalPlayer() &&
        //    !(prevTile && prevTile->hasThing(thing))) { ... }

        if(prevTile && prevTile.get() != this && prevTile->hasThing(thing)) {
            const Position prevPos = prevTile->getPosition();
            prevTile->removeThing(thing);
            g_map.notificateTileUpdate(prevPos, thing->isItem());

            static int s_detachLog = 0;
            s_detachLog++;
            if(s_detachLog <= 60 || (s_detachLog % 200) == 0)
                g_logger.error(stdext::format(
                    "[B-DETACH] #%d id=%u creature=%d estava listado em %s e foi adicionado em %s "
                    "(fantasma evitado)",
                    s_detachLog, (unsigned)thing->getId(), (int)thing->isCreature(),
                    stdext::to_string(prevPos).c_str(),
                    stdext::to_string(m_position).c_str()));
        }
    }

    if(thing->isEffect()) {
        if(thing->isTopEffect())
            m_effects.insert(m_effects.begin(), thing->static_self_cast<Effect>());
        else
            m_effects.push_back(thing->static_self_cast<Effect>());
    } else {
        // priority                                    854
        // 0 - ground,                        -->      -->
        // 1 - ground borders                 -->      -->
        // 2 - bottom (walls),                -->      -->
        // 3 - on top (doors)                 -->      -->
        // 4 - creatures, from top to bottom  <--      -->
        // 5 - items, from top to bottom      <--      <--
        if(stackPos < 0 || stackPos == 255) {
            int priority = thing->getStackPriority();

            // -1 or 255 => auto detect position
            // -2        => append

            bool append;
            if(stackPos == -2)
                append = true;
            else {
                append = (priority <= 3);

                // newer protocols does not store creatures in reverse order
                if(g_game.getClientVersion() >= 854 && priority == 4)
                    append = !append;

                // [ORDEM] REVERTIDO EM 06/08 19:0x.
                //
                // Eu tinha forcado "criatura nova entra PRIMEIRO" supondo que o
                // servidor (base Canary) fizesse insert(begin()). A suposicao
                // NUNCA foi confirmada: os congelados continuaram acontecendo
                // com ela ativa, e ela introduziu um bug novo e pior --
                // pisar no sqm de outro player fazia o client TROCAR AS
                // IDENTIDADES (o jogador ficava com nome e outfit do outro).
                //
                // Faz sentido: com a ordem invertida em relacao ao servidor,
                // todo pacote enderecado por (pos, stackpos) num tile com 2+
                // criaturas acerta a criatura errada -- inclusive o proprio
                // jogador. Voltando ao comportamento do upstream (append para
                // criatura em protocolo >= 854), que e o que estava valendo
                // antes e nunca produziu esse sintoma.
            }

            for(stackPos = 0; stackPos < (int)m_things.size(); ++stackPos) {
                int otherPriority = m_things[stackPos]->getStackPriority(); 
                if((append && otherPriority > priority) || (!append && otherPriority >= priority))
                    break;
            }
        } else if(stackPos > (int)m_things.size()) {
            // [ANGULO-A] o servidor citou um indice maior do que a pilha que o
            // client tem. O clamp abaixo "conserta" a insercao mas NAO conserta a
            // divergencia: dai em diante todo (pos, stackpos) deste tile aponta
            // para o thing errado. Era silencioso.
            static int s_clampLog = 0;
            s_clampLog++;
            if(s_clampLog <= 100 || (s_clampLog % 200) == 0)
                g_logger.error(stdext::format(
                    "[TILE-CLAMP] #%d pos=%s spServidor=%d tamClient=%d creature=%d id=%u",
                    s_clampLog, stdext::to_string(m_position).c_str(), stackPos,
                    (int)m_things.size(), (int)thing->isCreature(), (unsigned)thing->getId()));
            stackPos = m_things.size();
        }

        m_things.insert(m_things.begin() + stackPos, thing);

        // [ORFA] carimbo: quem colocou esta criatura aqui.
        if(thing->isCreature())
            g_touch[thing->getId()] = TouchRec{ g_ctxOpcode, g_ctxMsg, m_position, 'A' };

        if(!g_game.getFeature(Otc::GameNewCreatureStacking) && m_things.size() > MAX_THINGS) {
            // [ANGULO-A] PERDA SILENCIOSA CONFIRMADA POR CODIGO: com
            // GameNewCreatureStacking desligado (features.lua nunca liga esse bit
            // para o RubinOT/1520), tudo que passa do 10o thing do tile e jogado
            // fora sem log. Em sessao de cacaria as pilhas de loot passam de 10
            // com facilidade, e a partir dai o tile do client tem MENOS things do
            // que o do servidor -- todo stackpos citado depois disso erra o alvo.
            ThingPtr dropped = m_things[MAX_THINGS];   // copia: removeThing invalida a referencia
            g_map.dbgCountTruncatedThing();
            static int s_truncLog = 0;
            s_truncLog++;
            if(s_truncLog <= 100 || (s_truncLog % 200) == 0)
                g_logger.error(stdext::format(
                    "[TILE-TRUNC] #%d pos=%s descartando idx=%d creature=%d id=%u (n=%d)",
                    s_truncLog, stdext::to_string(m_position).c_str(), (int)MAX_THINGS,
                    (int)(dropped ? dropped->isCreature() : 0),
                    (unsigned)(dropped ? dropped->getId() : 0), (int)m_things.size()));
            removeThing(m_things[MAX_THINGS]);

            // Se quem foi descartado for JUSTAMENTE o thing que acabamos de
            // inserir, ele nao esta mais neste tile -- e o setPosition() la
            // embaixo daria a ele a posicao de um tile que nao o contem. Era
            // assim que nascia a criatura "invisivel": posicao certa, ausente da
            // pilha, e como a busca e por (posicao, stackpos) ela nunca mais era
            // encontrada. Sair antes deixa o thing coerente: sem posicao nova.
            if (dropped == thing) {
                if (g_game.isTileThingLuaCallbackEnabled())
                    callLuaField("onAddThing", thing);
                return;
            }
        }

        /*
        // check stack priorities
        // this code exists to find stackpos bugs faster
        int lastPriority = 0;
        for(const ThingPtr& thing : m_things) {
            int priority = thing->getStackPriority();
            VALIDATE(lastPriority <= priority);
            lastPriority = priority;
        }
        */
    }

    thing->setPosition(m_position);
    thing->onAppear();

    if(thing->isTranslucent())
        checkTranslucentLight();

    if(g_game.isTileThingLuaCallbackEnabled())
        callLuaField("onAddThing", thing);
}

bool Tile::removeThing(ThingPtr thing)
{
    if(!thing)
        return false;

    bool removed = false;

    if(thing->isEffect()) {
        EffectPtr effect = thing->static_self_cast<Effect>();
        auto it = std::find(m_effects.begin(), m_effects.end(), effect);
        if(it != m_effects.end()) {
            m_effects.erase(it);
            removed = true;
        }
    } else {
        // [UNICIDADE] Um mesmo ThingPtr nao pode ocupar dois indices do mesmo
        // tile -- o servidor nao tem como representar isso. Medido no log: 349
        // de 22021 dumps de tile tinham o mesmo CRE#id em dois indices.
        //
        // Com std::find so a PRIMEIRA entrada saia; a segunda ficava orfa, e
        // depois do onDisappear diferido (que zera m_position) o
        // Map::removeThing passa a resolver tile nulo -- nenhum pacote alcanca
        // aquela entrada nunca mais, e ela segue ocupando um indice, deslocando
        // todo (posicao, stackpos) do tile.
        //
        // Passa na regra dura por argumento ESTRUTURAL, sem tempo nem silencio:
        // o que sai a mais sao referencias repetidas ao MESMO objeto que o
        // chamador ja pediu para remover, comparadas por PONTEIRO. Outro thing
        // tem ponteiro diferente e nao e tocado. O tile so pode ficar mais
        // parecido com o do servidor, que nunca tem o mesmo objeto duas vezes.
        auto it = std::remove(m_things.begin(), m_things.end(), thing);
        if(it != m_things.end()) {
            m_things.erase(it, m_things.end());
            removed = true;
        }

        // SAIU DA PILHA => SAI TAMBEM DA LISTA DE CAMINHADA.
        //
        // Este e o fantasma que o "look" acabou de provar: o jogador olha o
        // tile e ve "solidified lava blob (vol:24)" -- o CADAVER. Ou seja a
        // morte funcionou, o corpo esta na pilha e a criatura NAO esta. Mesmo
        // assim ela continua desenhada, porque o Tile percorre DOIS laços de
        // desenho: m_things e m_walkingCreatures (linhas 501 e 537).
        //
        // Quem tira da lista de caminhada e o stopWalk(), chamado dentro do
        // Creature::onDisappear -- que e ADIADO por g_dispatcher e e CANCELADO
        // pelo Creature::onAppear. Como as criaturas morrem ANDANDO (os dumps
        // de morte saem com walking=1), qualquer re-adicao no mesmo ciclo
        // cancela o evento: m_removed nunca vira true, a posicao nunca e
        // invalidada, e o guarda de desenho (fantasmaNota, que so recusa
        // removida||posInvalida) deixa passar. A criatura fica de pe, com vida
        // cheia, em cima do proprio corpo.
        //
        // Tirar daqui e estrutural, nao heuristico: uma criatura que NAO esta
        // mais na pilha deste tile nao pode ser desenhada por ESTE tile, em
        // nenhum cenario. Nao mexe no objeto, nao mexe em outro tile, nao apaga
        // criatura -- se ela estiver viva em outro lugar, o tile de la e que a
        // desenha. E impossivel esconder criatura viva presente.
        // DESLIGADO EM 08/08 -- QUEBROU O DESENHO DO PASSO NORMAL.
        //
        // Efeito imediato relatado: "a cada passo que eu dou agora eu pisco, os
        // monstros tambem". A razao e que num movimento normal a criatura SAI
        // da pilha do tile A e entra no B, e e exatamente nesse intervalo que
        // ela e desenhada pela lista de caminhada -- que existe para cobrir a
        // animacao do passo. Tirando dali, ela some por um frame a cada passo.
        //
        // O raciocinio de que "quem saiu da pilha nao deve ser desenhado por
        // este tile" continua correto para o caso da MORTE, mas nao da para
        // aplicar na saida generica: sair da pilha e o estado NORMAL no meio de
        // um passo. Precisa de um discriminador que separe "saiu porque esta
        // andando" de "saiu porque morreu" -- e o candidato obvio (isWalking)
        // ja foi tentado antes como ORFA-WALK e era fragil no primeiro frame.
        if(false && removed && thing->isCreature()) {
            const CreaturePtr c = thing->static_self_cast<Creature>();
            auto itw = std::find(m_walkingCreatures.begin(), m_walkingCreatures.end(), c);
            if(itw != m_walkingCreatures.end()) {
                m_walkingCreatures.erase(itw);
                static int s_fw = 0;
                if(++s_fw <= 60 || (s_fw % 100) == 0)
                    g_logger.error(stdext::format(
                        "[FANTASMA-WALK] #%d '%s' id=%u saiu da pilha de %s e ainda estava "
                        "na lista de caminhada -- removida do desenho",
                        s_fw, c->getName().c_str(), (unsigned)c->getId(),
                        stdext::to_string(m_position).c_str()));
            }
        }

        // [ORFA] carimbo: quem tirou esta criatura daqui.
        if(removed && thing->isCreature())
            g_touch[thing->getId()] = TouchRec{ g_ctxOpcode, g_ctxMsg, m_position, 'R' };
    }

    if (removed && thing->isCreature()) {
        m_lastCreature = thing->getId();
    }

    // [ANGULO-B] So dispara o ciclo de vida se o thing REALMENTE estava neste
    // tile. Chamar onDisappear() num tile que nao contem o thing agenda o evento
    // diferido de Creature::onDisappear, que faz setPosition(Position()) e
    // m_removed = true -- ou seja, uma criatura VIVA, que so estava listada em
    // outro tile, perde a posicao. A partir dai ela some de TODAS as rotinas de
    // reconciliacao, porque todas exigem getPosition() valida (o [RECUP] do
    // 0x6D compara c->getPosition() == posicao citada; por isso ele marcava 0
    // recuperacoes mesmo com dezenas de "no creature found to move").
    if(removed) {
        // [EVICT-KEEP] Build 1 #3: quando e o PROPRIO client despejando por aware
        // range (g_ctxOpcode==0xE0, via Map::removeUnawareThings) uma CRIATURA,
        // NAO chamar onDisappear(). Ele faz setPosition(Position()) + m_removed=true,
        // e a posicao invalida (65535 65535 255) e exatamente o que impede a
        // escada de recuperacao do 0x6D de reancorar a criatura (todas as
        // tentativas exigem getPosition() valida). A criatura ja saiu da pilha
        // acima; suprimindo o onDisappear ela mantem a posicao e vira a orfa
        // RECUPERAVEL que a tentativa-3 (dbgUnawareEvicted) espera reencontrar.
        //
        // Escopo estreito de proposito: SO criatura, SO ctx 0xE0 (o marcador
        // sintetico do despejo por aware range -- nunca um opcode real do
        // servidor). Cadaver do servidor sai por 0x6C, jamais com 0xE0, entao
        // isto NAO reabre a regressao de corpo. removeUnawareThings ja nao
        // despeja o jogador local, entao o player nunca cai neste ramo.
        if(g_ctxOpcode == 0xE0 && thing->isCreature()) {
            static int s_evk = 0;
            if(++s_evk <= 40 || (s_evk % 200) == 0)
                g_logger.error(stdext::format(
                    "[EVICT-KEEP] #%d '%s' id=%u despejada por aware range em %s -- "
                    "onDisappear suprimido, posicao mantida para reancoragem",
                    s_evk, thing->static_self_cast<Creature>()->getName().c_str(),
                    (unsigned)thing->getId(), stdext::to_string(m_position).c_str()));
        } else {
            thing->onDisappear();
        }
    }
    else {
        static int s_noopLog = 0;
        s_noopLog++;
        if(s_noopLog <= 40 || (s_noopLog % 200) == 0)
            g_logger.error(stdext::format(
                "[B-NOOP-RM] #%d removeThing em %s NAO achou id=%u (creature=%d, m_position=%s) "
                "-- onDisappear suprimido para nao zerar a posicao dela",
                s_noopLog, stdext::to_string(m_position).c_str(), (unsigned)thing->getId(),
                (int)thing->isCreature(), stdext::to_string(thing->getPosition()).c_str()));
    }

    if(thing->isTranslucent())
        checkTranslucentLight();

    if (g_game.isTileThingLuaCallbackEnabled() && removed) {
        callLuaField("onRemoveThing", thing);
    }

    return removed;
}

ThingPtr Tile::getThing(int stackPos)
{
    if(stackPos >= 0 && stackPos < (int)m_things.size())
        return m_things[stackPos];
    return nullptr;
}

EffectPtr Tile::getEffect(uint16 id)
{
    for(const EffectPtr& effect : m_effects)
        if(effect->getId() == id)
            return effect;
    return nullptr;
}

bool Tile::hasThing(const ThingPtr& thing)
{
    return std::find(m_things.begin(), m_things.end(), thing) != m_things.end();
}

int Tile::getThingStackPos(const ThingPtr& thing)
{
    for(uint stackpos = 0; stackpos < m_things.size(); ++stackpos)
        if(thing == m_things[stackpos])
            return stackpos;
    return -1;
}

ThingPtr Tile::getTopThing()
{
    if(isEmpty())
        return nullptr;
    for(const ThingPtr& thing : m_things)
        if(!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop() && !thing->isCreature())
            return thing;
    return m_things[m_things.size() - 1];
}

std::vector<ItemPtr> Tile::getItems()
{
    std::vector<ItemPtr> items;
    for(const ThingPtr& thing : m_things) {
        if(!thing->isItem())
            continue;
        ItemPtr item = thing->static_self_cast<Item>();
        items.push_back(item);
    }
    return items;
}

std::vector<CreaturePtr> Tile::getCreatures()
{
    std::vector<CreaturePtr> creatures;
    for(const ThingPtr& thing : m_things) {
        if(thing->isCreature())
            creatures.push_back(thing->static_self_cast<Creature>());
    }
    return creatures;
}

ItemPtr Tile::getGround()
{
    ThingPtr firstObject = getThing(0);
    if(!firstObject)
        return nullptr;
    if(firstObject->isGround() && firstObject->isItem())
        return firstObject->static_self_cast<Item>();
    return nullptr;
}

int Tile::getGroundSpeed()
{
    if (m_speed)
        return m_speed;
    int groundSpeed = 100;
    if(ItemPtr ground = getGround())
        groundSpeed = ground->getGroundSpeed();
    return groundSpeed;
}

uint8 Tile::getMinimapColorByte()
{
    uint8 color = 255; // alpha
    if(m_minimapColor != 0)
        return m_minimapColor;

    for(const ThingPtr& thing : m_things) {
        if(!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop())
            break;
        uint8 c = thing->getMinimapColor();
        if(c != 0)
            color = c;
    }
    return color;
}

ThingPtr Tile::getTopLookThing()
{
    if(isEmpty())
        return nullptr;

    for(uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if(!thing->isIgnoreLook() && (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop()))
            return thing;
    }

    return m_things[0];
}

ThingPtr Tile::getTopLookThingEx(Point offset)
{
    auto creature = getTopCreatureEx(offset);
    if (creature)
        return creature;

    if (isEmpty())
        return nullptr;

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (!thing->isIgnoreLook() && (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop() && !thing->isCreature()))
            return thing;
    }

    return m_things[0];
}

ThingPtr Tile::getTopUseThing()
{
    if(isEmpty())
        return nullptr;

    for(uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (thing->isForceUse() || (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop() && !thing->isCreature() && !thing->isSplash()))
            return thing;
    }

    for (uint i = m_things.size() - 1; i > 0; --i) {
        ThingPtr thing = m_things[i];
        if (!thing->isSplash() && !thing->isCreature())
            return thing;
    }

    return m_things[0];
}

CreaturePtr Tile::getTopCreature()
{
    CreaturePtr creature;
    for(uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if(thing->isLocalPlayer()) // return local player if there is no other creature
            creature = thing->static_self_cast<Creature>();
        else if(thing->isCreature() && !thing->isLocalPlayer())
            return thing->static_self_cast<Creature>();
    }
    if(!creature && !m_walkingCreatures.empty())
        creature = m_walkingCreatures.back();

    // check for walking creatures in tiles around
    if(!creature) {
        for(int xi=-1;xi<=1;++xi) {
            for(int yi=-1;yi<=1;++yi) {
                Position pos = m_position.translated(xi, yi);
                if(pos == m_position)
                    continue;

                const TilePtr& tile = g_map.getTile(pos);
                if(tile) {
                    for(const CreaturePtr& c : tile->getCreatures()) {
                        if(c->isWalking() && c->getLastStepFromPosition() == m_position && c->getStepProgress() < 0.75f) {
                            creature = c;
                        }
                    }
                }
            }
        }
    }
    return creature;
}

CreaturePtr Tile::getTopCreatureEx(Point offset)
{
    static const int cords[][2] = { {1,1}, {0,1}, {1, 0}, {-1, 1}, {0, 0}, {1, -1}, {-1, 0}, {0, -1}, {-1, -1} };

    CreaturePtr localPlayer = nullptr;
    Point localPlayerOffset;

    for (auto& xy : cords) {
        Position pos = m_position.translated(xy[0], xy[1]);
        const TilePtr& tile = g_map.getTile(pos);
        if (!tile) continue;
        for (const CreaturePtr& c : tile->getCreatures()) {
            if (c->isLocalPlayer()) {
                localPlayer = c;
                localPlayerOffset = Point(offset.x - xy[0] * g_sprites.spriteSize(), offset.y - xy[1] * g_sprites.spriteSize());
                continue;
            }
            if (c->isInsideOffset(Point(offset.x - xy[0] * g_sprites.spriteSize(), offset.y - xy[1] * g_sprites.spriteSize())))
                return c;
        }
    }

    if (localPlayer && localPlayer->isInsideOffset(localPlayerOffset))
        return localPlayer;

    return nullptr;
}

ThingPtr Tile::getTopMoveThing()
{
    if(isEmpty())
        return nullptr;

    // "Item comum" = o que o Tibia empilha com prioridade 5: nem chao, nem
    // borda, nem onBottom, nem onTop, nem criatura. E o unico tipo que faz
    // sentido devolver para um arraste.
    auto ehComum = [](const ThingPtr& t) {
        return t && !t->isGround() && !t->isGroundBorder() && !t->isOnBottom()
                 && !t->isOnTop() && !t->isCreature();
    };

    // [ANGULO-C] O fallback "se o de cima nao move, pega o de baixo" vem do
    // OTClient de origem (o opentibiabr tem o mesmo `return m_things[i-1]`) e
    // assume que o de baixo tambem e item comum. No RubinOT isso e falso o
    // tempo todo: cada golpe cria uma poca de sangue, que e onBottom (p2) e
    // fica logo abaixo do cadaver, que e NotMoveable. Resultado medido no
    // client_log (sessao mso3990u):
    //
    //   tile = [0:item4406/p0 chao | 1:item2886/p2 sangue
    //           | 2:item6072/p5 cadaver | 3:item1854/p5 item]
    //
    // O laco pulava chao e sangue, parava no cadaver, via NotMoveable e
    // devolvia m_things[1] -- o SANGUE. O pacote saia com id=2886 stackpos=1
    // ([MOVE-OUT] #26/#27/#29/#31/#32), o servidor ignorava em silencio e o
    // item que o jogador queria (item1854) nunca era sequer considerado.
    // Como todo tile de combate tem sangue sob cadaver, arrastar item do chao
    // simplesmente nao funcionava ali.
    //
    // A correcao mantem a intencao original (pilha de itens comuns: se o de
    // cima nao move, pega o de baixo) mas so desce quando o de baixo E comum.
    // Senao segue procurando um comum movivel acima -- no exemplo, o item1854.
    ThingPtr naoMovivel;
    for(uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if(ehComum(thing)) {
            if(thing->isNotMoveable()) {
                if(i > 0 && ehComum(m_things[i-1]) && !m_things[i-1]->isNotMoveable())
                    return m_things[i-1];
                // Guarda o primeiro nao-movivel: se nao houver nenhum item
                // movivel no tile, devolver ELE faz o servidor responder
                // "You cannot move this object" -- feedback, em vez do
                // silencio que o sangue causava.
                if(!naoMovivel)
                    naoMovivel = thing;
                continue;
            }
            return thing;
        }
    }
    if(naoMovivel)
        return naoMovivel;

    for(const ThingPtr& thing : m_things) {
        if(thing->isCreature())
            return thing;
    }

    return m_things[0];
}

ThingPtr Tile::getTopMultiUseThing()
{
    if (isEmpty())
        return nullptr;

    if (CreaturePtr topCreature = getTopCreature())
        return topCreature;

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (thing->isForceUse())
            return thing;
    }

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop()) {
            if (i > 0 && thing->isSplash())
                return m_things[i - 1];
            return thing;
        }
    }

    return m_things.back();
}

ThingPtr Tile::getTopMultiUseThingEx(Point offset)
{
    if (CreaturePtr topCreature = getTopCreatureEx(offset))
        return topCreature;

    if (isEmpty())
        return nullptr;

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (thing->isForceUse() && !thing->isCreature())
            return thing;
    }

    for (uint i = 0; i < m_things.size(); ++i) {
        ThingPtr thing = m_things[i];
        if (!thing->isGround() && !thing->isGroundBorder() && !thing->isOnBottom() && !thing->isOnTop() && !thing->isCreature()) {
            if (i > 0 && thing->isSplash())
                return m_things[i - 1];
            return thing;
        }
    }

    for (uint i = m_things.size() - 1; i > 0; --i) {
        ThingPtr thing = m_things[i];
        if (!thing->isCreature())
            return thing;
    }

    return m_things[0];
}

bool Tile::isWalkable(bool ignoreCreatures)
{
    if(!getGround())
        return false;

    for(const ThingPtr& thing : m_things) {
        if(thing->isNotWalkable())
            return false;

        if(!ignoreCreatures) {
            if(thing->isCreature()) {
                CreaturePtr creature = thing->static_self_cast<Creature>();
                if(!creature->isPassable() && creature->canBeSeen() && !creature->isLocalPlayer())
                    return false;
            }
        }
    }
    return true;
}

bool Tile::isPathable()
{
    for(const ThingPtr& thing : m_things)
        if(thing->isNotPathable())
            return false;
    return true;
}

bool Tile::isFullGround()
{
    ItemPtr ground = getGround();
    if(ground && ground->isFullGround())
        return true;
    return false;
}

bool Tile::isFullyOpaque()
{
    ThingPtr firstObject = getThing(0);
    return firstObject && firstObject->isFullGround();
}

bool Tile::isSingleDimension()
{
    if(!m_walkingCreatures.empty())
        return false;
    for(const ThingPtr& thing : m_things)
        if(thing->getHeight() != 1 || thing->getWidth() != 1)
            return false;
    return true;
}

bool Tile::isLookPossible()
{
    for (const ThingPtr& thing : m_things)
        if (thing->blockProjectile())
            return false;
    return true;
}

bool Tile::isBlockingProjectile()
{
    for (const ThingPtr& thing : m_things)
        if (thing->blockProjectile())
            return true;
    return false;
}

bool Tile::isClickable()
{
    bool hasGround = false;
    bool hasOnBottom = false;
    bool hasIgnoreLook = false;
    for(const ThingPtr& thing : m_things) {
        if(thing->isGround())
            hasGround = true;
        if(thing->isOnBottom())
            hasOnBottom = true;
        if((hasGround || hasOnBottom) && !hasIgnoreLook)
            return true;
    }
    return false;
}

bool Tile::isEmpty()
{
    return m_things.size() == 0;
}

bool Tile::isDrawable()
{
    return !m_things.empty() || !m_walkingCreatures.empty() || !m_effects.empty();
}

bool Tile::mustHookEast()
{
    for(const ThingPtr& thing : m_things)
        if(thing->isHookEast())
            return true;
    return false;
}

bool Tile::mustHookSouth()
{
    for(const ThingPtr& thing : m_things)
        if(thing->isHookSouth())
            return true;
    return false;
}

bool Tile::hasCreature()
{
    for(const ThingPtr& thing : m_things)
        if(thing->isCreature())
            return true;
    return false;
}

bool Tile::hasBlockingCreature()
{
    for (const ThingPtr& thing : m_things)
        if (thing->isCreature() && !thing->static_self_cast<Creature>()->isPassable() && !thing->isLocalPlayer())
            return true;
    return false;
}

bool Tile::limitsFloorsView(bool isFreeView)
{
    // ground and walls limits the view
    ThingPtr firstThing = getThing(0);

    if(isFreeView) {
        if(firstThing && !firstThing->isDontHide() && (firstThing->isGround() || firstThing->isOnBottom()))
            return true;
    } else if(firstThing && !firstThing->isDontHide() && (firstThing->isGround() || (firstThing->isOnBottom() && firstThing->blockProjectile())))
        return true;
    return false;
}


bool Tile::canErase()
{
    return m_walkingCreatures.empty() && m_effects.empty() && m_things.empty() && m_flags == 0 && m_minimapColor == 0;
}

int Tile::getElevation()
{
    int elevation = 0;
    for(const ThingPtr& thing : m_things)
        if(thing->getElevation() > 0)
            elevation++;
    return elevation;
}

bool Tile::hasElevation(int elevation)
{
    return getElevation() >= elevation;
}

void Tile::checkTranslucentLight()
{
    if(m_position.z != Otc::SEA_FLOOR)
        return;

    Position downPos = m_position;
    if(!downPos.down())
        return;

    TilePtr tile = g_map.getOrCreateTile(downPos);
    if(!tile)
        return;

    bool translucent = false;
    for(const ThingPtr& thing : m_things) {
        if(thing->isTranslucent() || thing->hasLensHelp()) {
            translucent = true;
            break;
        }
    }

    if(translucent)
        tile->m_flags |= TILESTATE_TRANSLUECENT_LIGHT;
    else
        tile->m_flags &= ~TILESTATE_TRANSLUECENT_LIGHT;
}

void Tile::setText(const std::string& text, Color color)
{
    if (!m_text) {
        m_text = StaticTextPtr(new StaticText());
    }
    m_text->setText(text);
    m_text->setColor(color);
}

std::string Tile::getText()
{
    return m_text ? m_text->getCachedText().getText() : "";
}

void Tile::setTimer(int time, Color color)
{
    if (time > 60000) {
        g_logger.warning("Max tile timer value is 300000 (300s)!");
        return;
    }
    m_timer = time + g_clock.millis();
    if (!m_timerText) {
        m_timerText = StaticTextPtr(new StaticText());
    }
    m_timerText->setColor(color);
}

int Tile::getTimer()
{
    return m_timerText ? std::max<int>(0, m_timer - g_clock.millis()) : 0;
}

void Tile::setFill(Color color)
{
    m_fill = color;
}

bool Tile::canShoot(int distance)
{
    auto player = g_game.getLocalPlayer();
    if (!player) return false;
    auto playerPos = player->getPrewalkingPosition();
    if(distance > 0 && std::max<int>(std::abs<int>(m_position.x - playerPos.x), std::abs<int>(m_position.y - playerPos.y)) > distance)
       return false;
    return g_map.isSightClear(playerPos, m_position);
}
