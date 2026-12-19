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

#ifdef __EMSCRIPTEN__
#include <emscripten/heap.h>
#include <emscripten.h>
#endif
#include "protocolgame.h"

#include "localplayer.h"
#include "thingtypemanager.h"
#include "game.h"
#include "const.h"
#include "map.h"
#include "item.h"
#include "effect.h"
#include "missile.h"
#include "tile.h"
#include "statebridge.h"
#include "luavaluecasts_client.h"
#include <framework/core/eventdispatcher.h>
#include <framework/core/application.h>
#include <framework/util/extras.h>
#include <iostream>
#include <iomanip>
#include <sstream>
#include <set>
#include <vector>
#include <functional>
#include <algorithm>
#include <climits>

// Netunia debug instrumentation - flip to 1 to get verbose stderr from the
// FullMap creature/item parser. Off in production.
#define NETUNIA_DBG 0
#if NETUNIA_DBG
  #define NDBG(x) do { std::cerr << "[NETUNIA] " << x << std::endl; } while(0)
#else
  #define NDBG(x) ((void)0)
#endif
#include <framework/stdext/string.h>
#include <framework/stdext/time.h>

// MIRACLE: throttled error logging — same error message logs at most once
// every N occurrences. Without this, the JS console bridge in WASM gets
// flooded by 10k+ messages/s and the WASM freezes. Errors are still visible
// but limited to a sustainable rate so we can diagnose without crash.
#define MIRACLE_THROTTLE_LOG(msg) do {                                           \
    static int _cnt = 0;                                                          \
    static int _next = 1;                                                         \
    if (++_cnt >= _next) {                                                        \
        g_logger.error(stdext::format("[%dx] %s", _cnt, msg));                   \
        _next = _cnt * 2;  /* exponential backoff: log at 1,2,4,8,16,32,64...  */ \
    }                                                                              \
} while (0)

// MIRACLE: diagnostic log gate. Set to 1 to re-enable verbose logging during
// protocol debugging. Default 0 (off) for production — too much logging
// through the WASM→JS console bridge stalls Ctrl+Q/Ctrl+L logout and any
// other action that pumps the message loop while disconnecting.
#define MIRACLE_VERBOSE 0
#if MIRACLE_VERBOSE
  #define MLOG(x) g_logger.info(x)
#else
  #define MLOG(x) ((void)0)
#endif

// Rastro de things do tile stream (ver getThing). Fica em escopo de arquivo
// porque e alimentado em getThing e zerado no handshake, em parseMessage.
static int s_ttTrace = 0;

// ---------------------------------------------------------------------------
// [STACKDBG] Instrumentacao do ANGULO B (desalinhamento de stackpos).
//
// A pergunta que isto responde: quando o servidor cita (pos, stackpos) e o
// client falha, a criatura esta AUSENTE do tile ou esta PRESENTE em outro
// indice? Sem isto o log so diz "no thing at pos" / "no creature found to
// move", que nao distingue os dois casos -- e a correcao e diferente para
// cada um.
//
// Todos os contadores sao globais de arquivo (o parse e single-thread) e o
// log usa MIRACLE_THROTTLE_LOG (backoff exponencial) para nao afogar o
// console do WASM.
// ---------------------------------------------------------------------------
static Position s_lastMappedPos;          // (pos, stackpos) do ultimo getMappedThing
static int      s_lastMappedStackpos = -1;
// [DELTA] Onde o CLIENT colocou cada criatura no destino do 0x6D (o unico
// ponto que adivinha indice) e onde o SERVIDOR a cita depois. A diferenca e a
// correcao, medida em vez de suposta.
static std::map<uint32, std::pair<Position,int>> s_ondeColoquei;
static int s_deltaHist[17] = {0};
static int s_deltaHistB[17] = {0};   // [DELTA-B] tile ja tinha outra criatura
static int s_deltaTotal = 0;

// [AMBIGUO] resolucoes por (posicao, stackpos) num tile com 2+ criaturas.
// E a medida direta da ambiguidade: quantas vezes o servidor pediu "o que
// estiver neste indice" numa casa onde havia mais de um candidato.
static int s_ambTotal = 0;
static int s_ambComDuas = 0;
static int s_ambHist[9] = {0};

extern unsigned g_ctxOpcode;   // definidas em tile.cpp ([SEMENTE])
extern unsigned g_ctxMsg;
// [Build 2] ultimo toque (pos+msg+op) de uma criatura, de g_touch em tile.cpp.
extern bool dbgUltimoToque(uint32 id, Position& pos, unsigned& msg, unsigned& op);

static bool     s_lastMappedById = false; // true quando veio pelo ramo 0xffff (id)

// Contadores acumulados, despejados a cada 500 falhas.
static int s_sdMissTotal   = 0; // getMappedThing achou NADA no stackpos citado
static int s_sdWrongKind   = 0; // achou algo, mas nao era criatura (0x6D)
static int s_sdCreElsewhere= 0; // ... e HAVIA criatura no tile, em outro indice
static int s_sdCreNone     = 0; // ... e nao havia criatura nenhuma no tile
static int s_sdOffsetHist[16] = {0}; // histograma de (stackpos_servidor - indice_client)
static int s_sdTileShorter  = 0; // 0x6A: stackpos do servidor > tamanho do tile
static int s_sdNullThing    = 0; // tile stream: getThing devolveu nulo (drop silencioso)

// [RUIDO] Interruptor do rastro linha-a-linha ("[op]" e "[mv]"). Desligado por
// padrao: esses dois logam uma linha por OPCODE e por MOVIMENTO, o que enche o
// console e o client_log.txt a ponto de esconder o que interessa.
//
// O que continua ligado (e e o que diagnostica de fato): [DESALINHO],
// [FANTASMA], [MORTE], [DEL], [ORFA], [RECUPERA], os resumos periodicos e,
// principalmente, opcode nao tratado / parse exception -- que sao a pista viva
// do bug do monstro que nao morre.
//
// Ligue de volta so quando precisar reconstruir a ordem exata dos pacotes de um
// caso especifico.
static const bool kTraceVerboso = false;

// [ANGULO-E] Contador NAO limitado de opcodes. O rastro "[op] 0x.." tem teto de
// 2000 linhas por conexao, enquanto os traceError de falha nao tem teto nenhum.
// Consequencia: no log de 2.1 MB as conexoes longas aparecem com 4764 falhas de
// 0x6D contra apenas 6738 0x6D "vistos", e as fatias onde o rastro cala sao
// exatamente as que parecem ter uma "tempestade" de falhas. Sem um denominador
// honesto nao da para dizer se a taxa de falha e 1% ou 70% -- e essa e a
// diferenca entre "bug de estado raro" e "layout de fio errado".
static unsigned s_opCount[256] = {0};
static unsigned s_msgCount = 0;

// [MEDE-POS] Sonda de dessincronia de posicao. SO CONTA -- nao muda nada.
// Existe porque toda a analise anterior saiu de sessoes antigas: no build atual
// kTraceVerboso=false e [op]/[mv]/[DESLOC] vem ZERADOS, entao nao havia como
// saber se o problema ainda tem a mesma forma. Estes numeros medem o binario
// de hoje.
extern void sdLoginMarco(const char* nome, int extra);
static bool s_msgTeveShift = false;   // a mensagem moveu o centro (0x65-0x68)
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

// [ANCORA-SHIFT] (19/10/2026) Destino ABSOLUTO do ultimo passo do JOGADOR (0x6D) e
// em que mensagem veio. As fatias 0x65-0x68 nao carregam posicao: eram encaixadas
// em centro+-1, e o centro deriva do jogador (prewalk, passo perdido: [CENTRO]
// dx=+-3). Fatia encaixada 1-3 tiles fora = fileira/coluna certa fica PRETA e o
// servidor nao reenvia. O 0x6D do proprio jogador, que vem na MESMA mensagem logo
// antes do shift, diz onde o servidor realmente o poe.
static Position s_jogadorNovaPos;
static unsigned s_jogadorNovaMsg = 0xFFFFFFFFu;
static Position sdAncoraShift(Position pos, const char* dir)
{
    static int s_fAnc = -1;
    if (!sdFlagLigada("ancora", s_fAnc)) return pos;
    if (!g_game.getFeature(Otc::GameRubinotProtocol)) return pos;
    if (s_jogadorNovaMsg != s_msgCount || !s_jogadorNovaPos.isValid()) return pos;
    if (s_jogadorNovaPos.z != pos.z) return pos;
    const int dx = (int)s_jogadorNovaPos.x - (int)pos.x, dy = (int)s_jogadorNovaPos.y - (int)pos.y;
    // Cada passo do jogador ancora UM shift: sem isto, dois shifts na mesma
    // mensagem (dois passos, so um 0x6D reconhecido) caiam os dois na mesma
    // posicao e a segunda fatia repetia a fileira da primeira.
    s_jogadorNovaMsg = 0xFFFFFFFFu;
    if ((dx == 0 && dy == 0) || std::abs(dx) > 4 || std::abs(dy) > 4) return pos;
    static int s_anc = 0;
    if (++s_anc <= 60 || (s_anc % 100) == 0)
        g_logger.error(stdext::format(
            "[ANCORA-SHIFT] #%d fatia %s: centro+1 daria %s mas o servidor pos o jogador em %s (dx=%+d dy=%+d) -- usando a posicao do servidor",
            s_anc, dir, stdext::to_string(pos).c_str(), stdext::to_string(s_jogadorNovaPos).c_str(), dx, dy));
    return s_jogadorNovaPos;
}
static bool s_msgMoveuPlayer = false; // a mensagem moveu o proprio jogador
static bool s_msgAbsoluto = false;    // reancoramento (0x64/0x4B/0xBE/0xBF)
static int s_shiftTotal = 0;          // mensagens com shift
static int s_shiftSemMove = 0;        // ... e sem o jogador ter se movido
static int s_shiftSemMoveSeguidos = 0;    // sequencia atual
static int s_shiftSemMovePior = 0;        // maior sequencia da sessao
static Position s_posAntesDoAbsoluto;     // ultima posicao ANTES do reancoramento
// Indice global do opcode (sem teto). Serve de relogio para o [MORTE]: dois
// eventos com o mesmo m= vieram na MESMA mensagem do servidor, e a diferenca de
// op= diz quantos opcodes os separam.
static unsigned s_opSeq = 0;
// [REGISTRO] inicio do registro de criatura em curso (escopo de arquivo porque o
// dump acontece varios blocos abaixo de onde a posicao e capturada).
static int s_regInicio = 0;
// Teto do rastro [op], por conexao (zera no 0x1F). Alto de proposito: a morte
// que interessa acontece dezenas de milhares de opcodes depois do login.
static const int SD_OP_TRACE_CAP = 250000;

// [ANGULO-A] os QUATRO caminhos pelos quais getCreature devolve nulo. Todos
// consomem os bytes certos do registro (o stream NAO desalinha), entao o unico
// efeito e a criatura sumir do tile -- exatamente o sintoma relatado.
// Se estes quatro ficarem em 0 numa sessao, o descarte silencioso de
// setTileDescription esta REFUTADO como causa (foi o que os traceError zerados
// do log de 1.8 MB ja indicavam).
std::string g_ultimoLootNome;      // [PONTE-BESTIARY] nome do ultimo monstro lootado
int g_tilesCheios = 0, g_tilesVazios = 0, g_tilesPulados = 0;   // [TILE-CONTA]
static int s_sdCreNullKnown   = 0; // marcador 0x62 e criatura desconhecida
static int s_sdCreNullBadType = 0; // marcador 0x61 com creatureType fora de 0..4
static int s_sdCreNullTurn    = 0; // marcador 0x63 (turn) com criatura desconhecida
static int s_sdCreNullOther   = 0; // qualquer outro caminho nao mapeado

// Dump legivel da pilha de um tile: indice : tipo : id/nome : prioridade que
// Tile::addThing usaria em stackPos = -1.
static std::string sdDumpTile(const Position& pos)
{
    const TilePtr& tile = g_map.getTile(pos);
    if (!tile)
        return "<tile inexistente>";
    std::vector<ThingPtr> things = tile->getThings();
    std::string out = stdext::format("n=%d [", (int)things.size());
    for (size_t i = 0; i < things.size(); ++i) {
        const ThingPtr& t = things[i];
        if (!t) { out += stdext::format("%d:<null> ", (int)i); continue; }
        if (t->isCreature()) {
            CreaturePtr c = t->static_self_cast<Creature>();
            out += stdext::format("%d:CRE#%u'%s'/p%d ", (int)i, (unsigned)c->getId(),
                                  c->getName().c_str(), t->getStackPriority());
        } else {
            out += stdext::format("%d:item%d/p%d ", (int)i, (int)t->getId(), t->getStackPriority());
        }
    }
    out += stdext::format("] walking=%d", (int)tile->getWalkingCreatures().size());
    return out;
}

// Indice da PRIMEIRA criatura da pilha do client, ou -1.
static int sdFirstCreatureIndex(const Position& pos)
{
    const TilePtr& tile = g_map.getTile(pos);
    if (!tile) return -1;
    std::vector<ThingPtr> things = tile->getThings();
    for (size_t i = 0; i < things.size(); ++i)
        if (things[i] && things[i]->isCreature())
            return (int)i;
    return -1;
}

// ---------------------------------------------------------------------------
// [STACKDBG-HIST] Historico por tile.
//
// O que sobrou depois de fechar criatura invisivel: 5 falhas de getMappedThing
// numa sessao inteira, e em TODAS elas sp == numero de things do tile (miss#1
// sp=3/n=3, #2 sp=2/n=2, #3 sp=4/n=4, #4 sp=2/n=2, #5 sp=4/n=4). Isso nao e
// truncamento (TILE-TRUNC=0), nao e clamp (TILE-CLAMP=0) e nao e criatura
// perdida (CRE-NULL=0): o servidor cita exatamente o indice de APPEND, ou seja
// a pilha do client tem UM thing a menos e o que falta e o do TOPO.
//
// O que o log atual NAO diz -- e por isso a causa nao fecha -- e qual operacao
// deixou o tile curto. Cada falha e sempre em parseTileTransformThing (0x6B),
// mas o 0x6B so revela a divergencia; quem a criou foi alguma operacao
// ANTERIOR naquele mesmo tile. Este anel guarda as ultimas SD_HIST_CAP mutacoes de
// tile vindas do parse (6A/6B/6C/6D e o tile stream) com tamanho ANTES/DEPOIS,
// e o miss despeja as que sao daquele tile. Na proxima sessao a linha
// "[STACKDBG] miss#N ... hist(...)" mostra, sem inferencia, se o thing que
// falta nunca foi adicionado (nao ha 6A/desc que o inclua) ou se foi removido
// a mais (um 6C/6D que baixou n sem o servidor pedir).
//
// Nao cobre remocoes feitas FORA do parse -- a unica e removeUnawareThings,
// que ja loga "[UNAWARE-RM] ... de <pos>" com a posicao; cruzar por posicao.
// ---------------------------------------------------------------------------
struct SdTileEvent {
    Position    pos;
    const char* op;
    int         sp;      // stackpos citado pelo servidor (-1 = nao citado)
    unsigned    id;      // id do thing envolvido (0 = nenhum)
    int         kind;    // 1 = criatura, 0 = item/nada
    int         before;  // tamanho do tile ANTES (-1 = tile inexistente)
    int         after;   // tamanho do tile DEPOIS
    unsigned    seq;
};
static const unsigned SD_HIST_CAP = 4096;
static SdTileEvent s_sdHist[SD_HIST_CAP];
static unsigned    s_sdHistN = 0;

static int sdTileSize(const Position& pos)
{
    const TilePtr& t = g_map.getTile(pos);
    return t ? (int)t->getThings().size() : -1;
}

// Toda busca de criatura POR ID feita pelo parser passa por aqui, e carimba.
//
// Por que um wrapper em vez de carimbar em Map::getCreatureById: aquele getter
// tambem e chamado pela UI (battle list, mouse) e pelo Lua. Carimbar la faria
// toda criatura parecer viva o tempo todo, destruindo o proprio sinal. Aqui so
// passa o que veio do SERVIDOR, que e exatamente o que se quer medir.
//
// Isto existe porque a versao anterior carimbava em apenas DOIS pontos
// (getMappedThing e parseCreatureHealth): tudo que chegava por outro opcode
// -- outfit, velocidade, luz, skull, escudo, fala, dano -- nao carimbava nada,
// e a criatura parecia muda sem estar. Foi essa lacuna que fez o client apagar
// 75 criaturas numa sessao, monstro vivo entre elas.
static CreaturePtr sdCriaturaPorId(uint32 id)
{
    const CreaturePtr c = g_map.getCreatureById(id);
    if(c) c->marcarPacoteDoServidor();
    return c;
}


// [PILHA] Ordem das CRIATURAS na pilha do tile, de baixo para cima.
//
// Por que isto importa: o 0x6D endereca a criatura por (posicao, stackpos) e
// NUNCA por id. Num tile com 2+ criaturas, se esta ordem divergir da do
// servidor o pacote move a criatura ERRADA -- sem erro, sem log, sem nada. E
// quando a errada e o proprio jogador, o client passa a mover o personagem para
// onde o OUTRO andou: a camera segue o outro e o jogador jura que "virou" ele.
//
// O destino do 0x6D e o unico ponto do parse que NAO usa o indice do servidor
// (chama addThing com -1, deixando a regra de prioridade do client decidir).
// Todo o resto -- tile stream e 0x6A -- usa indice explicito. Entao a
// divergencia, se existir, nasce ali e so ali.
static std::vector<uint32> sdOrdemCriaturas(const Position& pos)
{
    std::vector<uint32> ids;
    const TilePtr& t = g_map.getTile(pos);
    if(t) {
        for(const ThingPtr& th : t->getThings())
            if(th && th->isCreature())
                ids.push_back(th->static_self_cast<Creature>()->getId());
    }
    return ids;
}

static std::string sdFmtIds(const std::vector<uint32>& v)
{
    std::string s;
    for(uint32 id : v) s += stdext::format("%u ", (unsigned)id);
    return s;
}

// Placar da medicao: quantas vezes a ordem do client bateu com a do servidor,
// quantas divergiu por INVERSAO exata e quantas divergiu de outro jeito. Sao
// tres numeros que decidem a correcao sozinhos, sem eu precisar supor nada.
static int s_pilhaOk = 0, s_pilhaInvertida = 0, s_pilhaOutra = 0;
// [RECUSA] O motivo de cada 0xA3 (ataque recusado) vem num 0xB4 da MESMA
// mensagem -- medido: 4395x logo antes e 2422x logo depois. Ate agora esse texto
// era descartado por um teto de 60 linhas no log de [msg], que se enche de
// dano/exp/loot nos primeiros ~20 segundos. Os unicos que escapavam foram
// "Sorry, not possible." e "There is not enough room.".
//
// Sem esse texto qualquer correcao do laco de ataque e chute: nao da para saber
// se o servidor recusa por distancia, por caminho bloqueado, por PZ, ou porque a
// criatura ja nao existe do lado dele. Medido: 201 episodios de alvo travado,
// 54 minutos, 93% acompanhados de 0xA3 -- e em 84% deles o servidor continuava
// MOVENDO a criatura, ou seja ela estava viva o tempo todo.
//
// CORRECAO 09/08: a medicao acima ("93% acompanhados de 0xA3 com motivo")
// nao filtrava por mode. Como o 0xA3 chega 2195x contra so 146 mortes, na
// pratica ele quase sempre vem colado num pacote de "matei o bicho" -- e o
// "motivo" capturado era o texto de loot/exp/dano daquele mesmo pacote, nao a
// razao real da recusa. O otclient oficial (opentibiabr/otclient) confirma:
// o 0xA3 la nao carrega motivo nenhum, essa correlacao e so heuristica deste
// fork. Agora s_ultimoTexto so grava quando mode==Otc::MessageFailure (o modo
// real de "recusa de acao" do Tibia) -- os 93% medidos acima estao invalidados,
// a proxima sessao com esse filtro e que vai dizer o numero real.
static std::string s_ultimoTexto;
static uint32      s_ultimoTextoMsg = 0;
static bool        s_a3Pendente     = false;
static uint32      s_a3PendenteMsg  = 0;
static int s_x6bIdentidade = 0;   // [IDENT-6B] mutacoes recusadas

// Grava uma mutacao. 'before' e medido pelo chamador ANTES de mexer no tile;
// o 'after' e medido aqui, depois.
static void sdRec(const Position& pos, const char* op, int sp, const ThingPtr& thing, int before)
{
    SdTileEvent& e = s_sdHist[s_sdHistN % SD_HIST_CAP];
    e.pos    = pos;
    e.op     = op;
    e.sp     = sp;
    e.id     = thing ? (unsigned)thing->getId() : 0u;
    e.kind   = (thing && thing->isCreature()) ? 1 : 0;
    e.before = before;
    e.after  = sdTileSize(pos);
    e.seq    = s_sdHistN;
    s_sdHistN++;
}

// Ultimas N mutacoes DESTE tile, da mais antiga para a mais recente.
static std::string sdDumpHistory(const Position& pos, int maxEntries = 14)
{
    std::vector<std::string> found;
    const unsigned n = std::min<unsigned>(s_sdHistN, SD_HIST_CAP);
    for (unsigned k = 0; k < n && (int)found.size() < maxEntries; ++k) {
        const SdTileEvent& e = s_sdHist[(s_sdHistN - 1 - k) % SD_HIST_CAP];
        if (!e.op || !(e.pos == pos))
            continue;
        found.push_back(stdext::format("#%u %s sp=%d %s%u n:%d->%d", e.seq, e.op, e.sp,
                                       e.kind ? "CRE" : "item", e.id, e.before, e.after));
    }
    std::string out = stdext::format("hist(seq=%u,achei=%d)[", s_sdHistN, (int)found.size());
    for (size_t i = found.size(); i > 0; --i) {
        out += found[i - 1];
        if (i > 1) out += " | ";
    }
    out += "]";
    return out;
}

// ---------------------------------------------------------------------------
// [MORTE] Os DOIS caminhos de morte do servidor.
//
// Pergunta em aberto: o servidor mata criatura por dois caminhos e so um manda
// 0x6C. O sintoma e a criatura de pe ao lado do proprio cadaver com o log
// LIMPO -- e limpo porque um 0x6A que so adiciona o corpo e um pacote
// perfeitamente valido: nada falha, nada e descartado, e o client nao tem como
// saber que aquela criatura devia ter saido junto. Toda a instrumentacao
// anterior mede FALHA; este caminho nao falha, entao ela e cega para ele.
//
// O dado que separa os dois caminhos e o mais simples possivel e nunca foi
// registrado: junto de CADA 0x6A, se o thing que entrou e cadaver e QUAL
// criatura estava naquele tile no instante da adicao.
//
//   caminho A (com 0x6C): o cadaver entra num tile SEM criatura -- o 0x6C ja a
//                         tirou, e ele aparece no historico do tile a poucos
//                         eventos de distancia, quase sempre na mesma mensagem.
//   caminho B (sem 0x6C): o cadaver entra num tile que AINDA TEM a criatura,
//                         tipicamente com healthPercent=0 (o 0x8C ja chegou).
//                         Se nada a remover depois, e fantasma permanente.
//
// Cada 0x6A de cadaver com criatura de pe abre uma entrada no anel; o primeiro
// 0x6C que tirar AQUELA criatura a fecha e grava o atraso em mensagens. As que
// morrem abertas sao o caminho B puro, e o resumo as lista por nome.
//
// Note que "cadaver" aqui e uma classificacao do CLIENT (atributos do .dat), nao
// algo que o servidor diga. Por isso o log imprime os tres atributos crus --
// lying/container/pickupable -- em vez de so o veredito: bau e deposito caem na
// mesma heuristica de reserva e precisam ser separaveis na leitura.
// ---------------------------------------------------------------------------
static bool sdEhCadaver(const ThingPtr& t)
{
    if (!t || t->isCreature())
        return false;
    if (t->isLyingCorpse())
        return true;
    // Reserva: neste fork nem todo cadaver carrega o atributo 'lying'. Container
    // que nao da para pegar cobre o resto (e tambem bau/deposito).
    return t->isContainer() && !t->isPickupable();
}

// Ultimo "6C del" registrado NESTE tile no anel de historico. Devolve a
// distancia em mutacoes do proprio tile (0 = foi a mutacao imediatamente
// anterior) ou -1 se nao houver nenhum. Isto e o que responde "veio 0x6C antes
// deste cadaver?" sem depender de eu ler o rastro [op] a mao.
static int sdUltimoDel(const Position& pos, unsigned* seqOut, unsigned* idOut, int* kindOut)
{
    const unsigned n = std::min<unsigned>(s_sdHistN, SD_HIST_CAP);
    int dist = 0;
    for (unsigned k = 0; k < n; ++k) {
        const SdTileEvent& e = s_sdHist[(s_sdHistN - 1 - k) % SD_HIST_CAP];
        if (!e.op || !(e.pos == pos))
            continue;
        if (e.op[0] == '6' && e.op[1] == 'C') {
            if (seqOut)  *seqOut  = e.seq;
            if (idOut)   *idOut   = e.id;
            if (kindOut) *kindOut = e.kind;
            return dist;
        }
        dist++;
    }
    return -1;
}

struct SdCorpse {
    Position    pos;
    unsigned    itemId;
    unsigned    creId;
    std::string creName;
    int         creHp;    // healthPercent da criatura no instante do 0x6A
    unsigned    msgSeq;   // s_msgCount do 0x6A
    unsigned    opSeq;    // s_opSeq do 0x6A
    bool        aberto;
};
static const unsigned SD_CORPSE_CAP = 64;
static SdCorpse s_corpses[SD_CORPSE_CAP];
static unsigned s_corpseN = 0;

static int s_morteSemCriatura   = 0; // cadaver entrou em tile ja sem criatura
static int s_morte6CAntes       = 0; // ... e havia 0x6C no historico daquele tile
static int s_morte6CMesmaMsg    = 0; // ... e o 0x6C veio na MESMA mensagem
static int s_morteComCriatura   = 0; // cadaver entrou com criatura ainda de pe
static int s_morteComCriaturaHp0= 0; // ... e o healthPercent dela ja era 0
static int s_morteFechadaPor6C  = 0; // ... e um 0x6C posterior a tirou
static int s_morteAtrasoMaxMsgs = 0; // maior atraso (mensagens) de um fechamento
// 0x6B trocando CRIATURA por CADAVER: a morte inteira num pacote so, sem 0x6C
// nenhum. E o candidato mais forte a segundo caminho -- se este contador subir,
// a resposta a pergunta "por que so um caminho manda 0x6C" e simplesmente que o
// outro nao precisa: ele substitui a criatura no lugar em vez de remove-la.
static int s_morte6BCreParaCadaver = 0;
static int s_morte6BItemParaCadaver= 0; // 0x6B trocando item por cadaver (loot mudando)

// Abre uma entrada: cadaver que entrou num tile onde a criatura continua de pe.
static void sdCorpseAbre(const Position& pos, unsigned itemId, const CreaturePtr& cre)
{
    SdCorpse& c = s_corpses[s_corpseN % SD_CORPSE_CAP];
    c.pos     = pos;
    c.itemId  = itemId;
    c.creId   = cre ? (unsigned)cre->getId() : 0u;
    c.creName = cre ? cre->getName() : std::string();
    c.creHp   = cre ? (int)cre->getHealthPercent() : -1;
    c.msgSeq  = s_msgCount;
    c.opSeq   = s_opSeq;
    c.aberto  = true;
    s_corpseN++;
}

// Um 0x6C acabou de tirar uma criatura. Se havia cadaver aberto esperando por
// ELA, fecha e devolve o atraso em MENSAGENS; -1 se nao havia nada esperando
// (isto e, o 0x6C nao veio de uma morte que este client tenha visto virar
// corpo).
//
// A busca e por ID DE CRIATURA, nao por tile, de proposito: o corpo nem sempre
// nasce onde a criatura estava -- "as vezes aparece um sqm ao lado" e um sintoma
// ja registrado. Casar por tile perderia exatamente esses casos e eles seriam
// contados como caminho B por engano. O tile do cadaver sai em corpsePosOut para
// o chamador comparar com o tile do 0x6C.
static int sdCorpseFecha(unsigned creId, Position* corpsePosOut, unsigned* itemIdOut)
{
    const unsigned n = std::min<unsigned>(s_corpseN, SD_CORPSE_CAP);
    for (unsigned k = 0; k < n; ++k) {
        SdCorpse& c = s_corpses[(s_corpseN - 1 - k) % SD_CORPSE_CAP];
        if (!c.aberto || c.creId != creId)
            continue;
        c.aberto = false;
        s_morteFechadaPor6C++;
        const int atraso = (int)(s_msgCount - c.msgSeq);
        if (atraso > s_morteAtrasoMaxMsgs)
            s_morteAtrasoMaxMsgs = atraso;
        if (corpsePosOut) *corpsePosOut = c.pos;
        if (itemIdOut)    *itemIdOut    = c.itemId;
        return atraso;
    }
    return -1;
}

// [RECUPERA-CORPO] So LEITURA (nao mexe em 'aberto'): existe um cadaver aberto
// para esta criatura? Usado pelo 0x6B para saber se o "thing" que ele resolveu
// por indice e na verdade um fantasma que ja tem corpo de verdade em outro
// lugar do tile. Ver o uso em parseTileTransformThing para o raciocinio
// completo.
static const SdCorpse* sdCorpseAbertoPara(unsigned creId)
{
    const unsigned n = std::min<unsigned>(s_corpseN, SD_CORPSE_CAP);
    for (unsigned k = 0; k < n; ++k) {
        const SdCorpse& c = s_corpses[(s_corpseN - 1 - k) % SD_CORPSE_CAP];
        if (c.aberto && c.creId == creId)
            return &c;
    }
    return nullptr;
}

// [ANGULO-E] "QUEM sumiu": a pergunta que nenhuma instrumentacao anterior
// respondia. O 0x6D so cita (pos, stackpos) -- nunca o id -- entao quando a
// busca falha nao da para saber se a criatura que o servidor esta movendo
// existe no client. Esta varredura resolve, e cada resposta aponta para uma
// correcao DIFERENTE:
//   naPos   : o client tem uma criatura que se diz EM pos, mas ela nao esta na
//             pilha daquele tile -> corrupcao de INDICE, nao perda de criatura
//             (culpado provavel: Tile::addThing / clamp / MAX_THINGS).
//   perto   : a criatura esta a 1..4 tiles -> ela foi perdida ha N passos e
//             congelou; o servidor seguiu andando com ela. Confirma o modelo
//             "primeira falha e permanente".
//   semPos  : posicao invalida ou m_removed -> alguem a TIROU do mapa
//             (Creature::onDisappear deferido, removeUnawareThings ou 0x6C) e
//             ela nunca voltou. Cruzar com [UNAWARE-RM].
//   nenhuma : o client nunca criou essa criatura -> perda no tile stream
//             (cruzar com [STACKDBG] tileStream thing NULO / [CRE-NULL]).
static std::string sdWhoIsMissing(const Position& pos)
{
    int naPos = 0, perto = 0, semPos = 0, total = 0;
    std::string det;
    for (const auto& pair : g_map.dbgKnownCreatures()) {
        const CreaturePtr& c = pair.second;
        if (!c) continue;
        total++;
        const Position cp = c->getPosition();
        if (!cp.isValid() || c->isRemoved()) { semPos++; continue; }
        if (cp.z != pos.z) continue;
        const int dx = std::abs(cp.x - pos.x);
        const int dy = std::abs(cp.y - pos.y);
        if (dx > 4 || dy > 4) continue;
        const TilePtr& t = g_map.getTile(cp);
        const bool noTile = !(t && t->hasThing(c));
        if (dx == 0 && dy == 0) naPos++; else perto++;
        if (det.size() < 260)
            det += stdext::format("%s'%s'@%d,%d%s ", (dx == 0 && dy == 0) ? "=" : "~",
                                  c->getName().c_str(), cp.x, cp.y, noTile ? "!foraDoTile" : "");
    }
    return stdext::format("quemSumiu: naPos=%d perto=%d semPos=%d conhecidas=%d [%s]",
                          naPos, perto, semPos, total, det.c_str());
}

// ---------------------------------------------------------------------------
// [RECUPERA] ANGULO C -- tornar a falha NAO permanente.
//
// O desenho do 0x6D e fragil por construcao: o pacote so cita (posicao,
// stackpos) e NUNCA o id da criatura (o ramo por id existe -- x == 0xffff --
// mas ver s_recByIdTotal para saber se este fork o usa). Uma unica falha
// condena a criatura para sempre, porque nada volta a procura-la.
//
// A instrumentacao ja media QUANDO a busca falha. O que faltava medir era o
// passo seguinte -- e ele mostrou uma falha DIFERENTE e muito pior:
//
//   "unable to remove creature"  (parseCreatureMove)  8x
//   "unable to remove thing"     (parseTileTransformThing) 8x
//   "got a thing with invalid stackpos" (Thing::getStackPos) 8x
//
// As 8 de "invalid stackpos" vem SEMPRE coladas nas 8 de "unable to remove
// thing" (8/8, linhas 2394/2395, 2397/2398, 2511/2512, 3054/3055, 4763/4764,
// 4820/4821, 4823/4824, 5116/5117 do log). Isso fecha o mecanismo:
//
//   getMappedThing ACHOU o thing na lista do tile citado, mas o m_position do
//   proprio thing aponta para outro lugar (ou para um tile que nao existe
//   mais). Como Map::removeThing procura em thing->getTile(), que e
//   g_map.getTile(m_position), ela procura no tile ERRADO, volta false, e os
//   dois parsers fazem "return".
//
// As consequencias sao exatamente os sintomas relatados:
//   1. o 0x6D e ABANDONADO -> a criatura congela e o servidor segue andando
//      com ela. A falha vira permanente sem nunca ter sido uma "miss".
//   2. o thing continua DENTRO da lista daquele tile, e agora nada mais
//      consegue tira-lo (removeThing sempre olhara o tile errado). Ele ocupa um
//      indice para sempre -> todo (pos, stackpos) seguinte daquele tile fica
//      deslocado.
//   3. no 0x6B a posicao usada para colocar o corpo e thing->getPosition() --
//      a DEFASADA -- e nao a que o servidor citou. Quando o m_position velho
//      ainda e um tile valido isso NAO gera log nenhum: o corpo simplesmente
//      nasce no tile errado. E o "as vezes o corpo aparece um sqm ao lado".
//
// A correcao aqui NAO inventa nada: usa a posicao/indice que o SERVIDOR acabou
// de citar em vez da copia defasada guardada no thing. No caso saudavel os
// dois valores sao identicos (getMappedThing pegou o thing exatamente de
// tile(s_lastMappedPos)[s_lastMappedStackpos]), entao e no-op; no caso
// quebrado e a unica leitura correta. So pode ADICIONAR informacao certa.
// ---------------------------------------------------------------------------
static int s_recByIdTotal      = 0; // getMappedThing entrou pelo ramo 0xffff (por id)
static int s_recByPosTotal     = 0; // ... e pelo ramo por (pos, stackpos)
static int s_recDestrava6D     = 0; // 0x6D: thing preso em tile alheio, destravado
static int s_recDestrava6B     = 0; // 0x6B: idem
static int s_recDestrava6C     = 0; // 0x6C: idem
static int s_recPos6BCorrigida = 0; // 0x6B: corpo ia para a posicao defasada
static int s_recReancora6D     = 0; // 0x6D: criatura orfa reancorada pela posicao citada
static int s_recReancoraRecusada = 0; // ... candidata existia mas foi RECUSADA (guardas)
static int s_recCuraDuplicada  = 0; // 0x6B cura: recusada porque duplicaria um id

// Tira 'thing' da lista do tile que o SERVIDOR citou. Usada so quando
// Map::removeThing ja falhou -- ou seja, quando o thing esta preso num tile que
// ele proprio nao aponta e que nenhuma outra rotina consegue mais alcancar.
// Devolve true se destravou.
static bool sdDetachFromCitedTile(const ThingPtr& thing, const Position& citedPos)
{
    if (!thing || !citedPos.isValid())
        return false;
    const TilePtr& cited = g_map.getTile(citedPos);
    if (!cited || !cited->hasThing(thing))
        return false;
    return cited->removeThing(thing);
}

static void sdDumpCounters()
{
    // [PILHA] O VEREDITO sobre a ordem das criaturas, em tres numeros. Cada um
    // manda uma correcao diferente, e nenhuma delas e palpite:
    //   invertida >> 0 e outra ~ 0  -> a regra de insercao do client (append
    //       para criatura, tile.cpp) esta ao contrario da do servidor. Basta
    //       inverter e a ambiguidade do 0x6D acaba.
    //   outra >> 0                  -> nao e so ordem: o client tem/perde
    //       criaturas que o servidor nao tem no tile. Ai a causa e outra.
    //   ok >> 0 e os dois zerados   -> a ordem NAO e o problema; a troca de
    //       identidade vem de outro caminho e eu procuro no lugar errado.
    g_logger.error(stdext::format(
        "[PILHA] veredito da ordem de criaturas: ok=%d invertida=%d outra=%d",
        s_pilhaOk, s_pilhaInvertida, s_pilhaOutra));

    // [DELTA] O VEREDITO que decide a correcao do destino do 0x6D.
    // Se tudo cair em 0, a regra do client bate com a do servidor e a causa e
    // outra. Se concentrar em +1 ou -1, e exatamente esse o ajuste.
    {
        std::string h;
        for (int i = 0; i < 17; i++)
            if (s_deltaHist[i]) h += stdext::format("%+d:%d ", i - 8, s_deltaHist[i]);
        g_logger.error(stdext::format(
            "[DELTA-A] tile SEM outra criatura (a regra e no-op): {%s}", h.c_str()));
        std::string hb;
        for (int i = 0; i < 17; i++)
            if (s_deltaHistB[i]) hb += stdext::format("%+d:%d ", i - 8, s_deltaHistB[i]);
        // [DELTA-B] E ESTE que decide a ordem: so aqui append e prepend dao
        // indices diferentes. Se concentrar em 0, a regra do client esta certa.
        // Se concentrar em -1, a criatura nova deveria entrar ABAIXO -- e a
        // inversao (que foi revertida em 06/08 por atribuicao errada ao
        // [IDENT-6B]) volta a ser a correcao.
        g_logger.error(stdext::format(
            "[DELTA-B] tile COM outra criatura (a regra decide): total=%d {%s}",
            s_deltaTotal, hb.c_str()));
        g_logger.error(stdext::format(
            "[IDENT-6B] mutacoes recusadas nesta sessao: %d", s_x6bIdentidade));

        // [AMBIGUO] o veredito que o [DELTA-B] nunca chegou a dar.
        std::string ha;
        for (int i = 2; i <= 8; i++)
            if (s_ambHist[i]) ha += stdext::format("%dcre:%d ", i, s_ambHist[i]);
        g_logger.error(stdext::format(
            "[AMBIGUO] resolucoes por posicao=%d | em tile com 2+ criaturas=%d (%.1f%%) {%s}",
            s_ambTotal, s_ambComDuas,
            s_ambTotal ? (100.0 * s_ambComDuas / s_ambTotal) : 0.0, ha.c_str()));
    }

    // [CARIMBO] O numero que decide se "mudo" pode virar decisao.
    //
    // ressuscitou = criatura que passou do limiar de silencio e depois recebeu
    // pacote, ou seja FALSO MUDO. Se isto for ~0 numa sessao inteira, o sinal e
    // confiavel e da para agir sobre ele (tirar o fantasma do tile). Se for
    // alto, o carimbo AINDA esta incompleto e nada pode se apoiar nele.
    g_logger.error(stdext::format(
        "[CARIMBO] carimbos=%d falsoMudo(ressuscitou apos 3s)=%d",
        Creature::sdCarimbos, Creature::sdRessuscitou));

    // [HEAP] Quanto de memoria ESTE slot esta usando. Entrou em 06/09/2026 para
    // medir, e nao estimar, o efeito do [SPR-SOB-DEMANDA]: antes dele o .spr de
    // 1 GB era copiado inteiro para dentro do heap de CADA instancia, e o painel
    // roda ate 4 slots no mesmo processo do navegador -- a suspeita e que essa
    // era a origem dos travamentos que pulavam de um slot para outro. Com a
    // leitura sob demanda o esperado e algo na casa das centenas de MB por slot,
    // nao mais de 1 GB. Sai junto do resumo periodico, entao e uma linha a cada
    // ~20 s por slot: da para ver o crescimento ao longo da sessao.
#ifdef __EMSCRIPTEN__
    g_logger.error(stdext::format("[HEAP] wasm=%d MB", (int)(emscripten_get_heap_size() / (1024 * 1024))));
#endif

    std::string h;
    for (int i = 0; i < 16; i++)
        if (s_sdOffsetHist[i]) h += stdext::format("%d:%d ", i - 8, s_sdOffsetHist[i]);
    g_logger.error(stdext::format(
        "[STACKDBG] resumo: miss=%d wrongKind=%d (creEmOutroIndice=%d semCriatura=%d) "
        "tileCurtoNo6A=%d thingNuloNoTileStream=%d offset(servidor-client)={%s}",
        s_sdMissTotal, s_sdWrongKind, s_sdCreElsewhere, s_sdCreNone,
        s_sdTileShorter, s_sdNullThing, h.c_str()));
    // [ANGULO-A] o veredito do descarte silencioso vai junto do resumo: se estes
    // quatro forem 0 e s_sdNullThing tambem, a criatura nunca foi perdida no
    // tile stream e a causa esta em outro lugar (0x6A/0x6B/0x6C/0x6D ou remocao
    // por falta de "aware range").
    g_logger.error(stdext::format(
        "[CRE-NULL] resumo: known0x62=%d tipoInvalido0x61=%d turn0x63=%d desconhecido=%d "
        "| tileTruncadoMAX_THINGS=%d addThingSemTile=%d creaturasTiradasPorAwareRange=%d",
        s_sdCreNullKnown, s_sdCreNullBadType, s_sdCreNullTurn, s_sdCreNullOther,
        g_map.dbgTruncatedThings(), g_map.dbgAddThingNoTile(), g_map.dbgUnawareCreatureRemovals()));

    // [MEDE-POS] O numero que importa: de todas as mensagens em que o servidor
    // deslocou o centro (= um passo do proprio jogador), em quantas o jogador
    // NAO se moveu no client? E, principalmente, qual a maior SEQUENCIA disso --
    // uma sequencia longa e a assinatura de "posicao congelada"; casos isolados
    // e espalhados sao so ruido que o proprio client corrige.
    g_logger.error(stdext::format(
        "[MEDE-POS] shift=%d semMovePlayer=%d (%.1f%%) piorSequencia=%d",
        s_shiftTotal, s_shiftSemMove,
        s_shiftTotal ? (100.0 * s_shiftSemMove / s_shiftTotal) : 0.0,
        s_shiftSemMovePior));

    // [ANGULO-E] denominador honesto: totais SEM teto dos opcodes de mapa.
    // "6D=%u" ao lado de "miss=%d" da a taxa de falha real da sessao.
    g_logger.error(stdext::format(
        "[OPTOTAL] msgs=%u 6A=%u 6B=%u 6C=%u 6D=%u 64=%u 65=%u 66=%u 67=%u 68=%u BE=%u BF=%u 8C=%u 28=%u 4B=%u 6E=%u 0A=%u 17=%u 1F=%u 0F=%u",
        s_msgCount, s_opCount[0x6A], s_opCount[0x6B], s_opCount[0x6C], s_opCount[0x6D],
        s_opCount[0x64], s_opCount[0x65], s_opCount[0x66], s_opCount[0x67], s_opCount[0x68],
        s_opCount[0xBE], s_opCount[0xBF], s_opCount[0x8C], s_opCount[0x28],
        s_opCount[0x4B], s_opCount[0x6E], s_opCount[0x0A], s_opCount[0x17], s_opCount[0x1F], s_opCount[0x0F]));

    // [RECUPERA] quantas vezes a recuperacao SALVOU a operacao, separada por
    // tipo. "destrava" = o thing estava preso num tile que ele nao aponta e o
    // parser ia abandonar o pacote; "pos6BCorrigida" = o corpo ia nascer na
    // posicao defasada do thing em vez da citada pelo servidor (este e o unico
    // que era 100% SILENCIOSO antes); "reancora" = criatura orfa recolocada.
    // "porId" ao lado de "porPos" responde, com numero e nao com deducao, se
    // este fork usa o ramo 0xffff do getMappedThing -- se porId ficar em 0 numa
    // sessao inteira, o 0x6D deste servidor nao carrega id nenhum e qualquer
    // ideia de "procurar por id" esta descartada na origem.
    g_logger.error(stdext::format(
        "[RECUPERA] resumo: getMappedThing porPos=%d porId=%d | destrava6D=%d destrava6B=%d "
        "destrava6C=%d pos6BCorrigida=%d reancora6D=%d reancoraRecusada=%d curaDuplicadaRecusada=%d",
        s_recByPosTotal, s_recByIdTotal, s_recDestrava6D, s_recDestrava6B, s_recDestrava6C,
        s_recPos6BCorrigida, s_recReancora6D, s_recReancoraRecusada, s_recCuraDuplicada));

    // [MORTE] O veredito sobre os dois caminhos, em uma linha.
    //   comCriatura=0  -> so existe UM caminho e ele sempre manda 0x6C primeiro;
    //                     a hipotese dos dois caminhos cai aqui.
    //   comCriatura>0 e fechadaPor6C == comCriatura -> os dois caminhos existem,
    //                     mas ambos mandam 0x6C; a diferenca e so a ORDEM (num
    //                     deles o corpo vem antes) e atrasoMaxMsgs diz por
    //                     quantas mensagens o fantasma fica visivel.
    //   fechadaPor6C < comCriatura -> ha morte que NUNCA manda 0x6C. As abertas
    //                     estao listadas por nome logo abaixo, e cada uma delas e
    //                     um fantasma permanente na tela.
    //   6B creParaCadaver>0 -> o segundo caminho e o 0x6B: a criatura vira
    //                     cadaver no lugar, num pacote so. Nesse caminho o 0x6C
    //                     nao esta faltando, ele e desnecessario -- e a resposta
    //                     para "por que so um manda 0x6C" e essa, nao um bug.
    g_logger.error(stdext::format(
        "[MORTE] resumo: 6A cadaverSemCriatura=%d (com6Cantes=%d, mesmaMutacao=%d) | "
        "6A cadaverComCriatura=%d (hp0=%d) fechadaPor6C=%d atrasoMaxMsgs=%d | "
        "6B creParaCadaver=%d itemParaCadaver=%d | corpsesVistos=%u",
        s_morteSemCriatura, s_morte6CAntes, s_morte6CMesmaMsg,
        s_morteComCriatura, s_morteComCriaturaHp0, s_morteFechadaPor6C,
        s_morteAtrasoMaxMsgs, s_morte6BCreParaCadaver, s_morte6BItemParaCadaver,
        s_corpseN));

    std::string abertas;
    int nAbertas = 0;
    const unsigned nc = std::min<unsigned>(s_corpseN, SD_CORPSE_CAP);
    for (unsigned k = 0; k < nc; ++k) {
        const SdCorpse& c = s_corpses[(s_corpseN - 1 - k) % SD_CORPSE_CAP];
        if (!c.aberto)
            continue;
        nAbertas++;
        if (abertas.size() < 700)
            abertas += stdext::format("CRE#%u'%s'hp%d cadaver=%u em %s m=%u(ha %d msgs) | ",
                                      c.creId, c.creName.c_str(), c.creHp, c.itemId,
                                      stdext::to_string(c.pos).c_str(), c.msgSeq,
                                      (int)(s_msgCount - c.msgSeq));
    }
    if (nAbertas)
        g_logger.error(stdext::format(
            "[MORTE] FANTASMAS (cadaver no chao e criatura nunca removida) n=%d: %s",
            nAbertas, abertas.c_str()));
}

// ---------------------------------------------------------------------------
// [MKT-CPP] (22/09/2026) O mercado do RubinOT e parseado em LUA
// (modules/game_market/marketprotocol.lua) e despachado pelo
// callLuaField("onOpcode") mais abaixo. Medido em producao HOJE:
//   - o servidor MANDA o 0xF6 (MarketEnter). Payload de 3 bytes, "u8 ofertas,
//     u16 itensNoDeposito" = 00 00 00, batendo com o "Your depot contains 0
//     item." da mesma rajada. Os 38 bytes seguintes sao outros opcodes
//     legitimos (dois 0xEE de saldo: banco=0, inventario=15);
//   - o opcode 246 ESTA registrado em opcodeCallbacks -- provado no terminal
//     do jogo: registerProtocol() devolve "opcode 246 already registered";
//   - NAO ha um unico erro de lua no log do dia;
//   - e mesmo assim o onOpcode devolve false, o 0xF6 cai no unhandledOpcode e
//     a mensagem inteira e DRENADA. A janela nunca abre e os 0xEE de saldo
//     morrem junto.
// Funcionava em 09/09 ("[MKT] onMarketEnter: itens no deposito=4 ... premium=
// true"), entao e regressao, nao recurso ausente.
//
// Sem saber ainda POR QUE a resolucao pelo campo do objeto falha, a saida e
// nao depender so dela. Duas redes, nesta ordem, e so para 246..249:
//   1. tentar o MESMO onOpcode pelo caminho GLOBAL (_G.ProtocolGame.onOpcode)
//      em vez do campo do objeto. Se o furo for a resolucao do campo, isto
//      conserta TODOS os opcodes lua de uma vez e reaproveita os parsers que
//      ja funcionavam -- inclusive browse (0xF9) e detail (0xF8), que sao
//      grandes demais para reimplementar aqui sem introduzir bug novo;
//   2. se ainda assim falhar, parsear o 246 aqui e chamar
//      modules.game_market.Market.onMarketEnter direto, para no minimo a
//      janela abrir com o saldo certo.
// As duas so rodam DEPOIS do caminho normal falhar, entao nenhum opcode que
// ja funciona muda de comportamento.
// ---------------------------------------------------------------------------

// Chama modules.game_market.Market.<campo> com os argumentos ja empilhados por
// 'empilhaArgs'. Devolve false se o modulo nao estiver carregado.
static bool sdChamaMarketLua(const char* campo, int nArgs,
                             const std::function<void()>& empilhaArgs)
{
    g_lua.getGlobalField("modules", "game_market");
    if (g_lua.isNil()) { g_lua.pop(); return false; }
    g_lua.getField("Market");
    if (g_lua.isNil()) { g_lua.pop(2); return false; }
    g_lua.getField(campo);
    if (!g_lua.isFunction()) { g_lua.pop(3); return false; }
    empilhaArgs();
    g_lua.safeCall(nArgs, 0);
    g_lua.pop(2);                       // Market, game_market
    return true;
}

// Saldo que o market mostra. No fork ele NAO vem no 0xF6: vem do 0xEE
// (onResourceBalance) e e somado por Market.getMoney(), que ja trata a regra
// de banco + carregado. Replicar a soma aqui seria duplicar regra de negocio.
static double sdMarketSaldoLua()
{
    double saldo = 0;
    g_lua.getGlobalField("modules", "game_market");
    if (g_lua.isNil()) { g_lua.pop(); return 0; }
    g_lua.getField("Market");
    if (g_lua.isNil()) { g_lua.pop(2); return 0; }
    g_lua.getField("getMoney");
    if (g_lua.isFunction()) {
        if (g_lua.safeCall(0, 1) == 1)
            saldo = g_lua.popNumber();
    } else {
        g_lua.pop();
    }
    g_lua.pop(2);
    return saldo;
}

// Rede 2: parse do 0xF6 aqui e chamada direta do handler lua.
static bool sdMercadoEnterEmCpp(const InputMessagePtr& msg)
{
    // Layout de parseRubinotMarketEnter (tirado do binario deles, FUN_14055e4d0):
    //   u8 ofertas, u16 nDeposito,
    //   nDeposito x { u32 itemId, [u8 tier se classification > 0 e id != 3321],
    //                 u16 quantidade }
    const int ofertas = msg->getU8();
    const int nDeposito = (int)msg->getU16();
    std::vector<std::pair<int, int>> deposito;
    for (int i = 0; i < nDeposito; i++) {
        const int itemId = (int)msg->getU32();
        if (itemId != 3321) {
            const ThingTypePtr& tt = g_things.getThingType(itemId, ThingCategoryItem);
            if (tt && tt->getClassification() > 0)
                msg->getU8();                       // tier
        }
        const int qtd = (int)msg->getU16();
        deposito.emplace_back(itemId, qtd);
    }

    const double saldo = sdMarketSaldoLua();
    const bool ok = sdChamaMarketLua("onMarketEnter", 5, [&]() {
        g_lua.newTable();                           // depotItems[itemId] = qtd
        for (const auto& par : deposito) {
            g_lua.pushInteger(par.second);
            g_lua.rawSeti(par.first);
        }
        g_lua.pushInteger(ofertas);
        g_lua.pushNumber(saldo);
        g_lua.pushInteger(-1);                      // vocacao: o fork nao manda
        g_lua.pushNil();                            // items: saem do .dat
    });
    g_logger.error(stdext::format(
        "[MKT-CPP] 0xF6 tratado no C++: ofertas=%d deposito=%d saldo=%.0f janela=%s",
        ofertas, nDeposito, saldo, ok ? "abriu" : "MODULO AUSENTE"));
    return ok;
}

void ProtocolGame::parseMessage(const InputMessagePtr& msg)
{
    // CELLENIUM: the server's 0x43 packet enables GameMiracleLoginLayout (129)
    // and GameMiracleTileLayout (130) — features that belong to a different OT
    // server and would corrupt the Cellenium parse paths if left active.
    // Force-enable GameRubinotProtocol and force-disable the Miracle flags at
    // the top of every parseMessage so they can never bleed into Cellenium code.
    if (g_app.getName() == "Cellenium") {
        g_game.enableFeature(Otc::GameRubinotProtocol);
        g_game.disableFeature(Otc::GameMiracleLoginLayout);
        g_game.disableFeature(Otc::GameMiracleTileLayout);
        // CAUSA DAS "CRIATURAS INVISIVEIS". Com esta feature DESLIGADA o
        // Tile::addThing corta o tile em MAX_THINGS = 10 e joga fora o excedente
        // -- e o thing descartado ainda recebe setPosition() no fim da funcao.
        // Resultado medido no log: criatura com m_position = o tile, mas AUSENTE
        // da lista do tile ("!foraDoTile" no [STACKDBG]). Como getMappedThing
        // busca por (posicao, stackpos) e nunca por id, essa criatura fica
        // perdida para SEMPRE: todo passo dela vira "no thing at pos" +
        // "no creature found to move", ela some da tela e continua batendo.
        // Numa cacaria, pilha de loot + varios monstros no mesmo tile passa de
        // 10 com facilidade -- por isso o bug e intermitente e acumulativo
        // dentro da conexao, zerando so no relogin.
        // A propria descricao da feature no gamelib/const.lua e "Ignore
        // MAX_THINGS limit while adding to tile", que e exatamente o que este
        // fork de Tibia 12 precisa.
        g_game.enableFeature(Otc::GameNewCreatureStacking);
        // [STORE] Mesma razao do bloco em ProtocolGame::onConnect: sem esta
        // feature o botao Shop abre uma janela morta (shop.lua:105 nao chama
        // openStore). Repetido aqui porque um setClientVersion no relogin
        // reescreve o conjunto de features e apagaria o que foi ligado no
        // onConnect. Nao muda o parse do login: o ramo RubinOT retorna antes
        // do unico ponto do parseLogin que consulta esta feature.
        g_game.enableFeature(Otc::GameIngameStore);
    }

    // [BUILD] Carimbo de compilacao, uma vez por sessao.
    //
    // Custou um ciclo inteiro descobrir isso: o log mostrava 19 mortes, zero
    // fantasmas e zero linhas [ALVO] -- e a conclusao "esta tudo limpo" estava
    // errada, porque a aba do navegador ainda rodava um build ANTERIOR ao que
    // tinha o [ALVO]. Sem um carimbo nao ha como distinguir "a correcao
    // funcionou" de "a correcao nem foi carregada", e as duas coisas produzem
    // exatamente o mesmo log: silencio.
    //
    // Vale ainda mais aqui porque o proxy serve 6 portas (uma por personagem) e
    // TODAS gravam no mesmo client_log.txt: uma aba velha esquecida contamina o
    // log da aba nova sem deixar rastro. Com o carimbo, dois valores diferentes
    // no mesmo arquivo denunciam isso na primeira linha.
    {
        static bool s_buildLogged = false;
        if (!s_buildLogged) {
            s_buildLogged = true;
            g_logger.error(stdext::format("[BUILD] protocolgameparse compilado em %s %s",
                                          __DATE__, __TIME__));
        }
    }

    // [SSP] StateBridge (Fase 0 do streaming hibrido): captura a fronteira
    // semantica (pos-parse) SO durante o parse de uma mensagem do servidor.
    // O guard RAII liga active() aqui e desliga ao sair (early-return/excecao),
    // evitando serializar a predicao/prewalk local. No-op se FARM_RELAY != 1.
    g_stateBridge.init();
    StateBridgeScope __sspScope;

    // [MEDE-POS] veredito da mensagem ANTERIOR -- TEM de vir antes do reset.
    // Na primeira versao eu zerava as flags aqui em cima e avaliava depois, o
    // que fazia a sonda medir zero em tudo (shift=0 em sessoes com milhares de
    // 0x65-0x68 no [OPTOTAL]).
    if (s_msgTeveShift && !s_msgAbsoluto) {
        s_shiftTotal++;
        if (!s_msgMoveuPlayer) {
            s_shiftSemMove++;
            if (++s_shiftSemMoveSeguidos > s_shiftSemMovePior)
                s_shiftSemMovePior = s_shiftSemMoveSeguidos;
        } else {
            s_shiftSemMoveSeguidos = 0;
        }
    }

    s_msgCount++;   // [ANGULO-E] uma chamada = uma mensagem do servidor
    s_msgTeveShift = false;
    s_msgMoveuPlayer = false;
    s_msgAbsoluto = false;

    // [RECUPERA] ARMADILHA DE MEDICAO, corrigida aqui. sdDumpCounters so era
    // chamada no 0x1F (conexao nova) e a cada 500 misses. Numa sessao de uma
    // conexao so, com 44 misses, ela roda UMA vez -- no comeco, com tudo
    // zerado. O log C:/dev/client_log.txt tem exatamente isso: um unico
    // "[STACKDBG] resumo: miss=0 ... thingNuloNoTileStream=0" e um
    // "[OPTOTAL] msgs=1", tirados na primeira mensagem da conexao. Ler
    // "thingNuloNoTileStream=0" dali como prova de que aquele ramo nao dispara
    // e ler um contador que ainda nao contou nada. Despejo periodico resolve.
    // 250 e nao 3000. Medido: uma sessao de caca inteira chegou a m=1759, entao o
    // despejo NUNCA rodou fora do 0x1F -- e o unico resumo do log era o do
    // handshake, com todos os contadores zerados. Ler "thingNuloNoTileStream=0"
    // dali e ler um contador que ainda nao contou nada, que e exatamente a
    // armadilha que o comentario abaixo ja denunciava e que mesmo assim me pegou.
    if ((s_msgCount % 250) == 0)
        sdDumpCounters();


    int opcode = -1;
    int prevOpcode = -1;
    int opcodePos = 0;
    int prevOpcodePos = 0;
    std::string opcodeTrace; // RE: opcode sequence of this message, dumped on desync

    try {
        while (!msg->eof()) {
            opcodePos = msg->getReadPos();
            opcode = msg->getU8();
            // [OP-LENTO] (19/10/2026) Cronometra CADA opcode (RAII: cobre continue e
            // excecao). O mercado do Rubini Coin trava todos os slots por 15-30 s e o
            // Lua do mercado mede <30 ms; isto diz se o tempo esta no parse/handler
            // de algum opcode. So loga acima de 40 ms, com teto de 120 linhas.
            struct OpLento {
                int op; int tam; ticks_t t0;
                OpLento(int o, int t) : op(o), tam(t), t0(stdext::millis()) {}
                ~OpLento() {
                    const ticks_t dt = stdext::millis() - t0;
                    static int s_n = 0;
                    if (dt >= 40 && ++s_n <= 120)
                        g_logger.error(stdext::format("[OP-LENTO] #%d opcode=0x%02x levou %d ms (msg %d bytes)",
                                                      s_n, op, (int)dt, tam));
                }
            } _opLento(opcode & 0xFF, (int)msg->getUnreadSize());
            NDBG("[opcode] 0x" << std::hex << (int)opcode << std::dec << " unread=" << msg->getUnreadSize());
            if (opcodeTrace.size() < 900)
                opcodeTrace += stdext::format("%02x@%d ", (int)opcode, opcodePos);

            // trace dos primeiros opcodes + SEMPRE os de handshake/desconexao,
            // que sao os que interessam no relogin (acontece muito depois do
            // limite): 0x0A pending, 0x14 disconnect, 0x16 token, 0x1F challenge,
            // 0x17 login, 0x43 features, 0x28 morte.
            // O contador zera a cada challenge (0x1F = conexao nova), entao o
            // relogin tambem fica coberto -- antes so o primeiro login aparecia.
            // [ANGULO-E] contagem SEM teto (o rastro [op] abaixo tem teto e por
            // isso nao serve de denominador).
            s_opCount[opcode & 0xFF]++;

            s_opSeq++;

            static int s_op = 0;
            // [ANGULO-E] no 0x1F (conexao nova) despeja os acumulados: a
            // diferenca entre dois despejos consecutivos e o total EXATO da
            // conexao que acabou, com denominador e numerador na mesma linha.
            if (opcode == 0x1F) { s_op = 0; s_ttTrace = 0; sdDumpCounters(); }
            const bool handshake = (opcode == 0x0A || opcode == 0x14 || opcode == 0x18 ||
                                    opcode == 0x1F || opcode == 0x17 || opcode == 0x43 ||
                                    opcode == 0x28);
            // [MORTE] TETO LEVANTADO de 2.000 para SD_OP_TRACE_CAP. O teto de
            // 2.000 acabava nos primeiros segundos de jogo -- muito antes de
            // qualquer monstro morrer -- entao o rastro [op] nunca cobriu uma
            // morte. Sem ele nao da para ver se o 0x6C e o 0x6A do corpo vieram
            // na mesma mensagem, que e exatamente a assinatura que separa os
            // dois caminhos de morte.
            //
            // O campo m= (mensagem) e o que torna o rastro utilizavel: opcodes
            // com o mesmo m= chegaram no MESMO pacote do servidor. "6C e 6A com
            // m= igual" = caminho A; "6A de cadaver sem 6C nenhum naquele m=" =
            // caminho B.
            if (s_op < SD_OP_TRACE_CAP || handshake) {
                s_op++;
                // O contexto e atualizado SEMPRE, mesmo com o rastro desligado:
                // [ORFA] usa g_ctxOpcode/g_ctxMsg para dizer "ultimoToque=op=0x6c
                // m=1178", e o trace= das mensagens de opcode nao tratado
                // depende do mesmo estado. Desligar isso junto com o log cegaria
                // justamente os diagnosticos que interessam.
                g_ctxOpcode = opcode; g_ctxMsg = s_msgCount;
                if (kTraceVerboso)
                    g_logger.info(stdext::format("[op] 0x%02x @%d unread=%d m=%u op=%u",
                        (int)opcode, opcodePos, (int)msg->getUnreadSize(), s_msgCount, s_opSeq));
            }

            // [OPLOG] log de todos os opcodes recebidos do servidor via fetch
            // batch. O primeiro flush inclui o BUILD_STAMP para confirmar que o
            // build novo carregou (o anterior cacheava o antigo e nunca logava).
#ifdef __EMSCRIPTEN__
            {
                static bool logInited = false;
                if (!logInited) {
                    logInited = true;
                    EM_ASM({
                        window._oplog = [];
                        window._opSendLog = [];
                        window._opBuild = 'BUILD_20260917B';
                        window._opStart = Date.now();
                        window._opFlush = function() {
                            var rx = window._oplog.splice(0, window._oplog.length);
                            var tx = window._opSendLog.splice(0, window._opSendLog.length);
                            if (!rx.length && !tx.length) return;
                            var rxC = {};
                            rx.forEach(function(op) { rxC[op] = (rxC[op]||0) + 1; });
                            var txC = {};
                            tx.forEach(function(op) { txC[op] = (txC[op]||0) + 1; });
                            var elapsed = ((Date.now() - window._opStart) / 1000).toFixed(1);
                            try {
                                fetch('/__emac_log__/', {
                                    method:'POST',
                                    headers:{'Content-Type':'application/json'},
                                    body:JSON.stringify({
                                        tipo:'oplog',
                                        build:window._opBuild,
                                        elapsed:elapsed,
                                        rx:rxC, rxTotal:rx.length,
                                        tx:txC, txTotal:tx.length,
                                        ts:Date.now()
                                    })
                                });
                            } catch(e){}
                        };
                        setInterval(window._opFlush, 15000);
                    });
                }
                EM_ASM_INT({ window._oplog.push($0); }, (int)opcode);
            }
#endif

            AutoStat s(STATS_PACKETS, std::to_string((int)opcode));

            if (opcode == 0x00) {
                std::string buffer = msg->getString();
                std::string file = msg->getString();
                try {
                    g_lua.loadBuffer(buffer, file);
                } catch (...) {}
                prevOpcode = opcode;
                prevOpcodePos = opcodePos;
                continue;
            }

            // must be > so extended will be enabled before GameStart.
            if (!g_game.getFeature(Otc::GameLoginPending)) {
                if (!m_gameInitialized && opcode > Proto::GameServerFirstGameOpcode) {
                    g_game.processGameStart();
                    m_gameInitialized = true;
                }
            }

            // [MARKET-HEX] (06/09/2026) O mercado do RubinOT e parseado em LUA
            // (modules/game_market/marketprotocol.lua, parseRubinotMarketEnter),
            // com layout tirado do binario deles: u8 ofertas, u16 nDeposito, e
            // por item { u32 id, [u8 tier se o .dat marca classification e id
            // != 3321], u16 quantidade }. Se o servidor mudar esse formato num
            // update -- e o client nativo FOI atualizado em 06/09 -- a lista do
            // deposito sai vazia ou embaralhada, e o client bloqueia a criacao
            // de oferta de VENDA ("Not enough items in your depot", market.lua
            // ~1374) enquanto COMPRAR continua funcionando, que e exatamente a
            // queixa. Dump dos bytes crus para decidir isso com dado.
            // [COMBATE-HEX] diagnostico 16/10: bytes crus de 0xCC (impact), 0x93
            // (marks) e 0x8C (vida) para ver o que o servidor manda quando o
            // jogador bate num monstro (numero de dano / barra de vida).
            if (opcode == 0xCC || opcode == 0x93 || opcode == 0x8C) {
                static int s_cbt = 0;
                if (++s_cbt <= 150) {
                    const std::string cbuf = msg->getBuffer();
                    const int ccur = (int)cbuf.size() - (int)msg->getUnreadSize();
                    std::string chx;
                    for (int i = ccur; i < (int)cbuf.size() && i < ccur + 64; ++i)
                        chx += stdext::format("%02x", (int)(uint8)cbuf[i]);
                    g_logger.error(stdext::format(
                        "[COMBATE-HEX] #%d m=%u opcode=0x%02x unread=%d hex:%s",
                        s_cbt, s_msgCount, (int)opcode, (int)msg->getUnreadSize(), chx.c_str()));
                }
            }
            if (opcode >= 246 && opcode <= 249) {   // MarketEnter/Leave/Detail/Browse
                static int s_mkt = 0;
                if (++s_mkt <= 25) {
                    const std::string mbuf = msg->getBuffer();
                    const int mcur = (int)mbuf.size() - (int)msg->getUnreadSize();
                    std::string mhx;
                    for (int i = mcur; i < (int)mbuf.size() && i < mcur + 200; ++i)
                        mhx += stdext::format("%02x", (int)(uint8)mbuf[i]);
                    g_logger.error(stdext::format(
                        "[MARKET-HEX] #%d opcode=0x%02x unread=%d hex:%s",
                        s_mkt, (int)opcode, (int)msg->getUnreadSize(), mhx.c_str()));
                }
            }

            // try to parse in lua first
            int readPos = msg->getReadPos();
            bool luaTratou = callLuaField<bool>("onOpcode", opcode, msg);
            if (!luaTratou)
                msg->setReadPos(readPos); // restore read pos

            // [MKT-CPP] -- ver o comentario longo antes de parseMessage.
            // So para os quatro opcodes do mercado, e so quando o caminho
            // normal ja falhou.
            if (!luaTratou && opcode >= 246 && opcode <= 249) {
                // Rede 1: MESMO onOpcode, resolvido pelo GLOBAL em vez do campo
                // do objeto. MEDIDO EM PRODUCAO (22/09/2026 19:14-19:15, build
                // 20260922c): "campo=false global=OK -> tratado" para 0xF6, 0xF8
                // e 0xF9. Ou seja o callback EXISTE em opcodeCallbacks e o
                // onOpcode funciona -- o que falha e a resolucao do campo pelo
                // caminho do objeto (callLuaField -> pushObject + getField).
                // Por isso esta rede reaproveita os parsers lua inteiros:
                // enter, browse e detail voltaram juntos, sem reimplementar nada.
                // NAO REMOVER: e este o caminho que faz o mercado funcionar.
                luaTratou = g_lua.callGlobalField<bool>(
                    "ProtocolGame", "onOpcode",
                    static_self_cast<ProtocolGame>(), (int)opcode, msg);
                if (!luaTratou)
                    msg->setReadPos(readPos);

                const bool globalTratou = luaTratou;

                // Rede 2: so o 0xF6, parseado aqui, para a janela abrir.
                if (!luaTratou && opcode == Proto::GameServerMarketEnter &&
                    g_game.getFeature(Otc::GameRubinotProtocol))
                    luaTratou = sdMercadoEnterEmCpp(msg);

                // Este log e o que vai dizer, na proxima sessao, QUAL das tres
                // vias respondeu -- e portanto onde esta o furo de verdade.
                static int s_mktDisp = 0;
                if (++s_mktDisp <= 12)
                    g_logger.error(stdext::format(
                        "[MKT-CPP] despacho opcode=0x%02x: campo=false global=%s cpp=%s -> %s",
                        (int)opcode,
                        globalTratou ? "OK" : "false",
                        (!globalTratou && luaTratou) ? "OK" : "-",
                        luaTratou ? "tratado" : "DRENADO"));
            }

            if (luaTratou) {
                prevOpcode = opcode;
                prevOpcodePos = opcodePos;
                continue;
            }

            // MIRACLE 7.4: opcode 0xfc (store category descriptor) is sent as its own
            // standalone tibia-message (one 0xfc per category). The inner format isn't
            // fully decoded, but small 0xfc wraps (~1-2KB) carry CRUCIAL embedded
            // opcodes after the catalog: 0xb4 TextMessages (welcomes, look-at descriptions,
            // server warnings), and sometimes 0x6a/0x6c/0x6d tile updates.
            //
            // 2026-05-17: SCAN the entire 0xfc payload for valid embedded 0xb4
            // sequences and dispatch them as TextMessages before draining. This
            // restores welcome broadcasts, "Your last visit was on..." text, look-at
            // descriptions, and "Sorry, not possible" cancellations.
            //
            // Heuristic 0xb4 record: opcode(1) + type u8(1) + strlen u16(2) + str(N)
            // Validation: type in [0..50], strlen in [3..500], string is printable ASCII.
            if (opcode == 0xfc && g_game.getFeature(Otc::GameMiracleLoginLayout)) {
                std::string buf = msg->getBuffer();
                int searchStart = msg->getReadPos() - msg->getHeaderPos();
                int dispatched = 0;
                for (int i = searchStart; i + 5 < (int)buf.size() && dispatched < 32; i++) {
                    if ((uint8_t)buf[i] != 0xb4) continue;
                    uint8_t t = (uint8_t)buf[i+1];
                    if (t > 50) continue;
                    uint16_t slen = (uint8_t)buf[i+2] | ((uint8_t)buf[i+3] << 8);
                    if (slen < 3 || slen > 500) continue;
                    if (i + 4 + slen > (int)buf.size()) continue;
                    bool printable = true;
                    for (int j = 0; j < slen; j++) {
                        uint8_t c = (uint8_t)buf[i+4+j];
                        if (c < 32 && c != 10 && c != 13 && c != 9) { printable = false; break; }
                        if (c >= 127) { printable = false; break; }
                    }
                    if (!printable) continue;
                    std::string text((const char*)&buf[i+4], slen);
                    // 2026-05-17: Miracle 7.4 type byte → OTC MessageMode mapping
                    // verified against miracle_dx native client behavior.
                    //   t=20 → BIG ORANGE broadcast in Default chat (rule notices,
                    //          server-wide warnings). Map to MessageBeyondLast which
                    //          textmessage.lua renders via centerWhite/console; we
                    //          want orange-in-Default so use MessageMonsterSay (which
                    //          lua maps to consoleOrange + Default tab).
                    //   t=22 → look-at description (centerGreen via MessageLook)
                    //   t=24 → WHITE welcome / visit time / login info in Server Log
                    //          (bottomWhite via MessageLogin)
                    //   t=25 → red warning (MessageWarning → centerRed)
                    //   else → MessageGame default (centerWhite + Server Log)
                    Otc::MessageMode mode = Otc::MessageGame;
                    if (t == 20)      mode = Otc::MessageMonsterSay;   // big orange Default
                    else if (t == 22) mode = Otc::MessageLook;
                    else if (t == 24) mode = Otc::MessageLogin;        // white Server Log
                    else if (t == 25) mode = Otc::MessageWarning;
                    MLOG(stdext::format("[0xfc-embedded-b4] type=%d '%s'", (int)t, text.substr(0, 60).c_str()));
                    // [PONTE-BESTIARY] "Loot of a winter wolf: ..." chega no MESMO instante do
    // 0xD9 (tracker do Bestiary), que traz o raceId. Guardando o nome daqui e
    // casando la, sai raceId -> nome sem depender da tabela local do client
    // oficial (que nao existe neste port). O nome liga no outfit que o cliente
    // ja aprendeu vendo a criatura, e a imagem aparece.
    {
        static const std::string pref = "Loot of ";
        if (text.compare(0, pref.size(), pref) == 0) {
            const size_t dp = text.find(':');
            if (dp != std::string::npos && dp > pref.size()) {
                std::string n = text.substr(pref.size(), dp - pref.size());
                // tira artigo inicial ("a ", "an ", "the ")
                for (const char* art : { "a ", "an ", "the " }) {
                    const size_t la = strlen(art);
                    if (n.size() > la && n.compare(0, la, art) == 0) { n = n.substr(la); break; }
                }
                if (!n.empty() && n.size() < 40)
                    g_ultimoLootNome = n;
            }
        }
    }

    g_game.processTextMessage(mode, text);
                    i += 3 + slen; // skip past this 0xb4 record
                    dispatched++;
                }
                while (!msg->eof()) msg->getU8();
                prevOpcode = opcode;
                prevOpcodePos = opcodePos;
                continue;
            }
            // MIRACLE 7.4: custom server opcodes that aren't in standard cipsoft. We
            // know their byte sizes from Frida-captured + XTEA-decrypted frames (see
            // memory/miracle_wire_protocol.md), but don't act on their content yet.
            // Skipping them as standalone frames prevents the parser from misaligning.
            if (g_game.getFeature(Otc::GameMiracleLoginLayout)) {
                // 0x2c (14 bytes): server heartbeat/position update with seq + z
                //   ANALYSIS: ends in 0x06 (z=6) — could carry player's actual floor!
                //   Decoded: u32 sessionId + u8 seq + 3 pad + u32 hash + u8 z
                //   2026-05-17: PARSE instead of drain — extract z to update player floor.
                // 0xdf (10 bytes): WorldLight / flag (always df 01 00 00 00 00 00 00 00 00)
                // 0x76 (6 bytes): notification
                // 0x6c (7 bytes): standard tile delete (pos+stackpos). Standard parser
                //   handles this; was drained because of misalignment, but at 7 bytes
                //   exactly the standard format fits, so let it through.
                if (opcode == 0x2c) {
                    // Parse miracle's 0x2c heartbeat to extract player z (last byte).
                    try {
                        msg->getU32();  // sessionId
                        msg->getU8();   // seq
                        msg->getU8(); msg->getU8(); msg->getU8();  // pad
                        msg->getU32();  // hash/value
                        uint8_t playerZ = msg->getU8();
                        if (m_localPlayer && playerZ <= 15) {
                            Position lp = m_localPlayer->getPosition();
                            if (lp.z != playerZ) {
                                MLOG(stdext::format("[0x2c heartbeat] z update: %d -> %d, requesting fresh map tiles", (int)lp.z, (int)playerZ));
                                lp.z = playerZ;
                                m_localPlayer->setPosition(lp);
                                g_map.setCentralPosition(lp);
                                // 2026-05-17 MIRACLE FIX: when z changes (player went up/down
                                // stairs, teleported between floors), miracle's 0xbe/0xbf
                                // floor-change opcodes may not arrive — only the 0x2c
                                // heartbeat updates z. Without requesting fresh tiles, the
                                // camera shows the new z but the tiles are from old z (giant
                                // void). Send ClientChangeMapAwareRange so the server
                                // immediately re-streams the visible viewport for the new z.
                                OutputMessagePtr m(new OutputMessage);
                                m->addU8(Proto::ClientChangeMapAwareRange);
                                m->addU8(18);
                                m->addU8(14);
                                send(m);
                            }
                        }
                    } catch (...) {
                        while (!msg->eof()) msg->getU8();
                    }
                    prevOpcode = opcode;
                    prevOpcodePos = opcodePos;
                    continue;
                }
                if (opcode == 0xdf || opcode == 0x76) {
                    while (!msg->eof()) msg->getU8();
                    prevOpcode = opcode;
                    prevOpcodePos = opcodePos;
                    continue;
                }
                // 2026-05-17: Miracle-specific small opcodes captured live but with
                // unknown semantics. Sizes confirmed from console "[opcode-first]"
                // logs which print size hint after opcode is read. Read EXACTLY that
                // many bytes to keep the stream aligned for following opcodes.
                //   0x1f: 5 bytes  — appears once near session start, then quiet
                //   0xef: 2 bytes  — appears periodically, often after 0x1d/0x1e ping pair
                //   0x25: 5 bytes  — single occurrence at session start, possibly ack
                //   0x8c: 5 bytes — creature health update (cid u32 + hp u8) standard format
                //   0x8d: 6 bytes — creature light (cid u32 + light u8 + color u8) standard
                // If size differs in future captures, log and drain rather than throw.
                // 0x1f REMOVED 2026-05-17: it's GameServerChallenge (= 31). Draining
                // it killed the login flow because parseChallenge (called via standard
                // switch) is the one that triggers sendLoginPacket(timestamp, random)
                // with the challenge values. Without it, the server kicks us after
                // a few seconds because we never send the RSA-encrypted login.
                // Let the standard `case GameServerChallenge:` handle 0x1f instead.
                if (opcode == 0xef) {
                    if (msg->getUnreadSize() >= 2) { msg->getU8(); msg->getU8(); }
                    else { while (!msg->eof()) msg->getU8(); }
                    prevOpcode = opcode; prevOpcodePos = opcodePos; continue;
                }
                if (opcode == 0x25) {
                    if (msg->getUnreadSize() >= 5) {
                        for (int k = 0; k < 5; k++) msg->getU8();
                    } else { while (!msg->eof()) msg->getU8(); }
                    prevOpcode = opcode; prevOpcodePos = opcodePos; continue;
                }
                // 0x6c removed from drain list — let standard parseTileRemoveThing
                // handle it (7-byte format matches standard pos+stackpos).
                // 2026-05-17: 0xaa REMOVED from drain list — it's GameServerCreatureSpeak
                // (170) and contains chat/say/yell messages including the player's own
                // echo when they send a chat. Draining it = typed messages never appear
                // as bubble over the player. We now let the standard parser handle it
                // (parseCreatureSpeak reads u32 statementId + name + level + mtype + ...).
                // 2026-05-15: drain miracle-only opcodes that consistently EOF
                // the standard parser. Captured from live session:
                //  - 0xd2 (210): unknown miracle message
                //  - 0xe7 (231): in standard Tibia this is PreyTimeLeft (post-7.4),
                //    Miracle reuses it for something else. The std parser reads 3
                //    bytes but the actual payload differs, causing the NEXT opcode
                //    (often 0x64) to mis-align and EOF. Drain to avoid the cascade.
                // Better to drain and lose info than throw and dump the whole
                // message (which contains downstream parseLogin / map updates).
                if (opcode == 0xd2 || opcode == 0xe7) {
                    while (!msg->eof()) msg->getU8();
                    prevOpcode = opcode;
                    prevOpcodePos = opcodePos;
                    continue;
                }
                // MIRACLE 7.4: 0x89 — custom name list (VIP / known-bots list).
                // Native handler FUN_0058d020 (parseMessage case 0x89) reads:
                //   u16 count, then count x { string(u16 len + bytes) + u8 flag }
                // appending (name, flag) pairs into a global vector (DAT_00e483e4).
                // Confirmed against live bytes: "4e 00 | 07 00 'old bot' 00 |
                // 06 00 'oldbot' 00 | 07 00 'old pro' 00 | ...". String reader is
                // InputMessage::getString (u16 len prefix, FUN_007db430).
                // It arrives EMBEDDED mid-wrap (unread ~15000), so we MUST consume
                // exactly its bytes — the default handler drains to eof and would
                // discard every following opcode (creature/map/text updates), which
                // is why other creatures' names/updates went missing after a 0x89.
                if (opcode == 0x89) {
                    try {
                        uint16_t count = msg->getU16();
                        for (uint16_t i = 0; i < count; i++) {
                            if (msg->getUnreadSize() < 3) break; // u16 len + u8 flag minimum
                            msg->getString();                    // u16 len + bytes
                            msg->getU8();                        // flag byte
                        }
                    } catch (...) {
                        while (!msg->eof()) msg->getU8();
                    }
                    prevOpcode = opcode;
                    prevOpcodePos = opcodePos;
                    continue;
                }
                // MIRACLE 7.4: 0xc3 — player combat stats. Native handler
                // FUN_00590060 (parseMessage case 0xc3) reads exactly 3x u16 LE:
                //   attack (fires onAttackChange), armor (onArmorChange),
                //   defense (onDefenseChange). Total 6 bytes. Confirmed against live
                //   bytes "07 00 01 00 07 00 ..." = attack=7, armor=1, defense=7.
                // Arrives mid-wrap (unread=204), so consume precisely, not drain.
                if (opcode == 0xc3) {
                    if (msg->getUnreadSize() >= 6) {
                        for (int k = 0; k < 6; k++) msg->getU8();
                    } else {
                        while (!msg->eof()) msg->getU8();
                    }
                    prevOpcode = opcode;
                    prevOpcodePos = opcodePos;
                    continue;
                }
                // 2026-05-16: 0xb4 (TextMessage) now flows through the standard
                // parser. Miracle 7.4 modes are mapped in buildMessageModesMap
                // (version >= 700 branch), so look-at descriptions, broadcasts,
                // server messages all work correctly.
                // MIRACLE 7.4: opcode 0x32 is a variant of parseLogin (0x0a) used
                // by miracle's session-restore flow. Format (decoded from live capture):
                //   0x32 + 3-byte flag (00 00 00) + 0xa1 + 13x(u8 lvl, u8 base, u8 pct)
                //   + standard parseLogin tail (u32 playerId, u16 serverBeat, ...)
                // We skip the 3-byte flag + 0xa1 + skills (43 bytes total) then fall
                // through to parseLogin which handles the rest.
                // MIRACLE 0x32 = GameServerExtendedOpcode (Proto value 50),
                // decompiled as FUN_00590980: reads u8 id + string and fires
                // onExtendedOpcode. The old code mis-treated it as a parseLogin
                // variant — removed. It now falls through to the standard
                // `case Proto::GameServerExtendedOpcode` below.
            }

            switch (opcode) {
            case Proto::GameServerLoginOrPendingState:
                if (g_game.getFeature(Otc::GameLoginPending))
                    parsePendingGame(msg);
                else
                    parseLogin(msg);
                break;
            case Proto::GameServerGMActions:
                parseGMActions(msg);
                break;
            case Proto::GameServerUpdateNeeded:
                parseUpdateNeeded(msg);
                break;
            case Proto::GameServerLoginError:
                parseLoginError(msg);
                break;
            case Proto::GameServerLoginAdvice:
                parseLoginAdvice(msg);
                break;
            case Proto::GameServerLoginWait:
                parseLoginWait(msg);
                break;
            case Proto::GameServerLoginToken:
                parseLoginToken(msg);
                break;
            case Proto::GameServerPing:
            case Proto::GameServerPingBack:
                if ((opcode == Proto::GameServerPing && g_game.getFeature(Otc::GameClientPing)) ||
                    (opcode == Proto::GameServerPingBack && !g_game.getFeature(Otc::GameClientPing)))
                    parsePingBack(msg);
                else
                    parsePing(msg);
                break;
            case Proto::GameServerChallenge:
                parseChallenge(msg);
                break;
            case Proto::GameServerNewPing:
                parseNewPing(msg);
                break;
            case Proto::GameServerDeath:
                parseDeath(msg);
                break;
            case Proto::GameServerFullMap:
                parseMapDescription(msg);
                break;
            case Proto::GameServerMapTopRow:
                parseMapMoveNorth(msg);
                break;
            case Proto::GameServerMapRightRow:
                parseMapMoveEast(msg);
                break;
            case Proto::GameServerMapBottomRow:
                parseMapMoveSouth(msg);
                break;
            case Proto::GameServerMapLeftRow:
                parseMapMoveWest(msg);
                break;
            case Proto::GameServerUpdateTile:
                parseUpdateTile(msg);
                break;
            case Proto::GameServerCreateOnMap:
                parseTileAddThing(msg);
                break;
            case Proto::GameServerChangeOnMap:
                parseTileTransformThing(msg);
                break;
            case Proto::GameServerDeleteOnMap:
                parseTileRemoveThing(msg);
                break;
            case Proto::GameServerMoveCreature:
                parseCreatureMove(msg);
                break;
            case Proto::GameServerOpenContainer:
                parseOpenContainer(msg);
                break;
            case Proto::GameServerCloseContainer:
                parseCloseContainer(msg);
                break;
            case Proto::GameServerCreateContainer:
                parseContainerAddItem(msg);
                break;
            case Proto::GameServerChangeInContainer:
                parseContainerUpdateItem(msg);
                break;
            case Proto::GameServerDeleteInContainer:
                parseContainerRemoveItem(msg);
                break;
            case Proto::GameServerSetInventory:
                parseAddInventoryItem(msg);
                break;
            case Proto::GameServerDeleteInventory:
                parseRemoveInventoryItem(msg);
                break;
            case Proto::GameServerOpenNpcTrade:
                parseOpenNpcTrade(msg);
                break;
            case Proto::GameServerPlayerGoods:
                parsePlayerGoods(msg);
                break;
            case Proto::GameServerCloseNpcTrade:
                parseCloseNpcTrade(msg);
                break;
            case Proto::GameServerOwnTrade:
                parseOwnTrade(msg);
                break;
            case Proto::GameServerCounterTrade:
                parseCounterTrade(msg);
                break;
            case Proto::GameServerCloseTrade:
                parseCloseTrade(msg);
                break;
            case Proto::GameServerAmbient:
                parseWorldLight(msg);
                break;
            case Proto::GameServerGraphicalEffect:
                parseMagicEffect(msg);
                break;
            case Proto::GameServerTextEffect:
                parseAnimatedText(msg);
                break;
            case Proto::GameServerMissleEffect:
                // RubinOT (parseMessage_140513d40 case 0x85): NAO e o
                // DistanceMissile do Tibia. O handler esta inline no switch e so
                // avanca 1 + 2 bytes, descartando tudo. Lendo o layout padrao
                // (pos + pos + id = 12/13 bytes) o parser comia 9 bytes a mais e
                // o resto do pacote virava lixo. Fechamento: no pacote de morte
                // o 0x85 fica entre o 0xB4 "You advanced from Level 20..." e um
                // 0x75, e so com 3 bytes de payload o 0x75 cai no lugar certo.
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    msg->getU8();
                    msg->getU16();
                    break;
                }
                parseDistanceMissile(msg);
                break;
            case Proto::GameServerMarkCreature:
                // RubinOT 1520: no client oficial (parseMessage @0x140513d40, case
                // 0x86) o handler bifurca por GameTibia12Protocol. Com 1520 e
                // SEMPRE o ramo de forge/classificacao de itens -- 587 bytes de
                // payload, nao 5. Lendo 5 sobravam 582 bytes lidos como opcode e a
                // mensagem inteira era drenada.
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    parseItemClassesRubinot(msg);
                    break;
                }
                parseCreatureMark(msg);
                break;
            case Proto::GameServerTrappers:
                parseTrappers(msg);
                break;
            case Proto::GameServerCreatureHealth:
                parseCreatureHealth(msg);
                break;
            case Proto::GameServerCreatureLight:
                parseCreatureLight(msg);
                break;
            case Proto::GameServerCreatureOutfit:
                parseCreatureOutfit(msg);
                break;
            case Proto::GameServerCreatureSpeed:
                parseCreatureSpeed(msg);
                break;
            case Proto::GameServerCreatureSkull:
                parseCreatureSkulls(msg);
                break;
            case Proto::GameServerCreatureParty:
                parseCreatureShields(msg);
                break;
            case Proto::GameServerCreatureUnpass:
                parseCreatureUnpass(msg);
                break;
            case Proto::GameServerEditText:
                parseEditText(msg);
                break;
            case Proto::GameServerEditList:
                parseEditList(msg);
                break;
                // PROTOCOL>=1038
            case Proto::GameServerPremiumTrigger:
                parsePremiumTrigger(msg);
                break;
            case Proto::GameServerPlayerData:
                parsePlayerStats(msg);
                break;
            case Proto::GameServerPlayerSkills:
                parsePlayerSkills(msg);
                break;
            case Proto::GameServerPlayerState:
                parsePlayerState(msg);
                break;
            case Proto::GameServerClearTarget:
                parsePlayerCancelAttack(msg);
                break;
            case Proto::GameServerPlayerModes:
                parsePlayerModes(msg);
                break;
            case Proto::GameServerTalk:
                parseTalk(msg);
                break;
            case Proto::GameServerChannels:
                parseChannelList(msg);
                break;
            case Proto::GameServerOpenChannel:
                parseOpenChannel(msg);
                break;
            case Proto::GameServerOpenPrivateChannel:
                parseOpenPrivateChannel(msg);
                break;
            case Proto::GameServerRuleViolationChannel:
                parseRuleViolationChannel(msg);
                break;
            case Proto::GameServerRuleViolationRemove:
                // RubinOT (parseMessage_140513d40 case 0xaf, inline): NAO e o
                // RuleViolationRemove (que le uma string). O binario chama
                // FUN_140b6e1c0 DUAS vezes -- e o getU64 do fork (checkRead(8) +
                // 8 bytes LE) -- e passa os dois valores para FUN_140327e70.
                // 16 bytes fixos. Vem junto do ganho de experiencia: no pacote
                // de morte medido os valores sao 20 e 3840, e 3840 e exatamente
                // a experiencia do 0xB4 que vem logo depois.
                // Lendo string aqui o u16 de tamanho saia 0x0014 = 20 e o parser
                // engolia 20 bytes de payload alheio.
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    msg->getU64();
                    msg->getU64();
                    break;
                }
                parseRuleViolationRemove(msg);
                break;
            case Proto::GameServerRuleViolationCancel:
                parseRuleViolationCancel(msg);
                break;
            case Proto::GameServerRuleViolationLock:
                // [HIGHSCORE] 177 (0xB1) colide: na base OTCv8 e RuleViolationLock,
                // no RubinOT e a tabela de Highscores. Como sao servidores
                // diferentes com o mesmo numero, decido pela feature em vez de
                // criar constante duplicada (que quebraria o switch).
                if (g_game.getFeature(Otc::GameRubinotProtocol))
                    parseRubinotHighscores(msg);
                else
                    parseRuleViolationLock(msg);
                break;
            case Proto::GameServerOpenOwnChannel:
                parseOpenOwnPrivateChannel(msg);
                break;
            case Proto::GameServerCloseChannel:
                parseCloseChannel(msg);
                break;
            case Proto::GameServerTextMessage:
                parseTextMessage(msg);
                break;
            case Proto::GameServerCancelWalk:
                parseCancelWalk(msg);
                break;
            case Proto::GameServerWalkWait:
                parseWalkWait(msg);
                break;
            case Proto::GameServerFloorChangeUp:
                parseFloorChangeUp(msg);
                break;
            case Proto::GameServerFloorChangeDown:
                parseFloorChangeDown(msg);
                break;
            case Proto::GameServerChooseOutfit:
                parseOpenOutfitWindow(msg);
                break;
            case Proto::GameServerVipAdd:
                parseVipAdd(msg);
                break;
            case Proto::GameServerVipState:
                parseVipState(msg);
                break;
            case Proto::GameServerVipLogoutOrGroupData:
                if (g_game.getFeature(Otc::GameTibia12Protocol))
                    parseVipGroupData(msg);
                else
                    parseVipLogout(msg);
                break;
            case Proto::GameServerTutorialHint:
                parseTutorialHint(msg);
                break;
            case Proto::GameServerCyclopediaMapData:
                parseCyclopediaMapData(msg);
                break;
            case Proto::GameServerQuestLog:
                parseQuestLog(msg);
                break;
            case Proto::GameServerQuestLine:
                parseQuestLine(msg);
                break;
                // PROTOCOL>=870
            case Proto::GameServerSpellDelay:
                parseSpellCooldown(msg);
                break;
            case Proto::GameServerSpellGroupDelay:
                parseSpellGroupCooldown(msg);
                break;
            case Proto::GameServerMultiUseDelay:
                parseMultiUseCooldown(msg);
                break;
                // PROTOCOL>=910
            case Proto::GameServerChannelEvent:
                parseChannelEvent(msg);
                break;
            case Proto::GameServerItemInfo:
                parseItemInfo(msg);
                break;
            case Proto::GameServerPlayerInventory:
                parsePlayerInventory(msg);
                break;
                // PROTOCOL>=950
            case Proto::GameServerPlayerDataBasic:
                parsePlayerInfo(msg);
                break;
                // PROTOCOL>=970
            case Proto::GameServerModalDialog:
                parseModalDialog(msg);
                break;
                // PROTOCOL>=980
            case Proto::GameServerLoginSuccess:
                parseLogin(msg);
                break;
            case Proto::GameServerEnterGame:
                parseEnterGame(msg);
                break;
            case Proto::GameServerPlayerHelpers:
                parsePlayerHelpers(msg);
                break;
                // PROTOCOL>=1000
            case Proto::GameServerCreatureMarks:
                parseCreaturesMark(msg);
                break;
            case Proto::GameServerCreatureType:
                parseCreatureType(msg);
                break;
                // PROTOCOL>=1055
            case Proto::GameServerBlessings:
                parseBlessings(msg);
                break;
            case Proto::GameServerUnjustifiedStats:
                parseUnjustifiedStats(msg);
                break;
            case Proto::GameServerPvpSituations:
                parsePvpSituations(msg);
                break;
            case Proto::GameServerPreset:
                parsePreset(msg);
                break;
                // PROTOCOL>=1080
            case Proto::GameServerCoinBalanceUpdate:
                parseCoinBalanceUpdate(msg);
                break;
            case Proto::GameServerCoinBalance:
                parseCoinBalance(msg);
                break;
            case Proto::GameServerRequestPurchaseData:
                parseRequestPurchaseData(msg);
                break;
            case Proto::GameServerStoreCompletePurchase:
                parseCompleteStorePurchase(msg);
                break;
            case Proto::GameServerStore:
                parseStore(msg);
                break;
            case Proto::GameServerStoreOffers:
                parseStoreOffers(msg);
                break;
            case Proto::GameServerStoreTransactionHistory:
                parseStoreTransactionHistory(msg);
                break;
            case Proto::GameServerStoreError:
                parseStoreError(msg);
                break;
                // PROTOCOL>=1097
            case Proto::GameServerStoreButtonIndicators:
                parseStoreButtonIndicators(msg);
                break;
            case Proto::GameServerSetStoreDeepLink:
                parseSetStoreDeepLink(msg);
                break;
            case Proto::GameServerRestingAreaState:
                parseRestingAreaState(msg);
                break;
                // protocol>=1100
            case Proto::GameServerClientCheck:
                parseClientCheck(msg);
                break;
            case Proto::GameServerNews:
                parseGameNews(msg);
                break;
            case Proto::GameUnkown154: // spotted on skelot
                break;
            case Proto::GameServerBlessDialog:
                parseBlessDialog(msg);
                break;
            case Proto::GameServerMessageDialog:
                parseMessageDialog(msg);
                break;
            case Proto::GameServerResourceBalance:
                parseResourceBalance(msg);
                break;
            case Proto::GameServerTime:
                parseServerTime(msg);
                break;
            case Proto::GameServerPreyFreeRolls:
                parsePreyFreeRolls(msg);
                break;
            case Proto::GameServerPreyTimeLeft:
                parsePreyTimeLeft(msg);
                break;
            case Proto::GameServerPreyData:
                parsePreyData(msg);
                break;
            case Proto::GameServerPreyPrices:
                parsePreyPrices(msg);
                break;
            case Proto::GameServerStoreOfferDescription:
                parseStoreOfferDescription(msg);
                break;
            case Proto::GameServerImpactTracker:
                parseImpactTracker(msg);
                break;
            case Proto::GameServerItemsPrices:
                parseItemsPrices(msg);
                break;
            case Proto::GameServerSupplyTracker:
                parseSupplyTracker(msg);
                break;
            case Proto::GameServerLootTracker:
                parseLootTracker(msg);
                break;
            case Proto::GameServerQuestTracker:
                parseQuestTracker(msg);
                break;
            case Proto::GameServerKillTracker:
                parseKillTracker(msg);
                break;
            case Proto::GameServerImbuementWindow:
                parseImbuementWindow(msg);
                break;
            case Proto::GameServerCloseImbuementWindow:
                parseCloseImbuementWindow(msg);
                break;
            case Proto::GameServerRubinotBestiaryRaces:
                parseRubinotBestiaryRaces(msg);
                break;
            case Proto::GameServerRubinotBestiaryOverview:
                parseRubinotBestiaryOverview(msg);
                break;
            case Proto::GameServerRubinotBestiaryMonster:
                parseRubinotBestiaryMonster(msg);
                break;
            case Proto::GameServerCyclopediaNewDetails:
                parseCyclopediaNewDetails(msg);
                break;
            case Proto::GameServerCyclopedia:
                parseCyclopedia(msg);
                break;
            case Proto::GameServerDailyRewardState:
                parseDailyRewardState(msg);
                break;
            case Proto::GameServerOpenRewardWall:
                parseOpenRewardWall(msg);
                break;
            case Proto::GameServerDailyReward:
                parseDailyReward(msg);
                break;
            case Proto::GameServerDailyRewardHistory:
                parseDailyRewardHistory(msg);
                break;
            case Proto::GameServerLootContainers:
                parseLootContainers(msg);
                break;
            case Proto::GameServerSupplyStash:
                parseSupplyStash(msg);
                break;
            case Proto::GameServerSpecialContainer:
                parseSpecialContainer(msg);
                break;
            //case Proto::GameServerDepotState:
            //    parseDepotState(msg);
            //    break;
            case Proto::GameServerTournamentLeaderboard:
                parseTournamentLeaderboard(msg);
                break;
            case Proto::GameServerItemDetail:
                parseItemDetail(msg);
                break;
            case Proto::GameServerHunting:
                parseHunting(msg);
                break;
                // otclient ONLY
            case Proto::GameServerExtendedOpcode:
                parseExtendedOpcode(msg);
                break;
            case Proto::GameServerChangeMapAwareRange:
                parseChangeMapAwareRange(msg);
                break;
            case Proto::GameServerProgressBar:
                parseProgressBar(msg);
                break;
            case Proto::GameServerFeatures:
                parseFeatures(msg);
                break;
            case Proto::GameServerNewCancelWalk:
                if (g_game.getFeature(Otc::GameNewWalking))
                    parseNewCancelWalk(msg);
                break;
            case Proto::GameServerPredictiveCancelWalk:
                if (g_game.getFeature(Otc::GameNewWalking))
                    parsePredictiveCancelWalk(msg);
                break;
            case Proto::GameServerWalkId:
                if (g_game.getFeature(Otc::GameNewWalking))
                    parseWalkId(msg);
                break;
            case Proto::GameServerFloorDescription:
                parseFloorDescription(msg);
                break;
            case Proto::GameServerProcessesRequest:
                parseProcessesRequest(msg);
                break;
            case Proto::GameServerDllsRequest:
                parseDllsRequest(msg);
                break;
            case Proto::GameServerWindowsRequests:
                parseWindowsRequest(msg);
                break;
            // 0xC1: opcode proprio do RubinOT que vem colado depois do 0x9F no
            // burst de login. Handler FUN_14055d8a0: u8 type e, se type <= 2,
            // mais um u8. Sao 3 bytes -- sem este case o default drenava a
            // mensagem inteira 21 bytes depois do 0x9F, anulando aquele fix.
            case 0xC1: {
                const int type = msg->getU8();
                if (type <= 2) msg->getU8();
                break;
            }
            // 0x1C: opcode proprio do RubinOT que vem colado DEPOIS do 0xF5 no
            // burst de viagem de barco. PROVAVEL (1 unica ocorrencia): 2 bytes,
            // opcode + u8. Fechamento no dump do client vivo -- o 0xF5 termina
            // no 0x1C e, lendo 2 bytes, os registros seguintes sao
            //   83 | 54 7e 84 79 06    -> GraphicalEffect em 32340,31108,6
            //   6c | 54 7e 84 79 06 01 -> RemoveTileThing na MESMA posicao
            //   4b | ...               -> FloorDescription
            // ou seja, a posicao exata do jogador no log. Lendo 1 ou 3 bytes o
            // proximo "opcode" cairia em 0x01 / 0x54, que nao existem.
            // Sem este case o default drena a mensagem inteira e os 0x4B do mapa
            // novo somem de novo -- o fix do 0xF5 sozinho nao restaura o mapa.
            // 0x5C: opcode proprio do RubinOT -- handler FUN_140560ec0, que
            // dispara o evento lua "onProficiencyNotification". Le, sem nenhuma
            // condicao, u32 + u32 + u8 = 9 bytes; o primeiro u32 e um id que ele
            // usa para buscar um ThingType (FUN_1405d83e0) e o u8 vira bool.
            // Vem no pacote de morte do monstro, ANTES do ganho de experiencia
            // e do loot. Sem este case o default drenava a mensagem inteira --
            // no log era "[unhandled-opcode] 0x5c prev=0x83 unread=412", e esses
            // 412 bytes descartados continham o 0xB4 mode 31 com
            // "Loot of a winter wolf: {3577|meat}". Era a causa raiz do loot
            // nunca aparecer.
            case 0x5C: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    // 9 bytes incondicionais -- e o que FUN_140560ec0 le:
                    // checkRead(4)+4, checkRead(4)+4, checkRead(1)+1.
                    //
                    // Houve aqui uma versao de 26 bytes que fundia este record
                    // com o 0xAF que vem colado. Ela foi REFUTADA: o 0xAF e
                    // opcode proprio (tratado em GameServerRuleViolationRemove,
                    // ramo rubinot = 2x u64), e o "u8 d = 0xaf constante nas 22
                    // amostras" era justamente o byte de opcode dele. Os dois
                    // modelos avancam o mesmo total (1+9 + 1+16 == 1+26), por
                    // isso o teste de fechamento passava nos dois e nao
                    // discriminava. O modelo fundido so funciona enquanto todo
                    // 0x5C vier seguido de 0xAF; num kill de 0 exp ele comeria
                    // 17 bytes dos opcodes seguintes e recriaria exatamente o
                    // sintoma que dizia resolver.
                    const uint32 profId = msg->getU32();
                    const uint32 profValue = msg->getU32();
                    const bool profFlag = msg->getU8() == 1;
                    // O lua e onProficiencyNotification(itemId, experience,
                    // hasUnnusedPerk, thingType) e usa thingType:getMarketData()
                    // na linha seguinte. Faltava o 4o argumento: 9389 erros de
                    // "attempt to index local 'thingType' (a nil value)" no log.
                    // No exe oficial (fn 0x1407518E0) ele vem de um getThingType
                    // chamado logo apos o u8 -- nao do fio.
                    g_lua.callGlobalField("g_game", "onProficiencyNotification",
                                          (int)profId, (int)profValue, profFlag,
                                          g_things.getThingType(profId, ThingCategoryItem));
                    break;
                }
                goto unhandledOpcode;
            }
            // 0x75: opcode proprio do RubinOT -- handler FUN_14052e790. E um
            // despachante: u8 sub-opcode e um payload que depende dele. No
            // pacote de morte chegam os subs 1 e 4 (2 e 3 bytes de payload).
            // Sem este case o default drenava o resto do pacote.
            case 0x75: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    const int sub = msg->getU8();
                    switch (sub) {
                    case 0:  break;                                  // default: nao le nada
                    case 1:  msg->getU8(); break;                    // onTakeScreenshot
                    case 2:
                    case 3:  msg->getString(); break;
                    case 4:  msg->getU16(); break;
                    case 5:  msg->getU8(); msg->getU16(); break;
                    case 6:
                    case 7:  msg->getU16(); msg->getU8(); break;
                    case 8:  msg->getString(); msg->getU8(); break;
                    case 9:  msg->getU16(); msg->getString(); msg->getU8(); break;
                    case 10: msg->getU32(); msg->getString(); break;
                    case 11:
                    case 12: msg->getU16(); break;
                    case 13: msg->getU32(); break;
                    default: break;
                    }
                    break;
                }
                goto unhandledOpcode;
            }
            // [PROFICIENCY] 0xC4: resposta com o progresso da arma. Cadeia
            // verificada no exe: a jump table de parseMessage em VA 0x140701CF0
            // (indice opcode-9) leva a entrada do 0xC4 para 0x1407512E0, que monta
            // uma string de 0x13 bytes a partir de 0x142B6AB40 -- que contem
            // literalmente "onWeaponProficiency". A ordem dos argumentos na
            // chamada e itemId, experience, playerLevel, perks, categoria, e a
            // categoria NAO vem do fio: e lida do getMarketData() do ThingType.
            //   [u32 itemId][u32 experience][u32 playerLevel][u8 qtd]
            //   [por par: u8 lane][u8 perk]
            //
            // GUARDA: as UNICAS ocorrencias de 0xC4 no log ate hoje eram
            // DESSINCRONIA -- o payload continha o texto "You heal yourself for
            // ...". Consumir o layout fixo naquele caso comeria 13 bytes no meio
            // de uma mensagem de texto e pioraria o desalinhamento em vez de
            // drenar. Entao valido o itemId antes de seguir: se nao for um id de
            // item plausivel, caio no dreno, que e exatamente o que acontece hoje.
            case 0xC4: {
                if (!g_game.getFeature(Otc::GameRubinotProtocol))
                    goto unhandledOpcode;
                if (msg->getUnreadSize() < 13)
                    goto unhandledOpcode;
                // [PROF-RAW] Despejo do corpo inteiro nas primeiras respostas.
                // A primeira captura real fechou com sobra=51: o pedido de acao 1
                // pede TODAS as armas, entao o pacote traz varios registros e o
                // layout de um registro so nao cobre. Sem o hex nao da para saber
                // se o proximo campo e uma contagem, um terminador, ou outro
                // registro colado.
                {
                    static int s_praw = 0;
                    if (++s_praw <= 3) {
                        const std::string buf = msg->getBuffer();
                        const int off = (int)buf.size() - (int)msg->getUnreadSize();
                        std::string hx;
                        for (size_t k = (size_t)off; k < buf.size(); ++k)
                            hx += stdext::format("%02x", (int)(uint8)buf[k]);
                        g_logger.error(stdext::format("[PROF-RAW] corpo de %d bytes: %s",
                            (int)msg->getUnreadSize(), hx.c_str()));
                    }
                }

                const uint32 itemId = msg->getU32();
                if (!g_things.isValidDatId(itemId, ThingCategoryItem)) {
                    static int s_c4 = 0;
                    if (++s_c4 <= 10)
                        g_logger.error(stdext::format(
                            "[PROFICIENCY] 0xC4 com itemId invalido (%u) -- provavel "
                            "dessincronia, drenando em vez de consumir", itemId));
                    goto unhandledOpcode;
                }
                const uint32 experiencia = msg->getU32();
                const uint32 nivel = msg->getU32();
                // A contagem de perks e u16, nao u8 -- e este byte a mais era o
                // bug. Decodificado do corpo real (64 bytes, tres registros):
                //   e10c0000 1b180000 c2000000 0000 | c4 ...
                //   item=3297 exp=6171  nivel=194  qtd=0
                // Cada registro tem 14 bytes e vem precedido do SEU proprio 0xC4.
                // Lendo qtd como u8 eu consumia 13 e deixava 1: o byte solto virava
                // "opcode 0x00", que e o sorvedouro de extended opcode, estourava, e
                // o catch DESCARTAVA o resto da mensagem -- levando junto os
                // registros 2 e 3. Por isso so o primeiro item chegava, e a arma que
                // o jogador tinha aberto (10390, com 1.500.000 de exp) aparecia
                // zerada.
                const int qtd = (int)msg->getU16();
                // [PROF-PAR] Os bytes CRUS do par, antes de qualquer interpretacao.
                // O servidor devolveu {lane0=perk2} para uma arma cuja lane 0 tem
                // UMA unica opcao na base local -- e a base foi conferida em 6
                // copias, todas identicas (420 entradas, 413 com 1 perk no nivel
                // 0). Entao ou a ordem do par e (perk, lane) e nao (lane, perk),
                // ou o indice significa outra coisa. Sem os bytes crus qualquer
                // escolha aqui e chute, e ja errei hoje inferindo formato sem hex.
                std::string paresCrus;
                std::map<int, int> perks;
                for (int i = 0; i < qtd && msg->getUnreadSize() >= 2; ++i) {
                    const int a1 = (int)msg->getU8();
                    const int a2 = (int)msg->getU8();
                    paresCrus += stdext::format("%02x%02x ", a1, a2);
                    perks[a1] = a2;
                }
                if (qtd > 0)
                    g_logger.error(stdext::format(
                        "[PROF-PAR] item=%u qtd=%d bytes crus: %s", itemId, qtd, paresCrus.c_str()));
                int categoria = 0;
                const ThingTypePtr& tt = g_things.getThingType(itemId, ThingCategoryItem);
                if (tt && tt->hasAttr(ThingAttrMarket))
                    categoria = tt->getMarketData().category;
                // Os PARES importam: a UI colore o perk quando perks[lane] bate
                // com o indice do icone. Sem ver as chaves nao da para saber se
                // uma lane sem cor e escolha do servidor ou desalinhamento nosso.
                std::string pares;
                for (const auto& par : perks)
                    pares += stdext::format("lane%d=perk%d ", par.first, par.second);
                g_logger.error(stdext::format(
                    "[PROFICIENCY] 0xC4 item=%u exp=%u nivel=%u perks=%d {%s} cat=%d (sobra=%d)",
                    itemId, experiencia, nivel, (int)perks.size(), pares.c_str(), categoria,
                    (int)msg->getUnreadSize()));
                g_lua.callGlobalField("g_game", "onWeaponProficiency",
                                      (int)itemId, (int)experiencia, (int)nivel,
                                      perks, categoria);
                break;
            }
            // =================== [ANGULO-C] opcodes proprios do RubinOT ==========
            // Todos fechados na decompilacao do client oficial (tabela de salto em
            // 0x140514c24, indice = opcode-9) e conferidos byte a byte em captura
            // decifrada e/ou nos dumps do proprio client_log. Sem estes cases o
            // default DRENA a mensagem inteira -- e o que vem depois deles no MESMO
            // pacote (0x6A/0x6C/0x8C/0x8F/0xD1) sumia.
            //
            // 0x2E -> FUN_140547f50: u16 count + count x u16.
            //   Fechamento: "2e 01 00 3d 00" seguido de "8f <cid u32> 7d 00 7d 00"
            //   (0x8F speed, registro valido) em DUAS amostras do log (unread=462 e
            //   unread=282). O tamanho alternativo de 6 bytes cairia em 0x10, que
            //   nao e opcode. O que estava sendo perdido nessas duas amostras:
            //   0x8F, 0x8C (health), 0x6C RemoveThing, DOIS 0x6A AddThing (o corpo
            //   do monstro) e 0xD1 KillTracker "Rotworm" -- ou seja, mutacao de
            //   tile de verdade.
            case 0x2E: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    const int count = msg->getU16();
                    for (int i = 0; i < count; ++i) msg->getU16();
                    break;
                }
                goto unhandledOpcode;
            }
            // 0x34 -> FUN_14052ccd0: u32 (dispara "onEquipmentPresetCooldown").
            //   INCERTO: a unica amostra do log (unread=20) nao fecha com 4 bytes --
            //   o byte seguinte seria 0x00. Provavelmente o 0xDD anterior (u8 +
            //   string, FUN_140537270) ja tinha desalinhado 1 byte. Mantido em u32
            //   porque e o que o binario le; se voltar a desalinhar, o suspeito e
            //   o 0xDD, nao este.
            case 0x34: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    msg->getU32();
                    break;
                }
                goto unhandledOpcode;
            }
            // 0x5E -> FUN_14053c6b0 ("onPassiveData"): SKIP 2 + u32 + u32 + u8 = 11.
            //   O skip de 2 bytes e cru (readPos += 2 sem checkRead) no inicio do
            //   handler -- por isso o modelo de 9 bytes nao fechava.
            //   Fechamento: log "[unhandled-opcode] 0x5e unread=11" -- o registro e
            //   a mensagem inteira, 11 bytes exatos.
            case 0x5E: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    msg->getU16();  // 2 bytes ignorados pelo client oficial
                    msg->getU32();
                    msg->getU32();
                    msg->getU8();
                    break;
                }
                goto unhandledOpcode;
            }
            // 0x60 -> FUN_140539760 ("onSpellModification"): u16 count +
            //   count x (u16, u8, u32).
            //   Fechamento: no burst de login vem "60 00 00" (count=0) e o proximo
            //   byte e 0xB9, que e opcode valido (ver abaixo).
            case 0x60: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    const int count = msg->getU16();
                    for (int i = 0; i < count; ++i) {
                        msg->getU16();
                        msg->getU8();
                        msg->getU32();
                    }
                    break;
                }
                goto unhandledOpcode;
            }
            // 0x61 -> FUN_140539c00 ("onBosstiaryBaseData"): 18 x u16 = 36 bytes,
            //   em 6 grupos de 3 (dois vetores de 3 trincas).
            //   ATENCAO: 36, NAO 45. O modelo de 45 bytes tambem "fecha" em 0xEE
            //   porque engole tres registros inteiros que vem depois
            //   ("60 00 00", "b9 00 00", "b9 01 00") -- fechamento que nao
            //   discrimina. Confirmado em 7 capturas decifradas
            //   (sess/*/msg_0004.bin, offset 45071): com 36 o proximo byte e 0x60,
            //   com 45 e 0xEE.
            //   Os valores batem com os limiares reais de bosstiary do Tibia:
            //   (25,100,300) (5,20,60) (1,3,5) e (5,15,30) (10,30,60) (10,30,60).
            case 0x61: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    for (int i = 0; i < 18; ++i) msg->getU16();
                    break;
                }
                goto unhandledOpcode;
            }
            // 0x8B -> FUN_140526890: u32 creatureId + u8 tipo, e o resto depende
            //   do tipo (tipos nao mapeados NAO leem nada, igual ao binario):
            //     0x00 -> nada
            //     0x0B -> u8
            //     0x0E -> u8 count + count x (u8, u8, u16)
            //   Fechamento em TRES amostras do log:
            //     "8b <id> 0e 01 02 01 00 00"            unread=10  -> count=1
            //     "8b <id> 0e 01 04 01 01 00" x2         unread=21  -> 10+1+10
            //     "8b <id> 0e 00" seguido de "75 01 06" e "8f <id> 7d 00 7d 00"
            //   O caso count=0 (6 bytes) e o count=1 (10 bytes) fecham os dois em
            //   opcode valido, entao o fechamento discrimina.
            case 0x8B: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    msg->getU32();               // creature id
                    const int type = msg->getU8();
                    if (type == 0x0B) {
                        msg->getU8();
                    } else if (type == 0x0E) {
                        const int n = msg->getU8();
                        for (int i = 0; i < n; ++i) {
                            msg->getU8();
                            msg->getU8();
                            msg->getU16();
                        }
                    } else if (type != 0x00) {
                        // tipos fora de {0, 0x0B, 0x0E} tambem nao leem nada no
                        // binario, mas nunca apareceram numa captura: se este log
                        // disparar, o modelo do 0x8B precisa ser revisto.
                        MIRACLE_THROTTLE_LOG(stdext::format(
                            "[0x8B] tipo inesperado %d unread=%d", type, (int)msg->getUnreadSize()));
                    }
                    break;
                }
                goto unhandledOpcode;
            }
            // 0xB9 -> FUN_14051b150: u8 + u8 count + count x (u16,u32,u16,u16,u16,u8).
            //   Nunca apareceu no log como unhandled porque cai sempre DENTRO do
            //   trecho drenado pelo 0x61; nas capturas vem como "b9 00 00" e
            //   "b9 01 00" (count=0) logo antes de dois 0xEE de 10 bytes.
            case 0xB9: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    msg->getU8();
                    const int count = msg->getU8();
                    for (int i = 0; i < count; ++i) {
                        msg->getU16();
                        msg->getU32();
                        msg->getU16();
                        msg->getU16();
                        msg->getU16();
                        msg->getU8();
                    }
                    break;
                }
                goto unhandledOpcode;
            }
            // 0xC6 -> FUN_140548380: o client oficial so CONSOME e joga fora --
            //   nao guarda nada nem chama lua. Layout:
            //     u32 + 6x u8 + u8 flag + (u32 se flag==1) + u16 count + count x u32
            //   Na sessao real: flag=0, count=999, logo 1+11+2+3996 = 4010 bytes.
            //   Fechamento verificado em 22 capturas decifradas independentes
            //   (sess/**/msg_0003.bin e msg_0005/0006): consumindo exatamente 4010
            //   o proximo byte e 0xE4 (GameServerDailyReward), e a partir dali o
            //   stream volta a fazer sentido ("lasting exercise wand", etc.).
            //   E ESTE o dreno de ~50 KB por login. O que vinha depois: 0xE4 daily
            //   reward, uma tabela de precos (~39 KB de registros de 12 bytes) e os
            //   grupos de VIP. NAO ha criatura nem tile ali -- os 0x4B do mapa vem
            //   ANTES do 0xC6 na mesma mensagem (trace: 4b@155 ... 4b@12888 ...
            //   c6@13724).
            case 0xC6: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    msg->getU32();
                    for (int i = 0; i < 6; ++i) msg->getU8();
                    if (msg->getU8() == 1) msg->getU32();
                    const int count = msg->getU16();
                    for (int i = 0; i < count; ++i) msg->getU32();
                    break;
                }
                goto unhandledOpcode;
            }
            // =============== [CAUDA-LOGIN] opcodes do rabo do login (04/12/2026) ===============
            // Ate hoje o 0x86 (parseItemClassesRubinot) terminava 14 bytes alem do fim
            // real e o opcode de lixo seguinte caia no dreno, que descartava a cauda
            // inteira do pacote de login (VIP, gold/bank, Cyclopedia, boas-vindas...).
            // Gramatica fechada em 7 capturas decifradas (5 BR + 2 EU, sobra=0) e
            // conferida na decompilacao do client oficial (build de maio).
            //
            // 0x1A: u8 (visto como "1a <u8>" antes do "ee 32").
            case 0x1A: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    msg->getU8();
                    break;
                }
                goto unhandledOpcode;
            }
            // 0x5B -> FUN_140557340 ("TaskBoard"): u8 modo, e o resto depende do modo.
            //   modo 0: u8 n; n x (u8,u16,u16,u32,u8,u16,u8,u8); u8,u8,u8;
            //           4 x (u16,u8,u16); u8 c; c x (u8,u16,u16)
            //   modo 1: u16,u16; u8 n1; n1 x (u16,u16,u16);
            //           u8 n2; n2 x (u8,u32,u32,u32,u8);
            //           u8,u32,u32,u8,u8,u8,u8,u8,u32,u32
            //   modo 2: u8 n; n x ( u8 tipo; [tipo!=4: string,string];
            //           tipo 0/1: u32 | tipo 2: u32,u8 | tipo 3: u32,u32 | tipo 4: u16;
            //           u32; u8 )
            //   outros modos: o binario nao le mais nada.
            //   Capturas: sempre "5b 00 ..." + "5b 01 ..." coladas (n1=n2=0 no login).
            case 0x5B: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    const int mode = msg->getU8();
                    if (mode == 0) {
                        const int n = msg->getU8();
                        for (int i = 0; i < n; ++i) {
                            msg->getU8();
                            msg->getU16();
                            msg->getU16();
                            msg->getU32();
                            msg->getU8();
                            msg->getU16();
                            msg->getU8();
                            msg->getU8();
                        }
                        msg->getU8();
                        msg->getU8();
                        msg->getU8();
                        for (int i = 0; i < 4; ++i) {
                            msg->getU16();
                            msg->getU8();
                            msg->getU16();
                        }
                        const int c = msg->getU8();
                        for (int i = 0; i < c; ++i) {
                            msg->getU8();
                            msg->getU16();
                            msg->getU16();
                        }
                    } else if (mode == 1) {
                        msg->getU16();
                        msg->getU16();
                        const int n1 = msg->getU8();
                        for (int i = 0; i < n1; ++i) {
                            msg->getU16();
                            msg->getU16();
                            msg->getU16();
                        }
                        const int n2 = msg->getU8();
                        for (int i = 0; i < n2; ++i) {
                            msg->getU8();
                            msg->getU32();
                            msg->getU32();
                            msg->getU32();
                            msg->getU8();
                        }
                        msg->getU8();
                        msg->getU32();
                        msg->getU32();
                        msg->getU8();
                        msg->getU8();
                        msg->getU8();
                        msg->getU8();
                        msg->getU8();
                        msg->getU32();
                        msg->getU32();
                    } else if (mode == 2) {
                        const int n = msg->getU8();
                        for (int i = 0; i < n; ++i) {
                            const int tipo = msg->getU8();
                            if (tipo != 4) {
                                msg->getString();
                                msg->getString();
                            }
                            if (tipo == 0 || tipo == 1) {
                                msg->getU32();
                            } else if (tipo == 2) {
                                msg->getU32();
                                msg->getU8();
                            } else if (tipo == 3) {
                                msg->getU32();
                                msg->getU32();
                            } else if (tipo == 4) {
                                msg->getU16();
                            }
                            msg->getU32();
                            msg->getU8();
                        }
                    }
                    break;
                }
                goto unhandledOpcode;
            }
            // 0xBD -> FUN_14054b4e0: u16 count + count x (u32, u64).
            //   Fechamento: BR count=7, EU count=57, sempre seguido de opcode valido.
            case 0xBD: {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    const int count = msg->getU16();
                    for (int i = 0; i < count; ++i) {
                        msg->getU32();
                        msg->getU64();
                    }
                    break;
                }
                goto unhandledOpcode;
            }
            // 0x1C -> FUN_14051cd20 (janela modal "Training Modal"):
            //     u8 a
            //     se a != 1:  u8 n; n x u32; u8 m; m x (u8 + string)
            //   O modelo antigo (so o u8 a) so acerta quando a == 1 -- que e o ramo
            //   que fecha a janela e nao le mais nada. Com a == 0 sobrava a lista e
            //   o resto da mensagem era drenado; no log isso aparece como
            //   "[unhandled-opcode] 0x01 prev=0x1c", onde o "0x01" nada mais e que
            //   o campo n (numero de u32) lido como opcode. Fechamento nas duas
            //   amostras do log: "1c 00 01 <u32> 04 (07 Yes)(08 No)(09 Bye)(03 Sail)"
            //   e um bloco com tres 0x1C seguidos, n = 1, 2 e 3.
            case 0x1C:
                if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                    const int a = msg->getU8();
                    if (a != 1) {
                        const int n = msg->getU8();
                        for (int i = 0; i < n; ++i) msg->getU32();
                        const int m = msg->getU8();
                        for (int i = 0; i < m; ++i) {
                            msg->getU8();
                            msg->getString();
                        }
                    }
                    break;
                }
                // fora do RubinOT o 0x1C nao existe: cai no tratamento padrao.
                // fall through
            default:
            unhandledOpcode:
                // For both Cellenium (GameRubinotProtocol) and Miracle
                // (GameMiracleLoginLayout): log + drain the rest of this message
                // rather than throw. Throwing aborts the entire message, dropping
                // all subsequent valid opcodes in the same packet. Draining only
                // loses the untranslatable tail of THIS packet.
                if (g_game.getFeature(Otc::GameRubinotProtocol) ||
                    g_game.getFeature(Otc::GameMiracleLoginLayout)) {
                    std::string hexd;
                    // 32 bytes nao bastam para modelar um opcode desconhecido
                    // que carrega lista (o 0xC6 traz um u16 de contagem seguido
                    // de centenas de ids u32). 320 dao para ver a estrutura.
                    // 2048: o 0x5b vem em rajada (mode0+mode1+... colados no mesmo
                    // pacote) e passa de 320 -- precisamos da rajada inteira para
                    // validar o "fechamento" (o byte apos a rajada tem que cair em
                    // opcode valido, ex. 0x6C) e provar que o drain derrubava o remove.
                    int peekN = std::min(2048, (int)msg->getUnreadSize());
                    std::string buf = msg->getBuffer();
                    int sp = msg->getReadPos() - msg->getHeaderPos();
                    for (int k = 0; k < peekN && sp+k < (int)buf.size(); k++) {
                        char hb[4]; snprintf(hb, 4, "%02x ", (uint8_t)buf[sp+k]);
                        hexd += hb;
                    }
                    // Contexto PARA TRAS: sem ele nao da para achar onde o
                    // desalinhamento comecou. O byte do opcode falso costuma cair
                    // no meio de um campo (ex.: 2o byte de um id de criatura u32),
                    // e so os bytes anteriores mostram onde o registro comecava.
                    std::string hexa;
                    {
                        int from = std::max<int>(0, sp - 64);
                        for (int k = from; k < sp && k < (int)buf.size(); k++) {
                            char hb[4]; snprintf(hb, 4, "%02x ", (uint8_t)buf[k]);
                            hexa += hb;
                        }
                    }
                    MIRACLE_THROTTLE_LOG(stdext::format("[unhandled-opcode] 0x%02x prev=0x%02x unread=%d antes64: %s|OP> next32: %s trace=[%s]",
                                                       opcode, prevOpcode, (int)msg->getUnreadSize(), hexa.c_str(), hexd.c_str(), opcodeTrace.c_str()));
                    while (!msg->eof()) msg->getU8();
                    break;
                }
                stdext::throw_exception(stdext::format("unhandled opcode %d (trace=[%s])", (int)opcode, opcodeTrace.c_str()));
                break;
            }
            prevOpcode = opcode;
            prevOpcodePos = opcodePos;
        }
    } catch (stdext::exception& e) {
        // Despeja a mensagem em volta do opcode que desandou. O trace de
        // opcodes diz ONDE quebrou, mas so os bytes dizem POR QUE -- e sem isso
        // a alternativa e reconstruir a captura decifrada, que e caro. Janela:
        // do inicio do opcode anterior ate 64 bytes depois da posicao atual.
        std::string hx;
        {
            const std::string buf = msg->getBuffer();
            // buf[] comeca em m_headerPos, entao e RELATIVO ao corpo. Mas
            // opcodePos/prevOpcodePos (e o @N do trace) vem de getReadPos(),
            // que e ABSOLUTO dentro de m_buffer. Sem converter, a janela do
            // dump saia deslocada de m_headerPos bytes e o hex nao batia com
            // o trace -- foi o que fez perder tempo na analise do 0xF5.
            const int hdr = (int)msg->getHeaderPos();
            int cur = (int)buf.size() - (int)msg->getUnreadSize();
            int prevRel = prevOpcodePos - hdr;
            int from = std::max<int>(0, std::min<int>(prevRel, cur) - 8);
            int to = std::min<int>((int)buf.size(), cur + 64);
            for (int i = from; i < to; i++) {
                if (i == cur) hx += ">>";
                hx += stdext::format("%02x", (int)(uint8)buf[i]);
            }
            // @N sai em coordenada ABSOLUTA (mesma escala do trace) para poder
            // casar hex e trace direto.
            hx = stdext::format("@%d ", from + hdr) + hx;
        }
        MIRACLE_THROTTLE_LOG(stdext::format("ProtocolGame parse exception: opcode=0x%02x prev=0x%02x unread=%d: %s trace=[%s] hex:%s",
                                            opcode, prevOpcode, msg->getUnreadSize(), e.what(), opcodeTrace.c_str(), hx.c_str()));
        return;
    } catch (std::exception& e) {
        // MIRACLE proto20: std::exception (bad_alloc, out_of_range, length_error)
        // is NOT a stdext::exception — if it escaped here it would unwind past
        // Emscripten's main loop and ABORT the whole WASM module (black screen).
        // Catch it so a protocol desync degrades to a clean disconnect instead.
        MIRACLE_THROTTLE_LOG(stdext::format("ProtocolGame parse std::exception: opcode=0x%02x prev=0x%02x unread=%d: %s",
                                            opcode, prevOpcode, msg->getUnreadSize(), e.what()));
        return;
    } catch (...) {
        // MIRACLE proto20: last-resort guard — anything else also kills the WASM.
        MIRACLE_THROTTLE_LOG(stdext::format("ProtocolGame parse unknown exception: opcode=0x%02x prev=0x%02x unread=%d",
                                            opcode, prevOpcode, msg->getUnreadSize()));
        return;
    }
}

#if 0
// (dead packet.log dumper kept for reference — disk I/O on every error froze WASM)
static void _unused_packet_dump() {
    {
        std::ofstream packet("packet.log", std::ifstream::app);
        if (!packet.is_open())
            return;
        packet << stdext::format("ProtocolGame parse message exception (%d bytes, %d unread, last opcode is 0x%02x (%d), prev opcode is 0x%02x (%d), proto: %i): %s\n",
                                 msg->getMessageSize(), msg->getUnreadSize(), opcode, opcode, prevOpcode, prevOpcode, g_game.getProtocolVersion(), e.what());
        std::string buffer = msg->getBuffer();
        opcodePos -= msg->getHeaderPos();
        prevOpcodePos -= msg->getHeaderPos();
        for (size_t i = 0; i < buffer.size(); ++i) {
            if ((i == prevOpcodePos || i == opcodePos) && i > 0)
                packet << "\n";
            packet << std::setfill('0') << std::setw(2) << std::hex << (uint16_t)(uint8_t)buffer[i] << std::dec << " ";
        }
        packet << "\n\n";
        packet.close();
    }
}
#endif

void ProtocolGame::parseLogin(const InputMessagePtr& msg)
{
    // MIRACLE 7.4 login handler — decompiled 1:1 from miracle_dx FUN_0057e780.
    // The 0x0a login opcode carries ONLY a small fixed header. The aware-range
    // (0x42), full map (0x64), player stats (0xa0), skills (0xa1), inventory
    // (0x78) and creature introductions all follow as their OWN opcodes in the
    // SAME server message. parseLogin must consume EXACTLY the header and
    // return, letting ProtocolGame::parseMessage's dispatch loop handle the
    // rest. The previous build drained the whole message here and recovered
    // data via byte-scan heuristics — that desynced every downstream packet.
    //
    // FUN_0057e780 layout (client version 800, ingame-store feature off):
    //   u32 playerId
    //   u16 serverBeat
    //   u8  canReportBugs       (bool)
    //   u8  extra flag          (bool; pvp/expert related — stored, unused here)
    //   [store block ONLY if DAT_00e48340 & 0x200 = feature 73 = GameIngameStore,
    //    which is OFF for Miracle 7.4 -> the native client does NOT read it]
    // CORRECTION 2026-07-16: the previous build read the store block
    // unconditionally. GameIngameStore is disabled on Miracle, so those bytes
    // are absent; getString() then read a bogus u16 length and swallowed ~4100
    // bytes of the login frame -> "opcode=0x96 ... eof reached" desync. The URL
    // seen on the wire ("miracle74.com/images/...") belongs to another opcode.
    if (g_game.getFeature(Otc::GameMiracleLoginLayout)) {
        uint playerId = msg->getU32();
        int serverBeat = msg->getU16();
        bool canReportBugs = msg->getU8();
        msg->getU8(); // extra flag (FUN_0057e780 local_2e)

        // store block — gated exactly like the native client (feature 0x200).
        if (g_game.getFeature(Otc::GameIngameStore)) {
            std::string storeUrl = msg->getString();
            int coinsPacketSize = msg->getU16();
            msg->getU8(); // store trailing byte
            g_lua.callGlobalField("g_game", "onStoreInit", storeUrl, coinsPacketSize);
        }

        m_localPlayer->setId(playerId);
        g_game.setServerBeat(serverBeat);
        g_game.setCanReportBugs(canReportBugs);

        // Drive the game-start state machine. Miracle sends no separate
        // pending/enter-game ack; parseMessage's loop also auto-fires
        // processGameStart on the first opcode > 50, but doing it here too
        // (guarded) guarantees the UI is ready before the map arrives.
        g_game.processLogin();
        if (!m_gameInitialized) {
            g_game.processGameStart();
            m_gameInitialized = true;
        }

        // Announce our viewport to the server (native miracle_dx does this
        // once after login). Harmless: the server's own 0x42 packet sets the
        // authoritative aware range.
        {
            OutputMessagePtr out(new OutputMessage);
            out->addU8(Proto::ClientChangeMapAwareRange);
            out->addU8(18);
            out->addU8(14);
            send(out);
        }
        return;
    }

    uint playerId = msg->getU32();
    int serverBeat = msg->getU16();

    if (g_game.getFeature(Otc::GameNewSpeedLaw)) {
        double speedA = msg->getDouble();
        double speedB = msg->getDouble();
        double speedC = msg->getDouble();
        m_localPlayer->setSpeedFormula(speedA, speedB, speedC);
    }
    bool canReportBugs = msg->getU8();

    // RubinOT: depois do canReportBugs vem um u8, a URL da store e mais 8 bytes
    // -- e so entao o proximo opcode. O caminho padrao lia um byte a mais (o
    // "expert pvp mode" de >=1058), que comia o primeiro byte do tamanho da URL
    // e desalinhava o resto da mensagem: os OITO pacotes 0x4B com o mapa vem
    // logo depois deste 0x17, entao o mapa nunca chegava a ser parseado.
    // Medido na captura: playerId@433, URL de 73 chars @456..530, 0x4B @539.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        msg->getU8();                              // can change pvp frame
        std::string url = msg->getString();        // https://raw.githubusercontent.com/...
        int coinsPacketSize = msg->getU16();       // 25
        msg->skipBytes(6);
        g_lua.callGlobalField("g_game", "onStoreInit", url, coinsPacketSize);

        m_localPlayer->setId(playerId);
        g_game.setServerBeat(serverBeat);
        g_game.setCanReportBugs(canReportBugs);
        g_game.processLogin();
        return;
    }

    if (g_game.getProtocolVersion() >= 1054)
        msg->getU8(); // can change pvp frame option

    if (g_game.getProtocolVersion() >= 1058) {
        int expertModeEnabled = msg->getU8();
        g_game.setExpertPvpMode(expertModeEnabled);
    }

    if (g_game.getFeature(Otc::GameIngameStore)) {
        // URL to ingame store images
        std::string url = msg->getString();

        // premium coin package size
        // e.g you can only buy packs of 25, 50, 75, .. coins in the market
        int coinsPacketSize = msg->getU16();
        g_lua.callGlobalField("g_game", "onStoreInit", url, coinsPacketSize);
    }

    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        msg->getU8(); // show exiva button
        if (g_game.getProtocolVersion() >= 1215) {
            msg->getU8(); // tournament button
        }
    }

    m_localPlayer->setId(playerId);
    g_game.setServerBeat(serverBeat);
    g_game.setCanReportBugs(canReportBugs);

    g_game.processLogin();
}

void ProtocolGame::parsePendingGame(const InputMessagePtr& msg)
{
    //set player to pending game state
    g_game.processPendingGame();
}

void ProtocolGame::parseEnterGame(const InputMessagePtr& msg)
{
    // RubinOT: o 0x0F (sem payload) vem na cauda do login, logo depois do 0x5B.
    // Ate 04/12/2026 essa cauda era DRENADA por inteiro (ver parseItemClassesRubinot),
    // entao este handler nunca rodava nas sessoes reais. Agora que a cauda e
    // parseada, chamar processEnterGame() dispararia g_game.onEnterGame ->
    // game_protocol/protocol.lua registerProtocol(), que registra ~30 handlers
    // lua com PRECEDENCIA sobre o switch do C++ (0xCC, 0xC0, 0xB9, 0xDA...). Os
    // handlers do C++ para o RubinOT (impact tracker com campos extras, loot
    // containers u32, bestiary tracker...) foram calibrados SEM esses handlers
    // lua ativos; liga-los agora trocaria o parse de combate por layouts de Tibia
    // generico. O jogo ja foi iniciado no 1o opcode > 50 (m_gameInitialized) e o
    // RubinOT nunca usa pendingGame, entao ignorar o 0x0F nao perde nada.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        static int s_eg = 0;
        if (++s_eg <= 2)
            g_logger.error("[ENTERGAME] 0x0F do RubinOT consumido sem efeito (nao dispara onEnterGame/registerProtocol)");
        return;
    }

    //set player to entered game state
    g_game.processEnterGame();

    if (!m_gameInitialized) {
        g_game.processGameStart();
        m_gameInitialized = true;
    }
}

void ProtocolGame::parseStoreButtonIndicators(const InputMessagePtr& msg)
{
    // [ANGULO-C] No RubinOT o 0x19 NAO e "store button indicators" (que e o
    // significado do 1097 e le 2 bytes). Ele carrega o texto de cura/dano com a
    // posicao onde aconteceu:
    //
    //     Position (5) | u32 valor | u8 tipo | string
    //
    // Decodificado de dois dumps independentes (sessoes msoz53wa e msp00ou1,
    // trace=[83@17 8c@29 cc@35 19@42 06@45]):
    //
    //   19 | 16 80 06 7a 06 | c9 00 00 00 | c2 | 24 00 "You heal yourself for
    //        pos(32790,        u32 = 201     tipo   201 hitpoints."
    //        31238, 6)
    //
    // Tres confirmacoes de que a leitura e essa:
    //   1. o u32 bate com o numero escrito no texto nas duas amostras
    //      (201 -> "for 201 hitpoints", 27 -> "for 27 hitpoints");
    //   2. a mesma sequencia "16 80 06 7a 06" aparece logo depois de um 0x83
    //      (MagicEffect) no mesmo dump, e o payload do 0x83 E uma posicao;
    //   3. logo apos a string vem "a4 7b 00 d0 07 00 00", que e o 0xA4
    //      (cooldown de spell: u16 id + u32 ms) -- ou seja o registro fecha
    //      exatamente aqui.
    //
    // Lendo os 2 bytes do formato antigo, o parser comia metade da posicao e
    // lia o terceiro byte dela como opcode (o "0x06 prev=0x19" do log), o que
    // drenava o resto da mensagem. Como este pacote acompanha cada cura/dano,
    // isso acontecia em pleno combate.
    // CORRECAO 16/08: o layout longo NAO vale sempre. No burst de login vem um
    // 0x19 de TRES bytes, e le-lo como cura/dano consome 270 -- foi isso que
    // passou a descartar 32-43 KB do login depois do merge, levando junto o
    // 0xE4 (definicao dos premios diarios), tiles e a posicao do jogador.
    //
    // O alinhamento certo aparece quando se usa o 0xC6 como ancora (ele carrega
    // "u16 de contagem + centenas de ids u32", e a lista esta logo ali):
    //     9c 00 00 01 | 19 01 01 | c6 <u16 conta> <ids u32...>
    //     blessings(4)   0x19(3)    a lista
    // Tres bytes e exatamente o formato antigo (u8 + u8).
    //
    // Em vez de escolher um dos dois no chute, VALIDA: le o registro longo e so
    // o aceita se ele fizer sentido -- posicao dentro do mapa e string com
    // tamanho que cabe. Se nao fechar, rebobina e le o formato curto. As
    // amostras de combate do Emerson passam (posicao real, "You heal yourself
    // for N hitpoints."); a do login nao (a "posicao" daria x=257 y=198 z=0).
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        const uint32 marca = msg->getReadPos();
        bool longo = false;

        if (msg->getUnreadSize() >= 12) {
            const Position pos = getPosition(msg);
            msg->getU32();                 // valor (cura ou dano)
            msg->getU8();                  // tipo/cor
            const bool posOk = pos.z <= 15 && pos.x >= 1000 && pos.y >= 1000;
            if (posOk && msg->getUnreadSize() >= 2) {
                const uint16 tam = msg->getU16();
                if (tam >= 1 && tam <= 200 && tam <= msg->getUnreadSize()) {
                    for (uint16 i = 0; i < tam; ++i) msg->getU8();
                    longo = true;          // fechou: era mesmo cura/dano
                }
            }
        }

        if (!longo) {
            msg->setReadPos(marca);
            msg->getU8();
            msg->getU8();                  // formato antigo: dois bytes
        }

        static int s_curto = 0, s_longoN = 0;
        if (longo) s_longoN++; else s_curto++;
        if (((s_curto + s_longoN) % 200) == 0)
            g_logger.error(stdext::format("[0x19] longo=%d curto=%d", s_longoN, s_curto));
        return;
    }

    /*bool haveSale = */msg->getU8();
    /*bool haveNewItem = */msg->getU8();
}

void ProtocolGame::parseSetStoreDeepLink(const InputMessagePtr& msg)
{
    /*int currentlyFeaturedServiceType = */msg->getU8();
}

void ProtocolGame::parseRestingAreaState(const InputMessagePtr& msg)
{
    msg->getU8(); // zone
    msg->getU8(); // state
    msg->getString(); // message
}

// [LOGIN-MAPA] tiles pretos: a mensagem de login perde 36-43 KB por descarte.
// O trace mostra o desvio nascendo aqui -- depois do 0x9C o parser le um 0x19
// que consome 270 bytes, e 0x19 nem deveria aparecer num login. Estas duas
// sondas dizem se o tamanho de blessings/skills diverge no RubinOT. Uma linha
// por login.

void ProtocolGame::parseBlessings(const InputMessagePtr& msg)
{
    uint16 blessings = msg->getU16();
    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        msg->getU8(); // blessStatus - 1 = Disabled | 2 = normal | 3 = green
    }
    m_localPlayer->setBlessings(blessings);
}

void ProtocolGame::parsePreset(const InputMessagePtr& msg)
{
    /*uint32 preset = */msg->getU32();
}

void ProtocolGame::parseRequestPurchaseData(const InputMessagePtr& msg)
{
    /*int transactionId = */msg->getU32();
    /*int productType = */msg->getU8();
}

// [STORE-DUMP] (08/09/2026) O que o RubinOT responde a um 0xFA (abrir store)
// nunca foi observado: a feature GameIngameStore estava desligada, entao o
// client nunca pediu. Os parses de categoria/oferta que herdamos sao do Tibia
// 12 e dependem de GameTibia12Protocol/GameIngameStoreHighlights, que aqui
// estao desligadas -- aplicar esse layout as cegas so produziria "eof reached"
// e ainda derrubaria o resto da mensagem.
//
// Enquanto o layout nao for conhecido, estes pacotes sao DESPEJADOS no log e
// consumidos por inteiro. Consumir e o ponto: sem isso a excecao aborta a
// mensagem e leva junto qualquer pacote que venha depois dela. O gift de coins
// (0xEF) nao passa por aqui e funciona independentemente disto.
static void despejaPacoteStore(const char* nome, const InputMessagePtr& msg)
{
    const int sobra = msg->getUnreadSize();
    const int limite = sobra < 640 ? sobra : 640;
    std::string hex;
    hex.reserve(limite * 3);
    char b[8];
    for (int i = 0; i < limite; ++i) {
        snprintf(b, sizeof(b), "%02x ", msg->getU8());
        hex += b;
    }
    if (sobra > limite)
        msg->skipBytes(sobra - limite);
    g_logger.error(stdext::format("[STORE-DUMP] %s: %d byte(s)%s | %s",
        nome, sobra, (sobra > limite ? " (cortado em 640)" : ""), hex.c_str()));
}

void ProtocolGame::parseStore(const InputMessagePtr& msg)
{
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);

    if (rubinot) {
        const int startPos = msg->getReadPos();
        try {
            std::vector<StoreCategory> categories;
            int count = msg->getU16();
            if (count > 500)
                stdext::throw_exception("category count too large");
            for (int i = 0; i < count; i++) {
                StoreCategory category;
                category.name = msg->getString();
                category.description = msg->getString();
                category.state = 0;
                int iconCount = msg->getU8();
                for (int j = 0; j < iconCount; j++)
                    category.icon = msg->getString();
                category.parent = msg->getString();
                categories.push_back(category);
            }
            if (msg->getUnreadSize() > 0) {
                g_logger.info(stdext::format("[STORE] parseStore ok: %d cats, %d unread",
                                             count, (int)msg->getUnreadSize()));
                while (!msg->eof()) msg->getU8();
            }
            g_lua.callGlobalField("g_game", "onStoreCategories", categories);
        } catch (const std::exception& e) {
            msg->setReadPos(startPos);
            g_logger.error(stdext::format("[STORE] parseStore failed (%s), dumping", e.what()));
            despejaPacoteStore("store cats (0xFB) FALLBACK", msg);
        }
        return;
    }

    if (!g_game.getFeature(Otc::GameTibia12Protocol))
        msg->getU8(); // unknown

    const bool useHighlights = g_game.getFeature(Otc::GameIngameStoreHighlights);

    std::vector<StoreCategory> categories;

    int count = msg->getU16();
    for (int i = 0; i < count; i++) {
        StoreCategory category;

        category.name = msg->getString();
        if (!g_game.getFeature(Otc::GameTibia12Protocol))
            category.description = msg->getString();

        category.state = 0;
        if (useHighlights)
            category.state = msg->getU8();

        int iconCount = msg->getU8();
        for (int j = 0; j < iconCount; j++) {
            std::string icon = msg->getString();
            category.icon = icon;
        }

        category.parent = msg->getString();
        categories.push_back(category);
    }

    g_lua.callGlobalField("g_game", "onStoreCategories", categories);
}

void ProtocolGame::parseCoinBalanceUpdate(const InputMessagePtr& msg)
{
    msg->getU8(); // 1 if is updating
}

void ProtocolGame::parseCoinBalance(const InputMessagePtr& msg)
{
    bool update = msg->getU8() == 1;
    if (!update) return;

    // amount of coins that can be used to buy prodcuts
    // in the ingame store
    int coins = msg->getU32();

    // amount of coins that can be sold in market
    // or be transfered to another player
    int transferableCoins = msg->getU32();
    g_game.setTibiaCoins(coins, transferableCoins);

    // [ANGULO-C] RubinOT le TRES u32 no total (FUN_140516ef0: checkRead(4),
    // checkRead(4) e, so se a feature 0x2000000 estiver ligada e a versao for
    // >= 1240, mais um checkRead(4)) -- 1+12 bytes. O client estava lendo QUATRO
    // (tournament + auction) e passava 4 bytes do fim: no log,
    // "parse exception: opcode=0xdf prev=0xf2 unread=0: InputMessage eof reached",
    // com o registro real sendo "df 01" + 12 bytes zerados na captura.
    const bool rubinotCoin = g_game.getFeature(Otc::GameRubinotProtocol);
    int tournamentCoins = 0;
    if (!rubinotCoin && g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1220)
        tournamentCoins = msg->getU32();

    if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1240)
        msg->getU32(); // Reserved Auction Coins

    // [STORE-GIFT] O maximo do campo "quantidade" da janela de gift sai daqui.
    // Se este log nunca aparecer, o servidor nao esta mandando 0xDF e a janela
    // precisa do modo "saldo desconhecido" (shop.lua trata isso).
    {
        static int s_n = 0;
        if (++s_n <= 5 || (s_n % 25) == 0)
            g_logger.info(stdext::format("[COIN-SALDO] #%d coins=%d transferiveis=%d",
                                         s_n, coins, transferableCoins));
    }
    g_lua.callGlobalField("g_game", "onCoinBalance", coins, transferableCoins, tournamentCoins);
}

void ProtocolGame::parseCompleteStorePurchase(const InputMessagePtr& msg)
{
    // [STORE-GIFT] Este e o pacote que confirma o envio de coins. O layout aqui
    // e o do Tibia 12 e NUNCA foi visto vindo do RubinOT; se estiver errado, o
    // getString() le um tamanho lixo e estoura. Guardo a posicao antes de ler
    // para poder voltar e despejar os bytes crus no log em vez de perder a
    // mensagem inteira -- e assim o proximo ajuste sai de dado medido.
    const int posInicial = msg->getReadPos();
    try {
        // not used
        msg->getU8();

        std::string message = msg->getString();
        g_logger.info(stdext::format("[STORE-GIFT] compra/gift confirmado: \"%s\" (sobra %d byte(s))",
                                     message.c_str(), msg->getUnreadSize()));
        g_lua.callGlobalField("g_game", "onStorePurchase", message);

        if (g_game.getProtocolVersion() < 1220) {
            int coins = msg->getU32();
            int transferableCoins = msg->getU32();
            g_lua.callGlobalField("g_game", "onCoinBalance", coins, transferableCoins);
        }
    } catch (const std::exception& e) {
        msg->setReadPos(posInicial);
        g_logger.error(stdext::format("[STORE-GIFT] layout inesperado (%s) -- despejando cru", e.what()));
        despejaPacoteStore("compra concluida (0xFE)", msg);
        return;
    }
    if (msg->getUnreadSize() > 0)
        despejaPacoteStore("compra concluida (0xFE) SOBRA", msg);
}

void ProtocolGame::parseStoreTransactionHistory(const InputMessagePtr& msg)
{
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);

    if (rubinot) {
        const int startPos = msg->getReadPos();
        try {
            int currentPage = msg->getU32();
            int pageCount = msg->getU32();
            bool hasNextPage = (pageCount > currentPage);

            std::vector<StoreOffer> offers;
            int entries = msg->getU8();
            if (entries > 200)
                stdext::throw_exception("entries too large");
            for (int i = 0; i < entries; i++) {
                StoreOffer offer;
                offer.id = 0;
                int time = msg->getU32();
                msg->getU8();
                offer.price = msg->getU32();
                offer.name = msg->getString();
                offer.description = std::string("Bought on: ") + stdext::timestamp_to_date(time);
                offers.push_back(offer);
            }
            if (msg->getUnreadSize() > 0) {
                g_logger.info(stdext::format("[STORE] history: %d entries, %d unread",
                                             entries, (int)msg->getUnreadSize()));
                while (!msg->eof()) msg->getU8();
            }
            g_lua.callGlobalField("g_game", "onStoreTransactionHistory", currentPage, hasNextPage, offers);
        } catch (const std::exception& e) {
            msg->setReadPos(startPos);
            g_logger.error(stdext::format("[STORE] history failed (%s), dumping", e.what()));
            despejaPacoteStore("history (0xFD) FALLBACK", msg);
        }
        return;
    }

    int currentPage;
    bool hasNextPage;
    if (g_game.getProtocolVersion() <= 1096) {
        currentPage = msg->getU16();
        hasNextPage = msg->getU8() == 1;
    } else {
        currentPage = msg->getU32();
        int pageCount = msg->getU32();
        hasNextPage = (pageCount > currentPage);
    }

    std::vector<StoreOffer> offers;

    int entries = msg->getU8();
    for (int i = 0; i < entries; i++) {
        StoreOffer offer;
        offer.id = 0;
        if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1220)
            msg->getU32(); // unknown
        int time = msg->getU32();
        /*int productType = */msg->getU8();
        offer.price = msg->getU32();
        if (g_game.getFeature(Otc::GameTibia12Protocol))
            msg->getU8(); // unknown

        offer.name = msg->getString();
        offer.description = std::string("Bought on: ") + stdext::timestamp_to_date(time);
        if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1220)
            msg->getU8(); // unknown, offer details?

        offers.push_back(offer);
    }

    g_lua.callGlobalField("g_game", "onStoreTransactionHistory", currentPage, hasNextPage, offers);
}

void ProtocolGame::parseStoreOffers(const InputMessagePtr& msg)
{
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);

    if (rubinot) {
        const int startPos = msg->getReadPos();
        try {
            std::string categoryName = msg->getString();
            std::vector<StoreOffer> offers;
            int offers_count = msg->getU16();
            if (offers_count > 2000)
                stdext::throw_exception("offers_count too large");
            for (int i = 0; i < offers_count; i++) {
                StoreOffer offer;
                offer.id = msg->getU32();
                offer.name = msg->getString();
                offer.description = msg->getString();
                offer.price = msg->getU32();
                offer.state = msg->getU8();
                int disabledState = msg->getU8();
                int icons = msg->getU8();
                for (int j = 0; j < icons; j++)
                    offer.icon = msg->getString();
                int subOffers = msg->getU16();
                for (int j = 0; j < subOffers; j++) {
                    msg->getString(); // name
                    msg->getString(); // description
                    int subIcons = msg->getU8();
                    for (int k = 0; k < subIcons; k++)
                        msg->getString();
                }
                offers.push_back(offer);
            }
            if (msg->getUnreadSize() > 0) {
                g_logger.info(stdext::format("[STORE] parseStoreOffers ok: cat=%s %d offers, %d unread",
                                             categoryName.c_str(), offers_count, (int)msg->getUnreadSize()));
                while (!msg->eof()) msg->getU8();
            }
            g_lua.callGlobalField("g_game", "onStoreOffers", categoryName, offers);
            return;
        } catch (const std::exception& e) {
            g_logger.error(stdext::format("[STORE] parseStoreOffers rubinot fallback: %s", e.what()));
            msg->setReadPos(startPos);
            despejaPacoteStore("ofertas (0xFC) FALLBACK", msg);
            return;
        }
    }

    //TODO: Update to tibia 12 protocol
    std::string categoryName = msg->getString();
    std::vector<StoreOffer> offers;

    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        msg->getU32(); // redirect
        msg->getU8(); // sorting type
        int filterCount = msg->getU8(); // filters available
        for (int i = 0; i < filterCount; ++i)
            msg->getString();
        int shownFiltersCount = msg->getU16();
        for (int i = 0; i < shownFiltersCount; ++i)
            msg->getU8();
    }

    int offers_count = msg->getU16();
    for (int i = 0; i < offers_count; i++) {
        StoreOffer offer;

        if (g_game.getFeature(Otc::GameTibia12Protocol)) {
            offer.name = msg->getString();
            int configurations = msg->getU8();
            for (int c = 0; c < configurations; ++c) {
                offer.id = msg->getU32();
                msg->getU16(); // count?
                offer.price = msg->getU32();
                msg->getU8(); // coins type 0x00 default, 0x01 transfeable, 0x02 tournament
                bool disabled = msg->getU8() > 0;
                if (disabled) {
                    int errors = msg->getU8();
                    for (int e = 0; e < errors; ++e)
                        msg->getString(); // error msg
                }
                offer.state = msg->getU8();
                if (offer.state == 2 && g_game.getFeature(Otc::GameIngameStoreHighlights) && g_game.getProtocolVersion() >= 1097) {
                    /*int saleValidUntilTimestamp = */msg->getU32();
                    /*int basePrice = */msg->getU32();
                }
            }
            int offerType = msg->getU8();
            if (offerType == 0) { // icon
                offer.icon = msg->getString();
            } else if (offerType == 1) { // mount
                msg->getU16();
            } else if (offerType == 2) { // outfit
                getOutfit(msg, true);
            } else if (offerType == 3) { // item
                msg->getU16();
            }
            if (g_game.getProtocolVersion() >= 1212)
                msg->getU8(); // has category?

            msg->getString(); // filter
            msg->getU32(); // TimeAddedToStore 
            msg->getU16(); // TimesBought 
            msg->getU8(); // RequiresConfiguration
        } else {
            offer.id = msg->getU32();
            offer.name = msg->getString();
            offer.description = msg->getString();

            offer.price = msg->getU32();
            offer.state = msg->getU8();
            if (offer.state == 2 && g_game.getFeature(Otc::GameIngameStoreHighlights) && g_game.getProtocolVersion() >= 1097) {
                /*int saleValidUntilTimestamp = */msg->getU32();
                /*int basePrice = */msg->getU32();
            }

            int disabledState = msg->getU8();
            std::string disabledReason = "";
            if (g_game.getFeature(Otc::GameIngameStoreHighlights) && disabledState == 1) {
                disabledReason = msg->getString();
            }
            int icons = msg->getU8();
            for (int j = 0; j < icons; j++) {
                offer.icon = msg->getString();
            }
        }


        int subOffers = msg->getU16();
        // this is probably incorrect for tibia 12
        for (int j = 0; j < subOffers; j++) {
            std::string name = msg->getString();
            if (!g_game.getFeature(Otc::GameIngameStoreHighlights)) {
                std::string description = msg->getString();
                int subIcons = msg->getU8();
                for (int k = 0; k < subIcons; k++) {
                    std::string icon = msg->getString();
                }
            } else {
                int offerType = msg->getU8();
                if (offerType == 0) { // icon
                    offer.icon = msg->getString();
                } else if (offerType == 1) { // mount
                    msg->getU16();
                } else if (offerType == 2) { // outfit
                    getOutfit(msg, true);
                } else if (offerType == 3) { // item
                    msg->getU16();
                }
            }
        }

        offers.push_back(offer);
    }

    if (g_game.getFeature(Otc::GameTibia12Protocol) && categoryName == "Home") {
        int featuredOfferCount = msg->getU8();
        for (int i = 0; i < featuredOfferCount; ++i) {
            msg->getString(); // icon/banner
            int type = msg->getU8();
            if (type == 1) { // category type
                msg->getU8();
            } else if (type == 2) { // category and filter
                msg->getString(); // category
                msg->getString(); // filter
            } else if (type == 3) { // offer type
                msg->getU8();
            } else if (type == 4) { // offer id
                msg->getU32();
            } else if (type == 5) { // category name
                msg->getString();
            }
            msg->getU8();
            msg->getU8();
        }
        msg->getU8(); // unknown
    }

    g_lua.callGlobalField("g_game", "onStoreOffers", categoryName, offers);
}

void ProtocolGame::parseStoreError(const InputMessagePtr& msg)
{
    // [STORE-GIFT] Mesma protecao do 0xFE: e por aqui que chega "recipient nao
    // existe", "coins insuficientes" etc. Perder este pacote seria perder
    // justamente a explicacao do porque o gift falhou.
    const int posInicial = msg->getReadPos();
    try {
        int errorType = msg->getU8();
        std::string message = msg->getString();
        g_logger.info(stdext::format("[STORE-GIFT] erro tipo=%d: \"%s\" (sobra %d byte(s))",
                                     errorType, message.c_str(), msg->getUnreadSize()));
        g_lua.callGlobalField("g_game", "onStoreError", errorType, message);
    } catch (const std::exception& e) {
        msg->setReadPos(posInicial);
        g_logger.error(stdext::format("[STORE-GIFT] erro com layout inesperado (%s) -- despejando cru", e.what()));
        despejaPacoteStore("erro de store (0xE0)", msg);
    }
}

void ProtocolGame::parseUnjustifiedStats(const InputMessagePtr& msg)
{
    UnjustifiedPoints unjustifiedPoints;
    unjustifiedPoints.killsDay = msg->getU8();
    unjustifiedPoints.killsDayRemaining = msg->getU8();
    unjustifiedPoints.killsWeek = msg->getU8();
    unjustifiedPoints.killsWeekRemaining = msg->getU8();
    unjustifiedPoints.killsMonth = msg->getU8();
    unjustifiedPoints.killsMonthRemaining = msg->getU8();
    unjustifiedPoints.skullTime = msg->getU8();

    g_game.setUnjustifiedPoints(unjustifiedPoints);
}

void ProtocolGame::parsePvpSituations(const InputMessagePtr& msg)
{
    uint8 openPvpSituations = msg->getU8();

    g_game.setOpenPvpSituations(openPvpSituations);
}

void ProtocolGame::parsePlayerHelpers(const InputMessagePtr& msg)
{
    uint id = msg->getU32();
    int helpers = msg->getU16();

    CreaturePtr creature = sdCriaturaPorId(id);
    if (!creature) return;
    g_game.processPlayerHelpers(helpers);
    //    else
    //        ;  // MIRACLE: silent skip
}

void ProtocolGame::parseGMActions(const InputMessagePtr& msg)
{
    std::vector<uint8> actions;

    int numViolationReasons;

    if (g_game.getProtocolVersion() >= 850)
        numViolationReasons = 20;
    else if (g_game.getProtocolVersion() >= 840)
        numViolationReasons = 23;
    else
        numViolationReasons = 32;

    for (int i = 0; i < numViolationReasons; ++i)
        actions.push_back(msg->getU8());
    g_game.processGMActions(actions);
}

void ProtocolGame::parseUpdateNeeded(const InputMessagePtr& msg)
{
    std::string signature = msg->getString();
    g_game.processUpdateNeeded(signature);
}

// [LOGIN-ERR] O motivo da recusa de login so ia para uma caixa de dialogo da
// interface -- nao ficava em lugar nenhum do client_log.txt. Quando o servidor
// responde e derruba a conexao (visto no wire log: challenge de 14B, login de
// 206B, resposta de 94B e close), a tela fica parada no "waiting for challenge"
// e nao ha como saber POR QUE. Estas tres linhas resolvem: o texto do servidor
// passa a ir para o disco junto com o resto.
void ProtocolGame::parseLoginError(const InputMessagePtr& msg)
{
    std::string error = msg->getString();
    g_logger.error(stdext::format("[LOGIN-ERR] servidor recusou: '%s'", error.c_str()));

    g_game.processLoginError(error);
}

void ProtocolGame::parseLoginAdvice(const InputMessagePtr& msg)
{
    std::string message = msg->getString();
    g_logger.error(stdext::format("[LOGIN-ERR] aviso do servidor: '%s'", message.c_str()));

    g_game.processLoginAdvice(message);
}

void ProtocolGame::parseLoginWait(const InputMessagePtr& msg)
{
    std::string message = msg->getString();
    int time = msg->getU8();
    g_logger.error(stdext::format("[LOGIN-ERR] servidor mandou esperar %ds: '%s'",
                                  time, message.c_str()));

    g_game.processLoginWait(message, time);
}

void ProtocolGame::parseLoginToken(const InputMessagePtr& msg)
{
    // [SESSAO-FIM] (09/09/2026) No protocolo >= 1262 este opcode (0x18) NAO e
    // "login token": e FIM DE SESSAO, e o byte e um codigo de motivo, nao um
    // bool. Lido do dispatcher do client deles (rubinot_dx_20260908.exe): a
    // tabela em 0x14135af30 indexada por (opcode - 9) manda o 0x18 para
    // 0x141361420, que faz `cmp [versao], 0x4ee; jge` -- e no ramo >= 1262
    // guarda o byte CRU e dispara o evento cujo nome esta montado inline nas
    // constantes 0x6f69737365536e6f + 0x646e456e = "onSessionEnd" (o ramo
    // antigo montava "onLoginToken" e convertia o byte em bool com `sete`).
    //
    // Por que isso importa: o nosso onLoginToken refazia o LOGIN INTEIRO. Com o
    // servidor dizendo "sua sessao acabou", isso virava relogin imediato -> o
    // RubinOT respondia com captcha -> e o ciclo se repetia a cada ~15 min.
    // Medido no log: o 0x18 chegava COM o personagem em jogo, sem nenhuma
    // desconexao antes -- quem derrubava era o proprio client.
    const uint8 motivo = msg->getU8();
    if (g_game.getFeature(Otc::GameRubinotProtocol) || g_game.getProtocolVersion() >= 1262) {
        static int s_fim = 0;
        if (++s_fim <= 40)
            g_logger.error(stdext::format(
                "[SESSAO-FIM] #%d o servidor encerrou a sessao (motivo=%d). NAO e pedido de "
                "token: nao refazer login sozinho.", s_fim, (int)motivo));
        // De proposito NAO chama processLoginToken: e ele que dispara o relogin.
        // O servidor encerra a conexao em seguida e o caminho normal assume.
        g_lua.callGlobalField("g_game", "onSessionEnd", (int)motivo);

        // [LOGOUT-RAPIDO] (21/10/2026) Medido em 53 sessoes: do 0x18 (fim de sessao)
        // ate o client sair do jogo passavam 2 a 4 s (ate 10 s), porque ele ficava
        // esperando o servidor/proxy FECHAR o socket. O personagem ja tinha sumido
        // (efeito de fumaca) e a tela ficava parada no mapa. Com motivo=0
        // (logout normal) a sessao acabou de verdade: desconecta agora. Fica de
        // fora o motivo=4 (kick com relogin) e o 2 (manutencao): nesses o servidor
        // ainda segura o personagem por uns segundos e relogar antes nao ajuda.
        // addEvent: desconectar aqui dentro destruiria o ProtocolGame em pleno parse.
        if (motivo == 0) {
            g_logger.error("[LOGOUT-RAPIDO] 0x18 motivo=0: desconectando agora, sem esperar o servidor fechar o socket");
            g_dispatcher.addEvent([] {
                if (g_game.isOnline())
                    g_game.processDisconnect();
            });
        }
        return;
    }
    g_game.processLoginToken(motivo == 0);
}

void ProtocolGame::parsePing(const InputMessagePtr& msg)
{
    g_game.processPing();
}

void ProtocolGame::parsePingBack(const InputMessagePtr& msg)
{
    g_game.processPingBack();
}

void ProtocolGame::parseNewPing(const InputMessagePtr& msg)
{
    uint32 pingId = msg->getU32();

    g_game.processNewPing(pingId);
}

void ProtocolGame::parseChallenge(const InputMessagePtr& msg)
{
    uint timestamp = msg->getU32();
    uint8 random = msg->getU8();

    sendLoginPacket(timestamp, random);
}

void ProtocolGame::parseDeath(const InputMessagePtr& msg)
{
    int penality = 100;
    int deathType = Otc::DeathRegular;

    if (g_game.getFeature(Otc::GameDeathType))
        deathType = msg->getU8();

    if (g_game.getFeature(Otc::GamePenalityOnDeath) && deathType == Otc::DeathRegular)
        penality = msg->getU8();

    if (g_game.getFeature(Otc::GameTibia12Protocol))
        msg->getU8(); // death redemption

    // [MORTE-4B] (18/10/2026, causa real achada 07/12/2026) O RubinOT manda o
    // 0x28 com 3 bytes de payload (ex. 00 64 00 = tipo, penalidade=100,
    // redemption/extra). A causa NUNCA foi GameRubinotProtocol/GameTibia12Protocol
    // -- no build que roda em producao (cellenium-hybrid, g_app.getName()=="Cellenium",
    // ver protocolgameparse.cpp:996) as duas SEMPRE estao ligadas
    // (cellenium-hybrid/modules/game_features/features.lua). A causa real era
    // GamePenalityOnDeath nunca ter sido habilitada nesse mesmo arquivo: sem
    // ela, o parser pulava o byte da penalidade, lia o 0x64 real como se fosse
    // o byte de "death redemption" do Tibia12Protocol, e o 3o byte sobrava pro
    // proximo opcode -- "opcode=0x00 prev=0x28 unread=10" -> eof reached.
    // Medido 3x em 18/10 (mvdbp655 04:41, mvdc8huj 05:37 e 15:00 [8x]) e de
    // novo identico em 07/12. Corrigido adicionando
    // g_game.enableFeature(GamePenalityOnDeath) no features.lua do
    // cellenium-hybrid -- com isso o caminho normal (3 linhas acima) ja le os
    // 3 bytes certos, e o bloco abaixo (mantido so por seguranca, com o guard
    // original GameRubinotProtocol -- este src/ e compartilhado com os builds
    // Netunia/Miracle, que tem GameTibia12Protocol OFF por motivos proprios e
    // NAO devem herdar este consumo extra) nao deve mais disparar no RubinOT.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && !g_game.getFeature(Otc::GameTibia12Protocol)) {
        static int s_morte = 0;
        const int extra = msg->getU8();
        if (++s_morte <= 20)
            g_logger.error(stdext::format(
                "[MORTE-4B] #%d tipo=%d penalidade=%d extra=0x%02x unread=%d",
                s_morte, deathType, penality, extra, (int)msg->getUnreadSize()));
    }

    g_game.processDeath(deathType, penality);
}

void ProtocolGame::parseMapDescription(const InputMessagePtr& msg)
{
    s_msgAbsoluto = true;   // [MEDE-POS]
    // Miracle opcode 0x64 (GameServerFullMap / parseMapDescription /
    // FUN_00582e80): standard Tibia map packet — Position then the
    // floor/tile render driver.
    Position pos = getPosition(msg);
    Position oldPos = m_localPlayer->getPosition();

    if (!m_mapKnown)
        m_localPlayer->setPosition(pos);

    g_map.setCentralPosition(pos);

    AwareRange range = g_map.getAwareRange();
    setMapDescription(msg, pos.x - range.left, pos.y - range.top, pos.z, range.horizontal(), range.vertical());

    if (m_mapKnown) {
        // We know about the map so its not from logging in, it must be teleport
        g_lua.callGlobalField("g_game", "onTeleport", m_localPlayer, pos, oldPos);
    }

    if (!m_mapKnown) {
        g_dispatcher.addEvent([] { g_lua.callGlobalField("g_game", "onMapKnown"); });
        m_mapKnown = true;
        sdLoginMarco("mapKnown (0x64)", -1);
    }

    g_dispatcher.addEvent([] { g_lua.callGlobalField("g_game", "onMapDescription"); });
}

void ProtocolGame::parseFloorDescription(const InputMessagePtr& msg)
{
    sdLoginMarco("primeiro 0x4B (descricao de andar)", -1);
    Position pos = getPosition(msg);
    Position oldPos = m_localPlayer->getPosition();
    int floor = msg->getU8();

    // [VERDADE] O ARBITRO. O 0x4B e o unico reancoramento absoluto que este
    // servidor manda: aqui 'pos' e onde o SERVIDOR realmente tem o jogador.
    // Comparar com o que o client acreditava, no instante anterior, resolve de
    // uma vez a duvida que nenhuma contagem indireta resolveu -- quem estava
    // errado, o jogador ou o centro? Vale tanto no login quanto em teleporte.
    // Compara so o primeiro pacote da rajada (os outros 7 sao os demais andares).
    {
        static unsigned s_ultimaMsgVerdade = 0;
        if (s_msgCount != s_ultimaMsgVerdade) {
            s_ultimaMsgVerdade = s_msgCount;
            const Position centro = g_map.getCentralPosition();
            if (oldPos.isValid()) {
                const int dxJog = (int)pos.x - (int)oldPos.x;
                const int dyJog = (int)pos.y - (int)oldPos.y;
                const int dxCen = centro.isValid() ? (int)pos.x - (int)centro.x : 0;
                const int dyCen = centro.isValid() ? (int)pos.y - (int)centro.y : 0;
                g_logger.error(stdext::format(
                    "[VERDADE] servidor=%s | jogador_no_client=%s (erro dx=%+d dy=%+d dz=%+d) "
                    "| centro=%s (erro dx=%+d dy=%+d) -- quem errou mais e a causa",
                    stdext::to_string(pos).c_str(), stdext::to_string(oldPos).c_str(),
                    dxJog, dyJog, (int)pos.z - (int)oldPos.z,
                    stdext::to_string(centro).c_str(), dxCen, dyCen));
            }
        }
    }
    s_msgAbsoluto = true;   // [MEDE-POS] reancoramento: nao conta como passo perdido
    // primeiros andares: confirma que os 8 pacotes 0x4B estao chegando
    // [TILE-CONTA] Conta quantos tiles do pacote vieram COM conteudo e quantos
    // vieram vazios (marcador de skip). E o que separa dois diagnosticos opostos
    // do "mapa preto": se o servidor mandou quase tudo vazio, o problema esta na
    // visao que ELE tem do jogador; se mandou cheio e a tela continua preta, o
    // cliente esta perdendo os tiles ao aplicar.
    extern int g_tilesCheios, g_tilesVazios, g_tilesPulados;
    g_tilesCheios = 0; g_tilesVazios = 0; g_tilesPulados = 0;

    // [floor] Teto alto de proposito: o limite antigo (12) so cobria o LOGIN, e
    // a pergunta que importa e se os 8 pacotes 0x4B chegam DEPOIS de um teleporte
    // (barco/escada). Sem esse rastro nao da para distinguir "o servidor nao
    // mandou o mapa" de "o cliente perdeu o lote" -- que sao correcoes opostas.
    static int s_fd = 0;
    if (++s_fd <= 400 || (s_fd % 50) == 0) {
        g_logger.error(stdext::format("[floor] #%d pos=%s floor=%d unread=%d",
            s_fd, stdext::to_string(pos).c_str(), floor, (int)msg->getUnreadSize()));
    }

    if (pos.z == floor) {
        if (!m_mapKnown) {
            m_localPlayer->setPosition(pos);
        } else if (oldPos.isValid() &&
                   (oldPos.z != pos.z ||
                    std::abs(oldPos.x - pos.x) > 1 ||
                    std::abs(oldPos.y - pos.y) > 1)) {
            // TELEPORTE (barco, escada, magia). O 0x4B reancora o MAPA, mas a
            // posicao do jogador so era atualizada no login (!m_mapKnown) --
            // entao numa viagem o mapa ia para a cidade nova e o personagem
            // ficava na antiga, sem tiles em volta: a tela "travava" e so
            // voltava relogando. Um passo normal (distancia 1) continua sendo
            // tratado pelo caminho de walk, sem interferencia daqui.
            m_localPlayer->setPosition(pos);
        }
        g_map.setCentralPosition(pos);
        if (!m_mapKnown) {
            g_dispatcher.addEvent([] { g_lua.callGlobalField("g_game", "onMapKnown"); });
            m_mapKnown = true;
        }

        g_dispatcher.addEvent([] { g_lua.callGlobalField("g_game", "onMapDescription"); });
		g_lua.callGlobalField("g_game", "onTeleport", m_localPlayer, pos, oldPos);
    }

    AwareRange range = g_map.getAwareRange();
    // [ANDAR-PROTEGIDO] (06/09/2026) O 0x64 (parseMapDescription) ja envolve
    // cada andar num try/catch desde sempre; o 0x4B, que e por onde ESTE
    // servidor manda o mapa (oito pacotes, um por andar), nao envolvia nada.
    // Consequencia medida: um unico registro que o parser nao soubesse medir
    // -- o summon acima -- derrubava a mensagem inteira, e com ela todos os
    // tiles seguintes. Era exatamente a faixa preta: o que veio antes do erro
    // desenha, o resto fica vazio ate o proximo reancoramento.
    // Os tiles ja aplicados sao validos; o que se perde ao parar aqui e o
    // resto DESTE andar, nao o mapa todo. E o log diz onde parou, que e o que
    // permitiu achar a causa desta vez.
    try {
        setFloorDescription(msg, pos.x - range.left, pos.y - range.top, floor, range.horizontal(), range.vertical(), pos.z - floor, 0);
    } catch (stdext::exception& e) {
        std::string hx;
        {
            const std::string buf = msg->getBuffer();
            int off = (int)buf.size() - (int)msg->getUnreadSize();
            if (off < 0) off = 0;
            const int ini = std::max(0, off - 64);
            const int fim = std::min<int>((int)buf.size(), off + 32);
            for (int i = ini; i < fim; i++) {
                if (i == off) hx += ">>";
                hx += stdext::format("%02x", (int)(uint8)buf[i]);
            }
        }
        static int s_ap = 0;
        if (++s_ap <= 60 || (s_ap % 50) == 0)
            g_logger.error(stdext::format(
                "[ANDAR-PROTEGIDO] #%d andar %d de %s abortado (o resto do mapa foi "
                "preservado): %s hex:%s",
                s_ap, floor, stdext::to_string(pos).c_str(), e.what(), hx.c_str()));
    }
    {
        // Os PULADOS precisam aparecer: sem eles a linha lia "193 de 252" e
        // sugeria um truncamento do parser que nao existe (193 + 59 = 252).
        extern int g_tilesCheios, g_tilesVazios, g_tilesPulados;
        static int s_tc = 0;
        if (++s_tc <= 60)
            g_logger.error(stdext::format("[TILE-CONTA] andar %d: %d com conteudo, %d vazios, %d pulados = %d de %d",
                floor, g_tilesCheios, g_tilesVazios, g_tilesPulados,
                g_tilesCheios + g_tilesVazios + g_tilesPulados,
                g_map.getAwareRange().horizontal() * g_map.getAwareRange().vertical()));
    }
}

void ProtocolGame::parseMapMoveNorth(const InputMessagePtr& msg)
{
    s_msgTeveShift = true;   // [MEDE-POS]
    Position pos;
    if (g_game.getFeature(Otc::GameMapMovePosition))
        pos = getPosition(msg);
    else
        pos = g_map.getCentralPosition();
    pos.y--;
    pos = sdAncoraShift(pos, "North");

    g_map.setCentralPosition(pos);

    AwareRange range = g_map.getAwareRange();
    setMapDescription(msg, pos.x - range.left, pos.y - range.top, pos.z, range.horizontal(), 1);
}

void ProtocolGame::parseMapMoveEast(const InputMessagePtr& msg)
{
    s_msgTeveShift = true;   // [MEDE-POS]
    Position pos;
    if (g_game.getFeature(Otc::GameMapMovePosition))
        pos = getPosition(msg);
    else
        pos = g_map.getCentralPosition();
    pos.x++;
    pos = sdAncoraShift(pos, "East");

    g_map.setCentralPosition(pos);

    AwareRange range = g_map.getAwareRange();
    setMapDescription(msg, pos.x + range.right, pos.y - range.top, pos.z, 1, range.vertical());
}

void ProtocolGame::parseMapMoveSouth(const InputMessagePtr& msg)
{
    s_msgTeveShift = true;   // [MEDE-POS]
    Position pos;
    if (g_game.getFeature(Otc::GameMapMovePosition))
        pos = getPosition(msg);
    else
        pos = g_map.getCentralPosition();
    pos.y++;
    pos = sdAncoraShift(pos, "South");

    g_map.setCentralPosition(pos);

    AwareRange range = g_map.getAwareRange();
    setMapDescription(msg, pos.x - range.left, pos.y + range.bottom, pos.z, range.horizontal(), 1);
}

void ProtocolGame::parseMapMoveWest(const InputMessagePtr& msg)
{
    s_msgTeveShift = true;   // [MEDE-POS]
    Position pos;
    if (g_game.getFeature(Otc::GameMapMovePosition))
        pos = getPosition(msg);
    else
        pos = g_map.getCentralPosition();
    pos.x--;
    pos = sdAncoraShift(pos, "West");

    g_map.setCentralPosition(pos);

    AwareRange range = g_map.getAwareRange();
    setMapDescription(msg, pos.x - range.left, pos.y - range.top, pos.z, 1, range.vertical());
}

void ProtocolGame::parseUpdateTile(const InputMessagePtr& msg)
{
    Position tilePos = getPosition(msg);
    setTileDescription(msg, tilePos);
}

void ProtocolGame::parseTileAddThing(const InputMessagePtr& msg)
{
    Position pos = getPosition(msg);
    int stackPos = -1;

    if (g_game.getFeature(Otc::GameTileAddThingWithStackpos))
        stackPos = msg->getU8();

    ThingPtr thing = getThing(msg);

    // [STACKDBG] Detector direto de divergencia de TAMANHO de pilha: o
    // servidor manda o indice em que a coisa deve entrar. Se esse indice for
    // maior que o tamanho do tile no client, Tile::addThing faz
    // "stackPos = m_things.size()" e enfia no fim EM SILENCIO -- a partir dai
    // o indice do client e o do servidor nunca mais batem para esse tile.
    if (thing && stackPos >= 0) {
        const TilePtr& t = g_map.getTile(pos);
        int have = t ? (int)t->getThings().size() : 0;
        if (stackPos > have) {
            s_sdTileShorter++;
            MIRACLE_THROTTLE_LOG(stdext::format(
                "[STACKDBG] 6A tileCurto pos=%s spServidor=%d tamClient=%d thing=%s tile=%s",
                stdext::to_string(pos).c_str(), stackPos, have,
                thing->isCreature() ? "criatura" : "item", sdDumpTile(pos).c_str()));
        }
    }

    // [MORTE] Quem estava no tile ANTES da adicao. Medido aqui e nao depois
    // porque depois o proprio item ja esta na pilha e o retrato fica ambiguo.
    CreaturePtr sdCre;
    int sdCreIdx = -1;
    int sdNCre = 0;
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        const TilePtr& t0 = g_map.getTile(pos);
        if (t0) {
            std::vector<ThingPtr> ts = t0->getThings();
            for (size_t i = 0; i < ts.size(); ++i) {
                if (!ts[i] || !ts[i]->isCreature())
                    continue;
                sdNCre++;
                if (sdCreIdx < 0) {
                    sdCreIdx = (int)i;
                    sdCre = ts[i]->static_self_cast<Creature>();
                }
            }
        }
    }

    const int sdBefore = sdTileSize(pos);
    // [SPAWN] O CAMINHO QUE NENHUM INSTRUMENTO COBRIA.
    //
    // Sintoma relatado: "quando o monstro NASCE no mesmo sqm que eu, buga o
    // target e ele nao mostra morrendo". Spawn chega por 0x6A -- e [DELTA],
    // [PRESA] e [ORFA] olham o 0x6D ou o estado posterior. Por isso a sessao em
    // que o bug ocorreu tinha TODOS os contadores em zero: ponto cego.
    //
    // Registro so o caso que interessa: criatura entrando num tile que JA tem
    // criatura. O servidor manda indice explicito, entao deveria bater -- se
    // nao bater, e porque a MEMBRESIA do tile no client diverge (falta ou sobra
    // um thing) e inserir no indice N do servidor poe a criatura numa posicao
    // logica diferente. Comparo o indice pedido com o que ela realmente ocupou.
    {
        const TilePtr& tAntes = g_map.getTile(pos);
        int creAntes = 0, nAntes = 0;
        std::string comp;
        if (tAntes) {
            nAntes = (int)tAntes->getThings().size();
            for (const ThingPtr& th : tAntes->getThings()) {
                if (th && th->isCreature()) creAntes++;
                if (comp.size() < 180)
                    comp += stdext::format("%s%u/p%d ",
                        (th && th->isCreature()) ? "CRE#" : "item",
                        (unsigned)(th ? th->getId() : 0), th ? th->getStackPriority() : -1);
            }
        }
        if (!thing) return;
        g_map.addThing(thing, pos, stackPos);
        if (thing->isCreature() && creAntes > 0) {
            const TilePtr& tDepois = g_map.getTile(pos);
            const int idxReal = tDepois ? tDepois->getThingStackPos(thing) : -1;
            const bool comJogador = m_localPlayer && tDepois
                                 && tDepois->getThingStackPos(m_localPlayer) >= 0;
            static int s_spawn = 0;
            if (++s_spawn <= 300 || (s_spawn % 50) == 0)
                g_logger.error(stdext::format(
                    "[SPAWN] #%d m=%u '%s' id=%u em %s | servidor pediu sp=%d, ficou em %d %s "
                    "| tile antes n=%d cre=%d [%s] | comJogador=%d",
                    s_spawn, s_msgCount,
                    thing->static_self_cast<Creature>()->getName().c_str(),
                    (unsigned)thing->getId(), stdext::to_string(pos).c_str(),
                    stackPos, idxReal,
                    (stackPos >= 0 && idxReal != stackPos) ? "<<< DIVERGIU" : "(ok)",
                    nAntes, creAntes, comp.c_str(), (int)comJogador));
        }
    }
    sdRec(pos, "6A add", stackPos, thing, sdBefore);

    // [MORTE] O registro que separa os dois caminhos de morte. Ver o bloco
    // [MORTE] no topo do arquivo.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && thing && !thing->isCreature()) {
        const bool cadaver = sdEhCadaver(thing);

        // "Veio 0x6C neste tile antes?" -- respondido pelo anel de historico, nao
        // por leitura manual do rastro [op]. dist=0 significa que o 0x6C foi a
        // mutacao imediatamente anterior DESTE tile.
        unsigned delSeq = 0, delId = 0;
        int delKind = 0;
        const int delDist = sdUltimoDel(pos, &delSeq, &delId, &delKind);

        if (cadaver) {
            if (sdCre) {
                s_morteComCriatura++;
                if (sdCre->getHealthPercent() == 0)
                    s_morteComCriaturaHp0++;
                sdCorpseAbre(pos, (unsigned)thing->getId(), sdCre);
            } else {
                s_morteSemCriatura++;
                if (delDist >= 0) {
                    s_morte6CAntes++;
                    if (delDist == 0)
                        s_morte6CMesmaMsg++;
                }
            }
        }

        // [BRILHO] O servidor poe um item por cima do cadaver ainda nao aberto
        // (o 4105 aparece empilhado sobre o 5997/5987 nos dumps de tile). No
        // client oficial isso brilha; aqui nao. Brilho persistente vem de
        // ANIMACAO (varias fases) ou de LUZ do proprio item -- se o .dat que
        // carregamos nao trouxer nenhuma das duas, o item existe no tile e e
        // desenhado estatico, sem efeito nenhum, que e exatamente o relato.
        //
        // Uma linha por id distinto (teto de 24) para nao repetir a cada corpo.
        {
            static std::set<unsigned> s_vistos;
            const unsigned iid = (unsigned)thing->getId();
            if (s_vistos.size() < 24 && s_vistos.insert(iid).second) {
                ThingType* tt = thing->rawGetThingType();
                const Light lz = tt->getLight();
                g_logger.error(stdext::format(
                    "[BRILHO] item=%u fases=%d camadas=%d luz=(int=%d,cor=%d) "
                    "animaSempre=%d lying=%d cont=%d",
                    iid, tt->getAnimationPhases(), tt->getLayers(),
                    (int)lz.intensity, (int)lz.color, (int)tt->isAnimateAlways(),
                    (int)thing->isLyingCorpse(), (int)thing->isContainer()));
            }
        }

        // Teto separado para as linhas interessantes (cadaver ou tile com
        // criatura) e para as banais, senao um chao cheio de loot consome a cota
        // e as mortes -- que sao raras -- nunca aparecem.
        static int s_m6a = 0, s_m6aPlano = 0;
        const bool interessante = cadaver || !!sdCre;
        if ((interessante && ++s_m6a <= 4000) || (!interessante && ++s_m6aPlano <= 4000)) {
            g_logger.error(stdext::format(
                "[MORTE] 6A m=%u op=%u pos=%s sp=%d item=%u cadaver=%d "
                "(lying=%d cont=%d pick=%d) | cre=%s nCre=%d | 6Canterior=%s | n:%d->%d",
                s_msgCount, s_opSeq, stdext::to_string(pos).c_str(), stackPos,
                (unsigned)thing->getId(), (int)cadaver,
                (int)thing->isLyingCorpse(), (int)thing->isContainer(),
                (int)thing->isPickupable(),
                sdCre ? stdext::format("CRE#%u'%s'hp%d@%d", (unsigned)sdCre->getId(),
                                       sdCre->getName().c_str(),
                                       (int)sdCre->getHealthPercent(), sdCreIdx).c_str()
                      : "nenhuma",
                sdNCre,
                delDist >= 0 ? stdext::format("sim dist=%d seq=%u %s%u", delDist, delSeq,
                                              delKind ? "CRE" : "item", delId).c_str()
                             : "NAO",
                sdBefore, sdTileSize(pos)));
        }
    }
}

void ProtocolGame::parseTileTransformThing(const InputMessagePtr& msg)
{
    // Miracle opcode 0x6B (FUN_00583a60): getMappedThing + one thing.
    // Confirmado identico no RubinOT: a tabela de salto 0x140514c24 manda o
    // 0x6B para FUN_14051e720, cujo simbolo de erro e literalmente
    // "?parseTileTransformThing@ProtocolGame@@..." -- getMappedThing, depois
    // getThing, e se o primeiro for nulo o binario tambem DESCARTA o novo
    // thing. Ou seja: o consumo de bytes esta certo e a divergencia nasce
    // antes, em outra operacao daquele tile.
    ThingPtr thing = getMappedThing(msg);
    ThingPtr newThing = getThing(msg);

    if (!thing) {
        // [STACKDBG-HIST] o que o servidor queria por ali. Sem isto o log so
        // diz "no thing" e nao da para saber se o thing que falta na pilha do
        // client e item ou criatura -- que e o dado que separa "nunca foi
        // adicionado" (item de loot) de "foi removido a mais" (criatura).
        const Position mp = s_lastMappedPos;
        const int sp = s_lastMappedStackpos;
        MIRACLE_THROTTLE_LOG(stdext::format(
            "[STACKDBG] 6B semAlvo pos=%s sp=%d n=%d novoThing=%s%u",
            stdext::to_string(mp).c_str(), sp, sdTileSize(mp),
            (newThing && newThing->isCreature()) ? "CRE" : "item",
            (unsigned)(newThing ? newThing->getId() : 0)));

        // [RECUPERA] REINTRODUCAO DE CRIATURA -- o pacote de auto-conserto do
        // proprio servidor, que estavamos jogando fora.
        //
        // Medido em 06/08 (linha 2863 do log da sessao 12:28): o Winter Wolf
        // 1610897145 ficou fantasma (copia fora do tile, hp=100, mudo) e o
        // servidor mandou um 0x6B com o REGISTRO COMPLETO da criatura na
        // posicao verdadeira dela:
        //   "6B semAlvo pos=32290 31062 7 sp=2 n=1 novoThing=CRE1610897145"
        // A cura de baixo recusou (sp=2 != n=1) e a reintroducao foi PERDIDA.
        // Mais tarde um outro 6B caiu no caso sp==n, a cura re-ancorou o lobo
        // em 32299 31062 -- e ele MORREU NORMALMENTE la, com sangue e corpo.
        // Ou seja: aceitar a reintroducao conserta o fantasma na hora; recusar
        // o condena ate a proxima coincidencia.
        //
        // Quando o newThing e uma CRIATURA, inserir aqui nao e "inventar
        // posicao": o servidor acabou de afirmar onde ela esta. O addThing
        // re-ancora (o guarda [B-DETACH] a tira do tile velho, se houver) e o
        // TILE-CLAMP trata indice alem do tamanho, com log. Fica de fora o
        // local player -- re-ancorar a camera por um pacote de tile e outro
        // problema, e nenhum caso medido o envolve.
        // [REANCORA-EU] (23/09/2026) O jogador local DEIXOU de ser excluido.
        //
        // O comentario acima dizia "nenhum caso medido o envolve". Agora ha, e
        // e o que pinta o mapa de preto. Medido na sessao mudz08au:
        //   10:55:58 [TALK-POS] fala minha em 32295 31077 mas eu estou em
        //            32290 31067 (delta +5,+10) -- e repetiu as 10:56:32 e
        //            10:57:54, delta CONSTANTE por 2min18s;
        //   10:58:16 [CENTRO-SEGUE] centro 32290 31067 -> jogador 32295 31077.
        // Com viewport de 15x11, olhar 10 tiles fora e olhar para onde o
        // servidor nunca descreveu: preto.
        //
        // O que resgatou aquela sessao foi ACIDENTE. Um 0x6B trouxe o registro
        // completo do proprio jogador na posicao verdadeira; este ramo recusou
        // por causa da exclusao, e o pacote so nao se perdeu porque caiu na
        // auto-cura de baixo, que exige sp == n -- e naquele instante o tile
        // tinha n=2 e o servidor citou sp=2. Coincidencia. Sem ela o jogador
        // ficaria cego ate o proximo 0x6B com o tamanho certo.
        //
        // Aceitar aqui nao e adivinhar: o servidor acabou de afirmar onde o
        // jogador esta, com o registro completo dele. A trava e o TAMANHO do
        // salto -- so entra quando o client esta a mais de 2 tiles (ou noutro
        // andar) do que o servidor afirma. Passo normal e 1 tile e a predicao
        // de caminhada erra no maximo 1-2 transitoriamente; deixar esses casos
        // para a maquinaria de walk evita briga entre os dois.
        const bool souEu = newThing && newThing->isLocalPlayer();
        bool saltoGrande = false;
        Position pjAntes;
        if (souEu && m_localPlayer && mp.isValid()) {
            pjAntes = m_localPlayer->getPosition();
            saltoGrande = pjAntes.isValid()
                && (pjAntes.z != mp.z
                    || std::abs((int)pjAntes.x - (int)mp.x) > 2
                    || std::abs((int)pjAntes.y - (int)mp.y) > 2);
        }
        if (newThing && newThing->isCreature() && (!souEu || saltoGrande) &&
            g_game.getFeature(Otc::GameRubinotProtocol) && !s_lastMappedById &&
            mp.isValid() && sp >= 0) {
            if (souEu) {
                // Sem teto: e raro por construcao (so salto > 2 tiles) e e o
                // evento que explica tela preta. Perder a linha por cota seria
                // perder exatamente o que se quer medir.
                static int s_eu = 0;
                g_logger.error(stdext::format(
                    "[REANCORA-EU] #%d 6B trouxe o proprio jogador: client tinha %s, "
                    "servidor afirma %s (delta %+d,%+d,%+d) sp=%d tile n=%d -- reancorando",
                    ++s_eu, stdext::to_string(pjAntes).c_str(),
                    stdext::to_string(mp).c_str(),
                    (int)mp.x - (int)pjAntes.x, (int)mp.y - (int)pjAntes.y,
                    (int)mp.z - (int)pjAntes.z, sp, sdTileSize(mp)));
            }
            static int s_reintro = 0;
            if (!souEu && (++s_reintro <= 40 || (s_reintro % 200) == 0))
                g_logger.error(stdext::format(
                    "[RECUPERA] #%d 6B reintroducao: CRE#%u'%s' aceita em %s sp=%d "
                    "(tile tinha n=%d; antes era descartada)",
                    s_reintro, (unsigned)newThing->getId(),
                    newThing->static_self_cast<Creature>()->getName().c_str(),
                    stdext::to_string(mp).c_str(), sp, sdTileSize(mp)));
            const int sdBefore = sdTileSize(mp);
            g_map.addThing(newThing, mp, std::min(sp, sdTileSize(mp)));
            sdRec(mp, "6B reintro", sp, newThing, sdBefore);
            return;
        }

        // AUTO-CURA (so no RubinOT, so no caso exato medido): quando o indice
        // citado e igual ao tamanho do tile, o servidor esta falando do indice
        // de APPEND -- a pilha do client tem exatamente um thing a menos.
        // Inserir ali devolve o tamanho certo e RE-ALINHA o tile; sem isto o
        // tile fica curto para sempre e todo (pos, stackpos) seguinte dele
        // erra o alvo. Restrito a sp == n para nunca inventar posicao.
        // [RECUPERA] TRAVA ANTI-DUPLICATA. A auto-cura acima esta ATIVA e ja
        // causou dano medido: em 2 das 4 vezes que rodou no log ela inseriu um
        // id que JA estava no tile --
        //   "6B cura pos=32277 31058 7 sp=3 tile=n=4 [... 2:item5997/p5 3:item5997/p5]"
        //   "6B cura pos=32293 31061 7 sp=4 tile=n=5 [... 3:item6074/p5 4:item6074/p5]"
        // ou seja, DOIS cadaveres 'dead wolf' / 'dead mammoth' no mesmo tile. O
        // tamanho da pilha ate "bate" com o do servidor depois disso, o que faz
        // a cura parecer certa, mas o conteudo fica errado e o tile passa a
        // mentir para todo (pos, stackpos) seguinte. Note que a premissa da
        // cura -- "falta UM thing no topo" -- e falsa nesses dois casos: o que
        // falta esta no MEIO (o indice do servidor e de criatura, nao de item).
        // Recusar quando o id ja existe no tile so pode evitar dano: no caso em
        // que a cura estava certa o id ainda nao estava la.
        bool curaDuplicaria = false;
        if (newThing) {
            const TilePtr& ct = g_map.getTile(mp);
            if (ct) {
                for (const ThingPtr& t : ct->getThings())
                    if (t && t->getId() == newThing->getId() && t->isItem() == newThing->isItem()) {
                        curaDuplicaria = true;
                        break;
                    }
            }
        }
        if (curaDuplicaria) {
            s_recCuraDuplicada++;
            MIRACLE_THROTTLE_LOG(stdext::format(
                "[RECUPERA] 6B cura RECUSADA (duplicaria id=%u) pos=%s sp=%d tile=%s",
                (unsigned)newThing->getId(), stdext::to_string(mp).c_str(), sp,
                sdDumpTile(mp).c_str()));
        }

        if (newThing && !curaDuplicaria && g_game.getFeature(Otc::GameRubinotProtocol) &&
            !s_lastMappedById && sp >= 0 && sp == sdTileSize(mp)) {
            const int sdBefore = sdTileSize(mp);
            g_map.addThing(newThing, mp, sp);
            sdRec(mp, "6B cura", sp, newThing, sdBefore);
            MIRACLE_THROTTLE_LOG(stdext::format(
                "[STACKDBG] 6B cura pos=%s sp=%d tile=%s",
                stdext::to_string(mp).c_str(), sp, sdDumpTile(mp).c_str()));
            return;
        }

        g_logger.traceError("no thing");
        return;
    }

    // [RECUPERA-CORPO] O 0x6B de decay (corpo fresco -> corpo podre) as vezes
    // chega depois que o client ja devia ter removido a criatura, mas nao
    // removeu -- o 0x6C que faria isso nunca chegou, ou chegou e tirou OUTRA
    // coisa do tile por indice errado (ver [DEL] acima). O client fica com uma
    // criatura fantasma sentada no indice antigo, e como o 0x6B so cita indice
    // (nunca id, quando o alvo e item), ele acaba trocando o FANTASMA por item
    // novo em vez de trocar o CADAVER de verdade -- que fica intocado no tile,
    // apontando pra um id que o servidor ja abandonou. E disso que vem "corpo
    // nao abre, sai e volta resolve": o baú que o jogador clica (o cadaver
    // antigo) nunca recebeu a atualizacao que o servidor mandou.
    //
    // DIFERENTE da tentativa de 08/08 (ver [IDENT-6B] logo abaixo, revertida
    // por FABRICAR FANTASMA): aquela confiava no INDICE que o proprio pacote
    // citava -- que so vale se a pilha do client estiver alinhada, e nao
    // estava. Aqui a fonte da posicao e outra: o id do item do cadaver,
    // guardado no instante em que ele nasceu (sdCorpseAbre, no 0x6A),
    // correlacionado por ID DE CRIATURA -- o MESMO criterio que sdCorpseFecha
    // ja usa hoje com sucesso ("A busca e por ID DE CRIATURA, nao por tile, de
    // proposito"). Se o cadaver de verdade ainda estiver no tile, o 6B decai
    // ELE, nao o fantasma. Se nao achar (cadaver ja saiu, pego, etc.), cai sem
    // fazer nada e o caminho normal roda como sempre rodou -- sem regressao.
    if (thing->isCreature() && newThing && !newThing->isCreature()) {
        const SdCorpse* corpseAberto = sdCorpseAbertoPara((unsigned)thing->getId());
        if (corpseAberto) {
            const TilePtr& corpseTile = g_map.getTile(corpseAberto->pos);
            ThingPtr corpseThing;
            if (corpseTile) {
                for (const ThingPtr& t : corpseTile->getThings()) {
                    if (t && !t->isCreature() && t->getId() == corpseAberto->itemId) {
                        corpseThing = t;
                        break;
                    }
                }
            }
            if (corpseThing) {
                const Position cpos = corpseThing->getPosition();
                const int csp = corpseThing->getStackPos();
                static int s_rc = 0;
                if (++s_rc <= 200 || (s_rc % 100) == 0)
                    g_logger.error(stdext::format(
                        "[RECUPERA-CORPO] #%d 6B redirecionado: fantasma CRE#%u'%s' em %s[%d] "
                        "ignorado, decaindo cadaver real item=%u em %s[%d]",
                        s_rc, (unsigned)thing->getId(),
                        thing->static_self_cast<Creature>()->getName().c_str(),
                        stdext::to_string(thing->getPosition()).c_str(), thing->getStackPos(),
                        corpseAberto->itemId, stdext::to_string(cpos).c_str(), csp));
                // NAO remover o fantasma daqui. Tentei isso na primeira versao
                // deste fix e criou um problema NOVO: o servidor conta essa
                // transformacao como UM swap (item velho -> item novo), tamanho
                // do tile inalterado do lado dele. Remover o fantasma ALEM do
                // swap encolhe o tile do client em 1 a mais do que o servidor
                // espera -- e o proximo pacote endereçado aquele tile erra o
                // indice ([TILE-CLAMP]), o que travou o proximo cadaver (medido:
                // Mammoth abriu por sorte, Rotworm nao abriu). O fantasma ja fica
                // escondido do desenho de qualquer jeito (fantasmaNota() em
                // tile.cpp filtra por isDead()/isRemoved()/posInvalida) -- deixar
                // ele no m_things nao cria bug visual novo, e mante-lo la e o que
                // mantem o tamanho do tile simetrico ao que o servidor pensa.
                if (!g_map.removeThing(corpseThing)) {
                    g_logger.traceError("[RECUPERA-CORPO] nao consegui remover o cadaver real");
                    return;
                }
                const int sdBefore = sdTileSize(cpos);
                g_map.addThing(newThing, cpos, csp);
                sdRec(cpos, "6B corpo-real", csp, newThing, sdBefore);
                sdCorpseFecha((unsigned)thing->getId(), nullptr, nullptr);
                return;
            }
        }
    }

    Position pos = thing->getPosition();
    int stackpos = thing->getStackPos();

    // [RECUPERA] O 0x6B usava a posicao/indice guardados DENTRO do thing para
    // decidir onde por o substituto. Quando o m_position do thing esta
    // defasado, isso poe o novo thing -- que na morte de um monstro e o CORPO
    // com o loot -- num tile ERRADO, e sem uma linha de log: getStackPos() so
    // reclama ("got a thing with invalid stackpos") quando o tile velho nem
    // existe mais; quando ele existe, o corpo simplesmente nasce no lugar
    // errado. E a descricao literal do sintoma: "quando libera o corpo que esta
    // preso as vezes aparece um sqm ao lado".
    //
    // s_lastMappedPos/s_lastMappedStackpos sao o que o SERVIDOR acabou de citar
    // e foi de la que getMappedThing tirou este thing -- entao no caso saudavel
    // os dois pares sao identicos e isto e no-op. So diverge quando a copia
    // interna esta errada, e ai o valor do servidor e o unico correto.
    if (!s_lastMappedById && s_lastMappedPos.isValid()) {
        const TilePtr& cited = g_map.getTile(s_lastMappedPos);
        const int citedIdx = cited ? cited->getThingStackPos(thing) : -1;
        if (citedIdx >= 0 && (!(pos == s_lastMappedPos) || stackpos != citedIdx)) {
            s_recPos6BCorrigida++;
            static int s_p6b = 0;
            if (++s_p6b <= 40 || (s_p6b % 200) == 0)
                g_logger.error(stdext::format(
                    "[RECUPERA] #%d 6B posicao corrigida: thing dizia %s[%d], servidor citou %s[%d] "
                    "-> novoThing id=%u vai para o tile CITADO",
                    s_p6b, stdext::to_string(pos).c_str(), stackpos,
                    stdext::to_string(s_lastMappedPos).c_str(), citedIdx,
                    (unsigned)(newThing ? newThing->getId() : 0)));
            pos = s_lastMappedPos;
            stackpos = citedIdx;
        }
    }

    // [IDENT-6B] O PACOTE SE CONTRADIZ -- recusar, sem apagar nada.
    //
    // O 0x6B carrega a IDENTIDADE do thing novo. Quando esse registro e uma
    // CRIATURA e o indice citado resolveu para OUTRA criatura, o proprio pacote
    // prova que o indice esta errado. Nao e tempo, nao e silencio, nao e
    // repeticao -- e contradicao interna, dentro de uma unica mensagem.
    //
    // Medido no log: 159 ocorrencias, 107 delas com a vitima VIVA (hp>0) e 42
    // envolvendo o proprio jogador. Cada uma fazia DUAS coisas destrutivas de
    // uma vez: apagava do mapa uma criatura que o servidor nunca mandou apagar
    // (o sintoma "a criatura que eu ataco some") e re-ancorava outra num indice
    // que o client acabou de provar que nao sabe resolver (o sintoma "eu virei
    // ela e o walk emborca" -- 42 casos com o jogador).
    //
    // Por que recusar nao perde informacao: o unico produtor de "0x6B com
    // registro de criatura" em servidor base TFS/Canary e o sendCreatureTurn,
    // que sempre manda o id da criatura que esta naquele stackpos -- entao
    // newThing != thing significa erro de indice, sempre. E o conteudo do
    // registro (direcao, vida, outfit, passable) JA foi aplicado dentro de
    // getCreature antes de chegar aqui.
    //
    // Por que passa na regra dura: recusar nao remove nem insere nada. O pior
    // caso e o tile ficar como estava um microssegundo antes. E impossivel
    // atingir criatura viva porque nenhuma operacao e executada.
    if (thing && thing->isCreature() && newThing && newThing->isCreature()
        && newThing.get() != thing.get()) {
        s_x6bIdentidade++;
        static int s_i6b = 0;
        if (++s_i6b <= 200 || (s_i6b % 100) == 0)
            g_logger.error(stdext::format(
                "[IDENT-6B] #%d RECUSADO m=%u pos=%s sp=%d | indice resolveu "
                "CRE#%u'%s'hp%d mas o registro e CRE#%u'%s' | tile=%s",
                s_i6b, s_msgCount, stdext::to_string(s_lastMappedPos).c_str(),
                s_lastMappedStackpos,
                (unsigned)thing->getId(),
                thing->static_self_cast<Creature>()->getName().c_str(),
                (int)thing->static_self_cast<Creature>()->getHealthPercent(),
                (unsigned)newThing->getId(),
                newThing->static_self_cast<Creature>()->getName().c_str(),
                sdDumpTile(s_lastMappedPos).c_str()));

        // CORRIGIR A ANCORAGEM, sem apagar ninguem.
        //
        // Recusar e voltar (o que esta funcao fazia ate agora) evitava o pior --
        // o ramo original apagava do mapa uma criatura VIVA, 107 casos medidos --
        // mas deixava a criatura ERRADA ancorada naquele lugar. Sintoma exato
        // relatado pelo usuario: o "look" responde Polar Bear e a tela desenha
        // Winter Wolf; o client mira o lobo que nao esta ali, o servidor recusa
        // com 0xA3 (600+ cancelamentos para o MESMO id numa sessao) e o alvo
        // salta fora, enquanto o urso real continua atacando.
        //
        // O servidor NOMEOU quem esta naquele (posicao, indice): newThing. Essa
        // e informacao autoritativa e chega dentro do proprio pacote -- nao e
        // heuristica, nao e tempo, nao e silencio. Entao ancoramos newThing ali.
        //
        // O que NAO fazemos e remover 'thing': ela pode estar viva em outro
        // lugar, e apaga-la foi o erro do codigo original. Se ela realmente
        // saiu, o proprio servidor manda a remocao dela; se nao saiu, os
        // pacotes dela continuam funcionando. Este ramo so ADICIONA a criatura
        // certa no lugar certo -- e impossivel ele apagar criatura viva porque
        // ele nao remove nada.
        // REVERTIDO 08/08 16:2x -- A ANCORAGEM CRIAVA FANTASMA.
        //
        // Eu tinha posto aqui um addThing(newThing, s_lastMappedPos,
        // s_lastMappedStackpos) para "aceitar o que o servidor nomeia". Medido
        // logo depois: [IDENT-6B]=3 ancoragens e um [PRESA] cujo ultimoToque foi
        // exatamente op=0x6b -- ou seja a criatura que virou fantasma foi
        // colocada ali por ESTA linha. O usuario descreveu o mesmo:
        // "comecou bem dando dano e depois parou".
        //
        // O erro de raciocinio: o pacote nomeia a criatura, mas o INDICE dele so
        // vale se a pilha do client estiver alinhada -- e este ramo so existe
        // porque ela NAO esta. Usar o indice de um tile cuja resolucao acabou de
        // falhar e teleportar a criatura para um lugar arbitrario.
        //
        // Volta a so RECUSAR: nao remove, nao insere, nao move. O pior caso e o
        // tile continuar como estava. Fica em aberto o sintoma de "o look diz
        // um monstro e a tela mostra outro", que e menos grave que fabricar
        // fantasma.
        return;
    }

    if (!g_map.removeThing(thing)) {
        // Mesmo mecanismo do 0x6D: o thing esta na lista do tile citado mas seu
        // m_position aponta para outro lugar, entao Map::removeThing procurou no
        // tile errado. O 'return' antigo descartava o corpo E deixava o thing
        // preso naquele indice para sempre.
        if (!s_lastMappedById && sdDetachFromCitedTile(thing, s_lastMappedPos)) {
            s_recDestrava6B++;
            static int s_d6b = 0;
            if (++s_d6b <= 40 || (s_d6b % 200) == 0)
                g_logger.error(stdext::format(
                    "[RECUPERA] #%d 6B destravou id=%u preso em %s (m_position=%s, tile %s)",
                    s_d6b, (unsigned)thing->getId(), stdext::to_string(s_lastMappedPos).c_str(),
                    stdext::to_string(thing->getPosition()).c_str(),
                    g_map.getTile(thing->getPosition()) ? "existe" : "NAO EXISTE"));
        } else {
            g_logger.traceError("unable to remove thing");
            return;
        }
    } else if (!s_lastMappedById && !(thing->getPosition() == s_lastMappedPos)) {
        // Map::removeThing tirou o thing do tile do m_position -- mas ele veio
        // do tile CITADO, que e outro. Se ele estava listado nos dois, o antigo
        // continuaria ali e o substituto entraria por cima: dois things no
        // mesmo indice logico. Cenario nao observado no log, mas custa uma
        // busca e o contrario custa um tile corrompido em silencio.
        if (sdDetachFromCitedTile(thing, s_lastMappedPos))
            s_recDestrava6B++;
    }

    // [MORTE] Quem foi substituido, medido ANTES do addThing.
    const bool sdEraCre = thing->isCreature();
    std::string sdCreNome;
    unsigned sdCreIdAntigo = 0;
    int sdCreHpAntigo = -1;
    if (sdEraCre) {
        CreaturePtr c = thing->static_self_cast<Creature>();
        sdCreNome     = c->getName();
        sdCreIdAntigo = (unsigned)c->getId();
        sdCreHpAntigo = (int)c->getHealthPercent();
    }

    const int sdBefore = sdTileSize(pos);
    g_map.addThing(newThing, pos, stackpos);
    sdRec(pos, "6B xform", stackpos, newThing, sdBefore);

    // [MORTE] O SEGUNDO CAMINHO, se ele existir, mora aqui. O 0x6B substitui o
    // thing de (pos, stackpos) por outro -- entao "criatura vira cadaver" cabe
    // num unico pacote e nenhum 0x6C precisa ser mandado. Isso responderia a
    // pergunta inteira: nao ha um caminho que "esquece" o 0x6C, ha um caminho
    // que nao precisa dele.
    //
    // Aqui a criatura E removida do mapa (o removeThing acima), entao este
    // caminho por si so NAO gera fantasma. Se ele aparecer no log junto com
    // fantasmas, o problema nao e o caminho e sim o removeThing daquele caso.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && newThing) {
        const bool cadaver = sdEhCadaver(newThing);
        if (cadaver) {
            if (sdEraCre) {
                s_morte6BCreParaCadaver++;
                // Se essa criatura tinha um cadaver aberto de um 0x6A anterior,
                // isto tambem a resolve -- ela saiu do mapa, so que por 0x6B.
                sdCorpseFecha(sdCreIdAntigo, nullptr, nullptr);
            } else {
                s_morte6BItemParaCadaver++;
            }
        }
        static int s_m6b = 0;
        if ((cadaver || sdEraCre) && ++s_m6b <= 4000)
            g_logger.error(stdext::format(
                "[MORTE] 6B m=%u op=%u pos=%s sp=%d trocou %s por item=%u cadaver=%d "
                "(lying=%d cont=%d pick=%d) | n:%d->%d | %s",
                s_msgCount, s_opSeq, stdext::to_string(pos).c_str(), stackpos,
                sdEraCre ? stdext::format("CRE#%u'%s'hp%d", sdCreIdAntigo,
                                          sdCreNome.c_str(), sdCreHpAntigo).c_str()
                         : stdext::format("item%u", (unsigned)thing->getId()).c_str(),
                (unsigned)newThing->getId(), (int)cadaver,
                (int)newThing->isLyingCorpse(), (int)newThing->isContainer(),
                (int)newThing->isPickupable(),
                sdBefore, sdTileSize(pos), sdDumpTile(pos).c_str()));
    }
}

void ProtocolGame::parseTileRemoveThing(const InputMessagePtr& msg)
{
    ThingPtr thing = getMappedThing(msg);

    // [REANCORA-6C] A ASSIMETRIA QUE DEIXAVA O MONSTRO MORTO NA TELA.
    //
    // O 0x6D ja sabia reencontrar uma criatura que o PROPRIO client despejou
    // por aware range (ver o laco sobre dbgUnawareEvicted em
    // parseCreatureMove). O 0x6C NAO sabia: ele logava "no thing" e desistia.
    //
    // O efeito e exatamente o sintoma relatado -- o monstro despejado continua
    // ANDANDO normal (o 0x6D o reancora a cada passo) mas quando MORRE o 0x6C
    // nao acha ninguem, a criatura nunca sai da pilha, e fica desenhada para
    // sempre com hp=100. E por isso que [FANTASMA] da 0: do ponto de vista do
    // client ela e uma criatura valida, viva, num tile -- ninguem nunca lhe
    // contou que morreu.
    //
    // Medido: 'Winter Wolf' id=1610733833 aparece no [UNAWARE-RM] (despejada
    // em 32249 31065 5, central 32249 31075 5) e logo depois no [PRESA] com
    // hp=100 e "ultimoToque=A op=0x6d" -- ou seja, o servidor continuava
    // movendo ela, e o client continuava aplicando o movimento; so a morte se
    // perdia.
    //
    // As travas sao as mesmas do 0x6D, pelos mesmos motivos:
    //   - candidata UNICA (com 2+ nao da para saber qual e, e remover a errada
    //     e pior do que nao remover);
    //   - so criatura que o proprio client despejou (esta em m_unawareEvicted);
    //   - nunca o jogador local;
    //   - nunca uma que ja esta removida ou com disappear pendente;
    //   - se ela ja voltou para a pilha de algum tile, nao e orfa: deixa o
    //     fluxo normal seguir.
    if (!thing && g_game.getFeature(Otc::GameRubinotProtocol)) {
        CreaturePtr cand;
        int n = 0;
        // NAO exigir que a criatura esteja FORA de tile. Esse guarda (que eu
        // tinha posto na primeira versao) rejeitava exatamente o caso real:
        // medido na sessao msnanra2, REANCORA-6C=0 com "no thing"=3 -- os tres
        // 0x6C que falharam tinham candidata, mas ela ja havia sido recolocada
        // num tile pelo 0x6D. Fluxo completo:
        //   1. aware range despeja a criatura (sai do tile, posicao invalida)
        //   2. servidor manda 0x6D -> a reancoragem do 0x6D a poe de volta
        //   3. ela fica num tile, viva, hp=100
        //   4. o 0x6C da morte cita um indice que nao corresponde -> "no thing"
        //      -> e o meu guarda pulava ela por estar "de volta em um tile"
        //
        // O criterio certo e a POSICAO: se a criatura despejada esta no tile
        // que o servidor acabou de citar, ela e quem ele quer remover -- o que
        // falhou foi so o indice. Estar ou nao na pilha e irrelevante aqui.
        for (uint32 evictId : g_map.dbgUnawareEvicted()) {
            const CreaturePtr c = sdCriaturaPorId(evictId);
            if (!c || c == m_localPlayer) continue;
            if (c->isRemoved() || c->hasPendingDisappear()) continue;
            const Position cp = c->getPosition();
            if (!cp.isValid()) continue;
            if (cp != s_lastMappedPos) continue;   // tem que ser o tile citado
            cand = c; n++;
            if (n > 1) break;
        }
        if (n == 1 && cand) {
            static int s_r6c = 0;
            if (++s_r6c <= 40 || (s_r6c % 200) == 0)
                g_logger.error(stdext::format(
                    "[REANCORA-6C] #%d 0x6C nao achou nada em %s[%d]; reancorando a "
                    "despejada CRE#%u'%s' hp=%d (a morte dela chegaria a se perder)",
                    s_r6c, stdext::to_string(s_lastMappedPos).c_str(), s_lastMappedStackpos,
                    (unsigned)cand->getId(), cand->getName().c_str(),
                    (int)cand->getHealthPercent()));
            thing = cand;
        }
    }

    if (!thing) {
        g_logger.traceError("no thing");
        return;
    }

    const Position sdPos = thing->getPosition();
    const int sdSp = s_lastMappedStackpos;
    const int sdBefore = sdTileSize(sdPos);

    // [DEL] O 0x6C nao gera erro nenhum quando remove a coisa ERRADA -- ele tira
    // o que estiver no indice citado, seja o que for. Se a ordem da pilha do
    // client diferir da do servidor, "remova o indice N" tira um item em vez da
    // criatura morta: o corpo aparece, a criatura fica de pe segurando o alvo, e
    // o log fica limpo. Foi exatamente o quadro medido (0 falhas, bug na tela).
    // Registrar O QUE saiu, e se sobrou criatura no tile, decide isso.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && !thing->isCreature()) {
        const int creIdx = sdFirstCreatureIndex(sdPos);
        if (creIdx >= 0) {
            static int s_del = 0;
            if (++s_del <= 40 || (s_del % 200) == 0)
                g_logger.error(stdext::format(
                    "[DEL] #%d 0x6C pos=%s sp=%d removeu ITEM id=%u mas o tile TEM criatura no indice %d | %s",
                    s_del, stdext::to_string(sdPos).c_str(), sdSp,
                    (unsigned)thing->getId(), creIdx, sdDumpTile(sdPos).c_str()));
        }

        // [DEL-RECUPERA] O indice citado nao e confiavel aqui (pilha divergida --
        // ver nota acima). Em vez de adivinhar pelo TIPO do item (poca, escombro,
        // seja o que for -- isso muda de area de hunting pra area de hunting),
        // uso a MESMA correlacao por ID DE CRIATURA que o 0x6B ja usa com sucesso
        // (sdCorpseAbertoPara, ver parseTileTransformThing): se alguma criatura
        // que sobrou no tile ja tem um cadaver aberto esperando por ela -- isto e,
        // este client ja viu o 0x6A dela virar corpo antes -- e evidencia medida
        // de que ESTA criatura e quem o 0x6C queria tirar, nao o item no indice
        // errado. Sem essa evidencia, nao mexo em nada (nao adivinho).
        //
        // Troco 'thing' aqui e deixo o resto da funcao (cancelamento de alvo,
        // fechamento do cadaver, remocao de fato la embaixo) rodar sem duplicar
        // logica -- e assim so UM thing sai do tile, do jeito que o servidor
        // mandou (1 remocao == 1 a menos, dos dois lados).
        const TilePtr& tile = g_map.getTile(sdPos);
        if (tile) {
            for (const ThingPtr& t : tile->getThings()) {
                if (!t || !t->isCreature())
                    continue;
                CreaturePtr stuckCre = t->static_self_cast<Creature>();
                if (!sdCorpseAbertoPara((unsigned)stuckCre->getId()))
                    continue;
                static int s_delRec = 0;
                if (++s_delRec <= 40 || (s_delRec % 200) == 0)
                    g_logger.error(stdext::format(
                        "[DEL-RECUPERA] #%d 6C mirava item id=%u no indice %d, mas troquei pela "
                        "criatura presa CRE#%u'%s' (ja tem cadaver aberto esperando por ela)",
                        s_delRec, (unsigned)thing->getId(), sdSp,
                        (unsigned)stuckCre->getId(), stuckCre->getName().c_str()));
                thing = stuckCre;
                break;
            }
        }
    }

    // [MORTE] O outro lado do par. Todo 0x6C que tira uma CRIATURA e um
    // candidato a metade "limpa" de uma morte. Se ha cadaver aberto esperando
    // por essa criatura, o atraso em mensagens fecha a duvida: atraso 0 = o par
    // 6A+6C veio na mesma mensagem (caminho A, so que com o corpo na frente);
    // atraso alto = o servidor demorou, e nesse intervalo a criatura ficou
    // visivelmente de pe em cima do proprio corpo.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && thing->isCreature()) {
        CreaturePtr cre = thing->static_self_cast<Creature>();

        // [ALVO] "as vezes o target fica preso na criatura que morre".
        //
        // Nada no core cancelava o alvo quando a PROPRIA criatura alvejada sai
        // do mapa: o cancelamento dependia inteiramente do 0xA3 do servidor. E o
        // 0xA3 tem uma condicao de sequencia (processAttackCancel so cancela se
        // "seq == 0 || m_seq == seq"), entao basta ele nao chegar, chegar com
        // outro seq, ou chegar antes -- e o alvo sobrevive a propria criatura.
        // Medido nesta sessao: [ALVO]=0 em 3 pacotes 0xA3, ou seja o core nunca
        // viu um 0xA3 com alvo ativo, e mesmo assim o usuario via o alvo preso.
        //
        // Este cancelamento nao depende do servidor e nao pode errar: a criatura
        // que o servidor acabou de mandar remover nao existe mais, logo nao pode
        // continuar sendo alvo. cancelAttack() e local (attack(nullptr, true)
        // nao manda pacote) e dispara onAttackingCreatureChange, que e o evento
        // que o modules/game_battle usa para chamar hideStaticSquare -- ou seja,
        // limpa junto o quadrado vermelho, que e desenhado so pelo Lua.
        if (g_game.getAttackingCreature() == cre) {
            static int s_alvoMorto = 0;
            if (++s_alvoMorto <= 40 || (s_alvoMorto % 100) == 0)
                g_logger.error(stdext::format(
                    "[ALVO] #%d 0x6C removeu a criatura ALVEJADA CRE#%u'%s' hp=%d "
                    "-> cancelando o alvo no client (o 0xA3 do servidor nao resolveu)",
                    s_alvoMorto, (unsigned)cre->getId(), cre->getName().c_str(),
                    (int)cre->getHealthPercent()));
            // NUNCA cancelar aqui dentro. Game::attack(nullptr, true) chama
            // m_localPlayer->stopAutoWalk() e dispara evento de Lua -- rodar
            // isso NO MEIO do parse de um pacote mexe no estado de caminhada do
            // jogador enquanto a mensagem ainda esta sendo lida. Foi exatamente
            // o que aconteceu na primeira versao desta correcao: o personagem
            // sumiu da tela e a camera ficou num sqm diferente do renderizado.
            //
            // Adiado para o proximo ciclo do dispatcher, ja fora do parse, e
            // com a condicao reavaliada la: so cancela se o alvo daquele momento
            // estiver mesmo removido. Assim um alvo novo, escolhido entre o
            // pacote e o tick, nao e derrubado por engano.
            g_dispatcher.addEvent([] {
                const CreaturePtr alvo = g_game.getAttackingCreature();
                if (alvo && alvo->isRemoved())
                    g_game.cancelAttack();
            });
        }
        // De proposito NAO mexo no follow aqui: cancelFollow() e follow(nullptr),
        // que MANDA um pacote ao servidor. Cancelar o ataque e local e nao muda
        // nada do lado de la; mandar um follow nao pedido seria trafego novo num
        // sintoma que nem foi relatado. Se o follow tambem travar, e um caso
        // separado e com um risco diferente.

        Position corpsePos;
        unsigned corpseItem = 0;
        const int atraso = sdCorpseFecha((unsigned)cre->getId(), &corpsePos, &corpseItem);
        static int s_mdel = 0;
        if (++s_mdel <= 4000)
            g_logger.error(stdext::format(
                "[MORTE] 6C m=%u op=%u pos=%s sp=%d tirou CRE#%u'%s' hp=%d | cadaverAberto=%s | %s",
                s_msgCount, s_opSeq, stdext::to_string(sdPos).c_str(), sdSp,
                (unsigned)cre->getId(), cre->getName().c_str(),
                (int)cre->getHealthPercent(),
                atraso >= 0
                    ? stdext::format("SIM item=%u em %s%s atrasoMsgs=%d", corpseItem,
                                     stdext::to_string(corpsePos).c_str(),
                                     (corpsePos == sdPos) ? "" : " (OUTRO TILE)",
                                     atraso).c_str()
                    : "nao",
                sdDumpTile(sdPos).c_str()));
    }

    if (!g_map.removeThing(thing)) {
        // [RECUPERA] Mesmo mecanismo do 0x6B/0x6D: o thing veio da lista do tile
        // citado, mas seu m_position aponta para outro lugar, entao
        // Map::removeThing (que olha thing->getTile()) procurou no tile errado.
        // O 0x6C nao tinha nem o 'return' -- ele so logava e seguia, deixando o
        // thing preso na lista daquele tile PARA SEMPRE, ocupando um indice.
        // Aqui isso e desfeito. So remove o thing que o proprio servidor mandou
        // remover: nao ha como apagar corpo ou loot que o servidor nao citou.
        if (!s_lastMappedById && sdDetachFromCitedTile(thing, s_lastMappedPos)) {
            s_recDestrava6C++;
            static int s_d6c = 0;
            if (++s_d6c <= 40 || (s_d6c % 200) == 0)
                g_logger.error(stdext::format(
                    "[RECUPERA] #%d 6C destravou id=%u preso em %s (m_position=%s, tile %s)",
                    s_d6c, (unsigned)thing->getId(), stdext::to_string(s_lastMappedPos).c_str(),
                    stdext::to_string(sdPos).c_str(),
                    g_map.getTile(sdPos) ? "existe" : "NAO EXISTE"));
        } else {
            g_logger.traceError("unable to remove thing");
        }
    } else if (!s_lastMappedById && !(thing->getPosition() == s_lastMappedPos)) {
        // [FANTASMA] O 0x6B ja tinha este guarda; o 0x6C nao, e e por aqui que o
        // monstro morto continua na tela.
        //
        // Map::removeThing procura em thing->getTile(), que e o tile do
        // m_position do proprio thing -- NAO o tile que o servidor citou. Quando
        // os dois divergem e a criatura esta listada nos DOIS, a remocao acha a
        // copia do m_position, devolve true, e o parser segue feliz: a copia do
        // tile CITADO fica para tras. Como removeThing devolveu true, o ramo de
        // recuperacao acima nunca roda -- por isso a sessao tem 0 "unable to
        // remove" e o fantasma na tela ao mesmo tempo.
        //
        // A entrada que sobra tem m_removed=true e posicao invalida (medido:
        // "[FANTASMA] ... 'Polar Bear'id=1612007696[things,removida,posInvalida]"
        // por 61 segundos seguidos), e o laco de desenho a desenhava assim mesmo.
        // O guarda em Tile e a rede de seguranca visual; este aqui tira a entrada
        // obsoleta da lista, para ela nao seguir ocupando um indice de stackpos.
        if (sdDetachFromCitedTile(thing, s_lastMappedPos)) {
            s_recDestrava6C++;
            static int s_f6c = 0;
            if (++s_f6c <= 40 || (s_f6c % 200) == 0)
                g_logger.error(stdext::format(
                    "[FANTASMA] #%d 6C removeu id=%u de %s mas ela TAMBEM estava "
                    "listada em %s (tile citado) -- copia obsoleta retirada",
                    s_f6c, (unsigned)thing->getId(),
                    stdext::to_string(sdPos).c_str(),
                    stdext::to_string(s_lastMappedPos).c_str()));
        }
    }
    sdRec(sdPos, "6C del", sdSp, thing, sdBefore);
}

void ProtocolGame::parseCreatureMove(const InputMessagePtr& msg)
{
    // Miracle opcode 0x6D (FUN_00583e10): getMappedThing + new Position.
    // MIRACLE 7.4 FIX: FUN_00583e10 reads a u16 step-duration whenever the
    // GameNewWalking feature bit (90) is set — it IS set on Miracle. The
    // previous build suppressed it via GameMiracleTileLayout, leaving 2 bytes
    // unread per move packet and desyncing the stream.
    ThingPtr thing = getMappedThing(msg);
    Position newPos = getPosition(msg);

    // RubinOT: o 0x6D tem 12 bytes de payload, nao 11 -- ha um byte extra no
    // fim (0x00 em todas as amostras). Sem ele sobra 1 byte por movimento.
    if (g_game.getFeature(Otc::GameRubinotProtocol))
        msg->getU8();

    uint16_t stepDuration = 0;
    if (g_game.getFeature(Otc::GameNewWalking))
        stepDuration = msg->getU16();

    // [PASSO-JOGADOR] 0x6D do PROPRIO jogador perdido por stackpos (05/09/2026).
    //
    // Medido no log (mtnjc8w4 01:57:40): o servidor manda "mova o que esta em
    // 32294,31127 sp=3 -> 32293" e o client responde "no thing at pos ...
    // stackpos:3" -- a pilha do client naquele tile e mais curta que a do
    // servidor (um Husky dividia o tile com o jogador). O passo do jogador era
    // DESCARTADO, mas o shift de mapa (0x68) logo atras aplicava: o centro
    // andava, o jogador ficava, dx crescia 1 por passo (-1,-2,-3,-4 em 6s), o
    // [CENTRO] recentrava no jogador ERRADO e a recuperacao de invisiveis --
    // que exclui m_localPlayer de proposito -- movia o HUSKY no lugar dele.
    // Faixa preta, drift, monstro invisivel e jogador deslocado: uma raiz so.
    //
    // O discriminador e o mesmo que o bloco mais abaixo ja usa no sentido
    // inverso: SO o movimento do jogador produz shift de viewport (0x64-0x68)
    // na mesma mensagem. Logo, 0x6D sem criatura resolvida + shift a seguir =
    // e o jogador, sem adivinhar stackpos. Tem de vir ANTES do [ONDE] e da
    // recuperacao (que jamais escolhe o jogador). O peek e seguro: todo o
    // payload do 0x6D ja foi consumido acima. Proximidade (<=3 tiles) e so
    // cinto -- shift nunca acompanha outra criatura, mas nao vou re-ancorar o
    // jogador num destino absurdo. O caminho normal abaixo remove o jogador de
    // onde o client o tem e o poe em newPos, o que corrige ate desvio previo.
    if (!thing && g_game.getFeature(Otc::GameRubinotProtocol) && !s_lastMappedById
        && m_localPlayer && newPos.isValid()) {
        const uint8 proximo = msg->getUnreadSize() > 0 ? msg->peekU8() : 0;
        const bool shiftDeMapa = (proximo >= 0x64 && proximo <= 0x68);
        const Position pj = m_localPlayer->getPosition();
        const bool perto = pj.isValid() && pj.z == newPos.z
            && std::abs((int)pj.x - (int)newPos.x) <= 3
            && std::abs((int)pj.y - (int)newPos.y) <= 3;
        if (shiftDeMapa && perto) {
            static int s_pj = 0;
            if (++s_pj <= 60 || (s_pj % 100) == 0)
                g_logger.error(stdext::format(
                    "[PASSO-JOGADOR] #%d 0x6D sem criatura em %s sp=%d, mas seguido de shift 0x%02x: "
                    "e o jogador (client o tinha em %s) -> %s",
                    s_pj, stdext::to_string(s_lastMappedPos).c_str(), s_lastMappedStackpos,
                    (unsigned)proximo, stdext::to_string(pj).c_str(),
                    stdext::to_string(newPos).c_str()));
            thing = m_localPlayer;
        }
    }

    // [ONDE] A pergunta que nenhuma instrumentacao respondeu ainda: quando o
    // 0x6D falha, ONDE o client acha que essa criatura esta? O pacote da o
    // DESTINO (newPos), e o servidor so manda passo de 1 tile -- entao a
    // criatura certa tem que estar num vizinho de newPos. Se ela estiver, o
    // problema e a posicao do client estar defasada; se nao estiver em lugar
    // nenhum, ela foi perdida do mapa. Sao causas diferentes e ate agora eu nao
    // tinha como distinguir -- e ja errei duas vezes por deduzir em vez de medir.
    if (!thing && g_game.getFeature(Otc::GameRubinotProtocol)) {
        static int s_onde = 0;
        if (++s_onde <= 60) {
            std::string cands;
            int nAdj = 0, nSemTile = 0;
            for (const auto& pair : g_map.dbgKnownCreatures()) {
                const CreaturePtr& c = pair.second;
                if (!c || c == m_localPlayer) continue;
                const Position cp = c->getPosition();
                if (!cp.isValid() || cp.z != newPos.z) continue;
                const int dx = std::abs(cp.x - newPos.x), dy = std::abs(cp.y - newPos.y);
                if (dx > 1 || dy > 1) continue;
                nAdj++;
                const TilePtr t = g_map.getTile(cp);
                const bool noTile = !(t && t->getThingStackPos(c) >= 0);
                if (noTile) nSemTile++;
                if (cands.size() < 300)
                    cands += stdext::format("%s@%d,%d%s ", c->getName().c_str(), cp.x, cp.y,
                                            noTile ? "!SEM-TILE" : "");
            }
            g_logger.error(stdext::format(
                "[ONDE] #%d 0x6D falhou: servidor disse %s sp=%d -> destino %s | "
                "vizinhos do destino: %d (sem tile: %d) [%s]",
                s_onde, stdext::to_string(s_lastMappedPos).c_str(), s_lastMappedStackpos,
                stdext::to_string(newPos).c_str(), nAdj, nSemTile, cands.c_str()));
        }
    }

    // RECUPERACAO. O 0x6D busca por (posicao, stackpos) e NUNCA por id: uma
    // unica falha congela a criatura para sempre no client, ela vira alvo
    // fantasma e o servidor segue movendo/matando a dela em outro lugar. Em vez
    // de so registrar o erro, reconciliamos.
    //
    // So MOVE, nunca remove: o servidor acabou de mandar mover, e o destino vem
    // no proprio pacote. E exigimos candidato UNICO -- com dois ou mais a gente
    // nao sabe qual e, e mover o errado seria pior que nao mover.
    if ((!thing || !thing->isCreature()) && g_game.getFeature(Otc::GameRubinotProtocol)
        && !s_lastMappedById && s_lastMappedPos.isValid()) {
        // Primeira tentativa: criatura exatamente na posicao citada (indice
        // errado na pilha). Medido: isso quase nunca acontece -- RECUP=0 em 38
        // falhas -- porque a criatura nao esta no indice errado, esta em OUTRO
        // TILE. Fica como caso barato e obviamente correto.
        // [RECUPERA] GUARDA QUE FALTAVA. Sem ela este bloco reanexa tambem a
        // criatura que o SERVIDOR acabou de tirar do tile: Tile::removeThing
        // chama Creature::onDisappear(), que so agenda o evento -- ate ele
        // rodar, no proximo ciclo do dispatcher, a criatura morta ainda tem
        // m_removed=false e m_position apontando para o tile onde morreu. Ou
        // seja: dentro do MESMO pacote, um cadaver de 0x6C passa por "criatura
        // em s_lastMappedPos fora da pilha" e seria ressuscitado e posto a
        // andar. Isso e literalmente a mitigacao que ja apagou corpo e loot
        // nesta sessao, com outro nome.
        // Medido no log: a UNICA orfa "!foraDoTile" que apareceu (miss#14,
        // Winter Wolf em 32277 31058 7) tinha saido por "6C del" tres eventos
        // antes, com o corpo (item5997 'dead wolf') entrando logo depois --
        // exatamente o caso que esta guarda recusa.
        // hasPendingDisappear() e o discriminador exato: so quem foi removido
        // por ordem do servidor tem o evento pendente.
        auto reanchorSeguro = [&](const CreaturePtr& c) {
            if (!c || c == m_localPlayer) return false;
            if (c->isRemoved() || c->hasPendingDisappear()) { s_recReancoraRecusada++; return false; }
            return true;
        };

        CreaturePtr cand;
        int n = 0;
        for (const auto& pair : g_map.dbgKnownCreatures()) {
            const CreaturePtr& c = pair.second;
            if (!c || c == m_localPlayer) continue;
            if (c->getPosition() != s_lastMappedPos) continue;
            if (!reanchorSeguro(c)) continue;
            cand = c; n++;
        }

        // Segunda tentativa: a criatura ORFA vizinha do DESTINO. O servidor so
        // move 1 tile por vez, entao quem ele esta movendo tem que estar
        // encostado em newPos. E "orfa" (posicao valida, mas fora da pilha do
        // proprio tile) e a assinatura exata da criatura encalhada -- criatura
        // sa esta na pilha. Por isso o filtro nao pega qualquer vizinha.
        if (n == 0) {
            for (const auto& pair : g_map.dbgKnownCreatures()) {
                const CreaturePtr& c = pair.second;
                if (!c || c == m_localPlayer) continue;
                const Position cp = c->getPosition();
                if (!cp.isValid() || cp.z != newPos.z) continue;
                if (std::abs(cp.x - newPos.x) > 1 || std::abs(cp.y - newPos.y) > 1) continue;
                const TilePtr t = g_map.getTile(cp);
                if (t && t->getThingStackPos(c) >= 0) continue;   // esta na pilha: sa
                if (!reanchorSeguro(c)) continue;
                cand = c; n++;
            }
        }
        // Terceira tentativa: a criatura que o PROPRIO CLIENT despejou por
        // "aware range". Este e o caso que dominava a sessao de 06/08 --
        // creaturasTiradasPorAwareRange=8 era o unico contador de perda de
        // criatura diferente de zero (known0x62, tipoInvalido0x61, turn0x63,
        // desconhecido, MAX_THINGS e addThingSemTile todos em 0).
        //
        // As duas tentativas acima nao pegam este caso: a despejada nao esta na
        // posicao citada (tentativa 1) nem encostada no destino (tentativa 2) --
        // a copia do client ficou parada onde foi despejada enquanto o servidor
        // continuou andando com ela, entao quando o destino volta para a
        // viewport as duas ja estao a varios tiles de distancia.
        //
        // Nao mexo na margem do aware range de proposito: ela ja foi tentada e
        // MEDIDA como pior (as falhas subiram de ~42 para 81), porque guardar
        // tiles que o servidor descartou faz o stackpos divergir. Reancorar so
        // quando o servidor pede o movimento nao tem esse efeito colateral: o
        // client nao guarda nada a mais, so sabe onde reencontrar o que ele
        // mesmo tirou.
        //
        // Mesma trava das outras duas: candidata UNICA. Com duas ou mais nao da
        // para saber qual e, e mover a errada seria pior que nao mover.
        if (n == 0) {
            for (uint32 evictId : g_map.dbgUnawareEvicted()) {
                const CreaturePtr c = sdCriaturaPorId(evictId);
                if (!c || c == m_localPlayer) continue;
                const Position cp = c->getPosition();
                if (!cp.isValid() || cp.z != newPos.z) continue;
                // Se ela ja voltou para a pilha de algum tile (o servidor
                // redescreveu o tile dela), nao e orfa: deixa o fluxo normal.
                const TilePtr t = g_map.getTile(cp);
                if (t && t->getThingStackPos(c) >= 0) continue;
                if (!reanchorSeguro(c)) continue;
                cand = c; n++;
            }
            if (n == 1 && cand) {
                static int s_ev = 0;
                if (++s_ev <= 40 || (s_ev % 200) == 0)
                    g_logger.error(stdext::format(
                        "[RECUP] despejada pelo awareRange reancorada: '%s' id=%u estava em %s -> %s",
                        cand->getName().c_str(), (unsigned)cand->getId(),
                        stdext::to_string(cand->getPosition()).c_str(),
                        stdext::to_string(newPos).c_str()));
            }
        }

        // Quarta tentativa: QUALQUER orfa unica do andar perto do destino --
        // nao so as que o client despejou por aware range. A divergencia de
        // stackpos num tile com 2+ criaturas faz o 0x6D (que resolve por indice)
        // mover a criatura ERRADA; a vitima fica orfa -- posicao valida, fora da
        // pilha de qualquer tile -- SEM nunca ter passado pelo despejo de aware
        // range, entao ela nao esta em dbgUnawareEvicted() e a tentativa 3 nao a
        // ve. E como derivou por conta propria, esta a mais de 1 tile do destino,
        // entao a tentativa 2 (raio 1) tambem nao. Este e o "monstro invisivel
        // que me ataca" do [ONDE]: "vizinhos do destino: 0" com a criatura
        // congelada a varios tiles, viva para o servidor, fora de toda pilha.
        //
        // Uma orfa e um estado ANORMAL -- criatura sa esta sempre na pilha do seu
        // tile -- entao "exatamente uma orfa" perto de onde o servidor acabou de
        // enderecar e assinatura forte de que ela e a pretendida. Mantidas as
        // duas travas que impediram as regressoes anteriores: (a) candidata
        // UNICA, e (b) raio limitado ao redor do destino (a criatura que ataca o
        // jogador anda colada nele, entao seu congelamento e recente e proximo --
        // isto exclui as despejadas por aware range que ficaram la atras).
        if (n == 0) {
            for (const auto& pair : g_map.dbgKnownCreatures()) {
                const CreaturePtr& c = pair.second;
                if (!c || c == m_localPlayer) continue;
                const Position cp = c->getPosition();
                if (!cp.isValid() || cp.z != newPos.z) continue;
                if (std::abs(cp.x - newPos.x) > 12 || std::abs(cp.y - newPos.y) > 12) continue;
                const TilePtr t = g_map.getTile(cp);
                if (t && t->getThingStackPos(c) >= 0) continue;   // na pilha: sa
                if (!reanchorSeguro(c)) continue;
                cand = c; n++;
            }
            if (n == 1 && cand) {
                static int s_orf = 0;
                if (++s_orf <= 40 || (s_orf % 200) == 0)
                    g_logger.error(stdext::format(
                        "[RECUP] orfa unica do andar reancorada: '%s' id=%u estava em %s -> %s",
                        cand->getName().c_str(), (unsigned)cand->getId(),
                        stdext::to_string(cand->getPosition()).c_str(),
                        stdext::to_string(newPos).c_str()));
            }
        }

        // Tentativa 5 [Build 2] -- A ORFA VIVA DE POSICAO INVALIDA = o "monstro
        // invisivel". As tentativas 1-4 exigem getPosition() valida; mas medido em
        // jogo (Build 1): as orfas eram TODAS vivas (hp>0) e dominadas por
        // op=0xe1 (cleanTile). O caminho: o servidor redescreve um tile -> o
        // client faz cleanTile (tira tudo) -> o stream NAO retrouxe a criatura
        // viva (ela se moveu e o 0x6D dela ja tinha falhado, OU o co-seed
        // canSeeCreature a omitiu) -> onDisappear zera a posicao (65535 65535 255)
        // e marca m_removed. A partir dai ela e invisivel a TODA a escada acima,
        // que filtra por cp.isValid(). Aqui a gente pega exatamente essa lacuna.
        //
        // Guardas duras (o historico deste arquivo pune afrouxamento cego):
        //   - VIVA (hp>0): nunca ressuscita cadaver -- o guard de corpo que ja
        //     apagou criatura+loot fica intacto;
        //   - hasPendingDisappear()==false: um 0x6C recem-mandado ainda tem o
        //     evento pendente; deixa a morte acontecer, nao a reancora;
        //   - POSICAO INVALIDA so: as validas ja sao tratadas pelas tentativas
        //     2-4 com guarda de proximidade -- nao alargo aquilo aqui;
        //   - candidata UNICA: com duas ou mais orfas invisiveis (spot lotado)
        //     nao da pra saber qual o servidor move -> NAO age (falha segura).
        // addThing->onAppear revive a removida (creature.cpp:518) e a re-ancora
        // no destino que o servidor acabou de citar.
        // Estado de CONTINUIDADE -- ate 8 chains (varios invisiveis ao mesmo
        // tempo no spot lotado; a versao de 1 slot so seguia UM e a cascata dos
        // outros vencia -- medido: 60 recuperacoes contra 24096 miss). Cada
        // chain: {id, ultimo destino onde reancorei, msg}.
        static uint32 s_chId[8] = { 0 }; static Position s_chDest[8]; static unsigned s_chMsg[8] = { 0 };
        bool porContinuidade = false;

        // (a) CONTINUIDADE -- se reancorei X para o tile P e o servidor manda
        // mover algo DE P (s_lastMappedPos == P) logo em seguida, e a MESMA X
        // andando: movo por id, sem re-adivinhar. Procuro em TODAS as chains
        // ativas, entao varios invisiveis avancam em paralelo -- e isso tambem
        // REENGATA quem o cleanTile re-dropou (o destino do passo vira a origem
        // do proximo). Slot expira em 20 pacotes.
        if (n == 0) {
            for (int k = 0; k < 8; k++) {
                if (!s_chId[k]) continue;
                if ((s_msgCount - s_chMsg[k]) > 20) { s_chId[k] = 0; continue; }
                if (!(s_chDest[k] == s_lastMappedPos)) continue;
                const CreaturePtr c = sdCriaturaPorId(s_chId[k]);
                if (c && c != m_localPlayer && c->getHealthPercent() > 0 && !c->hasPendingDisappear()) {
                    cand = c; n = 1; porContinuidade = true; break;
                }
                s_chId[k] = 0;   // morreu/sumiu: libera o slot
            }
        }

        // (b) BIND POR POSICAO DE DETACH -- a 1a falha pos-detach. A orfa viva foi
        // cleanTile'd (op=0xe1) no tile A e ficou com pos invalida; o servidor
        // ainda a cita em A, entao g_touch.pos(A) ~= s_lastMappedPos. Isso e MUITO
        // mais especifico que "orfa unica no andar": mesmo com 189 orfas, poucas
        // detacharam no MESMO tile. Por isso funciona no lotado onde a unicidade
        // falhava (medido: RECUP-INV=0 com 189 orfas). Guardas: VIVA (nao
        // ressuscita cadaver), fora de qualquer pilha, detach recente, e o unico
        // match no tile citado (com dois no mesmo tile nao da pra saber).
        if (n == 0) {
            for (const auto& pair : g_map.dbgKnownCreatures()) {
                const CreaturePtr& c = pair.second;
                if (!c || c == m_localPlayer) continue;
                if (c->getHealthPercent() <= 0) continue;      // viva
                if (c->hasPendingDisappear()) continue;        // morte pendente: deixa morrer
                const Position cp = c->getPosition();
                const TilePtr t = cp.isValid() ? g_map.getTile(cp) : nullptr;
                if (t && t->getThingStackPos(c) >= 0) continue; // na pilha: sa
                Position tp; unsigned tmsg = 0, top = 0;
                if (!dbgUltimoToque((uint32)c->getId(), tp, tmsg, top)) continue;
                if (s_msgCount - tmsg > 120) continue;         // nao ancestral
                if (!tp.isValid() || tp.z != s_lastMappedPos.z) continue;
                if (std::abs(tp.x - s_lastMappedPos.x) > 1 ||   // detachou NO tile citado (+-1)
                    std::abs(tp.y - s_lastMappedPos.y) > 1) continue;
                cand = c; n++;
            }
        }

        if (n == 1 && cand) {
            // registra/atualiza a chain deste id: reusa o slot do proprio id, ou
            // um livre, ou (todos ocupados) o mais antigo.
            int slot = -1;
            for (int k = 0; k < 8; k++) if (s_chId[k] == (uint32)cand->getId()) { slot = k; break; }
            if (slot < 0) for (int k = 0; k < 8; k++) if (!s_chId[k]) { slot = k; break; }
            if (slot < 0) { slot = 0; for (int k = 1; k < 8; k++) if (s_chMsg[k] < s_chMsg[slot]) slot = k; }
            s_chId[slot] = (uint32)cand->getId(); s_chDest[slot] = newPos; s_chMsg[slot] = s_msgCount;
            static int s_inv = 0;
            if (++s_inv <= 60 || (s_inv % 300) == 0)
                g_logger.error(stdext::format(
                    "[RECUP-INV] #%d %s '%s' id=%u hp=%d de %s -> %s",
                    s_inv, porContinuidade ? "continuidade" : "bind-detach",
                    cand->getName().c_str(), (unsigned)cand->getId(),
                    (int)cand->getHealthPercent(), stdext::to_string(s_lastMappedPos).c_str(),
                    stdext::to_string(newPos).c_str()));
        }

        if (n == 1 && cand) {
            s_recReancora6D++;
            static int s_rec = 0;
            if (++s_rec <= 40 || (s_rec % 200) == 0)
                g_logger.info(stdext::format(
                    "[RECUP] #%d '%s' estava em %s fora da pilha -> movida para %s",
                    s_rec, cand->getName().c_str(),
                    stdext::to_string(s_lastMappedPos).c_str(),
                    stdext::to_string(newPos).c_str()));
            // A criatura pode estar presa na lista de um tile que ela nao
            // aponta -- e ai Map::removeThing (que olha thing->getTile()) nao
            // a acha e ela ficaria em DOIS tiles depois do addThing abaixo.
            // Tirar tambem do tile citado fecha esse buraco.
            if (!g_map.removeThing(cand))
                sdDetachFromCitedTile(cand, s_lastMappedPos);
            cand->allowAppearWalk(stepDuration);
            g_map.addThing(cand, newPos, -1);
            return;
        }
    }

    // TROCA DE IDENTIDADE -- CORRIGIDA SEM PRECISAR SABER A ORDEM DA PILHA.
    //
    // Sintoma: "eu virei o urso". O 0x6D endereca por (posicao, stackpos) e
    // nunca por id; num tile com 2 criaturas, se a ordem do client diverge da do
    // servidor o pacote resolve para o JOGADOR quando o servidor queria a outra
    // criatura. O client entao leva o personagem para onde o outro andou -- a
    // camera segue junto e o que se ve na tela e o sprite e o nome do outro.
    // Medido: 28 linhas "[mv] ... [PLAYER] <<< AMBIGUO" numa sessao.
    //
    // O DISCRIMINADOR (do proprio log, nao de teoria): quando o servidor move o
    // jogador, ele TEM de mandar o shift da viewport na mesma mensagem, porque a
    // tela precisa rolar -- 0x65/0x66/0x67/0x68, ou 0x64 numa redescricao
    // inteira. Observado no log:
    //     [op] 0x6d m=6676 / [mv] 'Cabrito Nitro' [PLAYER] / [op] 0x68 m=6676
    // Quando move OUTRA criatura, nao ha shift nenhum. Entao um 0x6D que resolve
    // para o jogador e NAO e seguido de shift esta apontando para a criatura
    // errada -- e nesse caso, com exatamente 2 criaturas no tile e uma sendo o
    // jogador, a pretendida e a OUTRA, sem ambiguidade.
    //
    // Isto e o que torna a correcao possivel agora: ela nao depende de descobrir
    // se a ordem do client esta invertida em relacao a do servidor. Inverter a
    // regra as cegas ja foi tentado e foi justamente o que CRIOU este bug.
    //
    // O peek e seguro: todo o payload do 0x6D ja foi consumido acima (posicao,
    // byte extra do RubinOT e stepDuration), entao o proximo byte da mensagem e
    // o opcode seguinte. peekU8 nao consome.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && thing && thing->isLocalPlayer()
        && !s_lastMappedById) {
        const std::vector<uint32> creNoTile = sdOrdemCriaturas(s_lastMappedPos);
        if (creNoTile.size() == 2) {
            // Guarda obrigatoria: peekU8 no fim da mensagem lanca "eof reached"
            // e derruba o pacote inteiro. O resto do arquivo ja faz assim.
            const uint8 proximo = msg->getUnreadSize() > 0 ? msg->peekU8() : 0;
            const bool shiftDeMapa = (proximo == 0x64 || proximo == 0x65 || proximo == 0x66
                                   || proximo == 0x67 || proximo == 0x68);
            if (!shiftDeMapa) {
                CreaturePtr outra;
                for (uint32 cid : creNoTile) {
                    const CreaturePtr c = g_map.getCreatureById(cid);
                    if (c && !c->isLocalPlayer()) outra = c;
                }
                if (outra) {
                    static int s_troca = 0;
                    g_logger.error(stdext::format(
                        "[IDENTIDADE] #%d 0x6D em %s sp=%d resolveu para o JOGADOR mas nao "
                        "veio shift de mapa (proximo op=0x%02x) -- movendo '%s' id=%u no lugar",
                        ++s_troca, stdext::to_string(s_lastMappedPos).c_str(),
                        s_lastMappedStackpos, (unsigned)proximo,
                        outra->getName().c_str(), (unsigned)outra->getId()));
                    thing = outra;
                }
            }
        }
    }

    // O ESPELHO DO CASO ACIMA -- e o que realmente quebra o jogador.
    //
    // Reproducao dada pelo usuario: "passo por cima da creature que fica presa,
    // ai me transformo nela e o personagem comeca a embolar o walk".
    //
    // Quando ele pisa no tile do fantasma, aquele tile passa a ter DUAS
    // criaturas. No passo seguinte o servidor manda o 0x6D para mover o
    // JOGADOR -- e manda junto o shift da viewport, porque a tela tem de rolar.
    // Mas o client, resolvendo por indice, pega a OUTRA criatura: move o
    // fantasma para onde o jogador deveria ir e deixa o personagem parado. A
    // posicao do jogador no client para de acompanhar a do servidor, e dai em
    // diante todo passo sai errado -- o "walk embolado".
    //
    // O discriminador e o mesmo do bloco anterior, so que lido ao contrario:
    // veio shift de mapa => o servidor esta movendo o JOGADOR, ponto. Se o
    // client resolveu outra criatura e o jogador esta no tile citado, quem tem
    // de se mover e o jogador. Nao e heuristica: shift de viewport so existe
    // para movimento do proprio jogador.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && thing && thing->isCreature()
        && !thing->isLocalPlayer() && !s_lastMappedById && m_localPlayer) {
        // A GUARDA DE POSICAO FOI REMOVIDA -- ela era o motivo de isto nunca
        // disparar (0 vezes em 50 casos de AMBIGUO).
        //
        // Eu exigia m_localPlayer->getPosition() == s_lastMappedPos, supondo que
        // o jogador ainda estivesse no tile citado quando a confirmacao chega.
        // Nao esta: o client PRE-CAMINHA (predicao local), entao quando o 0x6D
        // do servidor chega o personagem JA saiu daquele tile. A condicao nunca
        // podia ser verdadeira.
        //
        // E e essa mesma predicao que produz o sintoma descrito pelo usuario --
        // "2 lobos renderizando como clones meus, fazendo os mesmos
        // movimentos": o jogador anda pela predicao e o fantasma anda pelo
        // pacote que era do jogador. Os dois em sincronia, passo a passo.
        //
        // O shift de viewport sozinho ja e prova suficiente: ele so existe para
        // movimento do PROPRIO jogador. Se ele veio, o 0x6D era do jogador, nao
        // importa onde o client ache que ele esta.
        // DESLIGADO EM 07/08 17:5x -- AFROUXEI DEMAIS E QUEBREI AS POSICOES.
        //
        // Com ">= 1" e sem a guarda de posicao, QUALQUER 0x6D seguido de shift
        // de viewport passou a mover o jogador no lugar da criatura citada --
        // e o servidor manda shift junto de movimentos de criatura com muito
        // mais frequencia do que eu supus. Efeito imediato relatado: "as
        // creatures estao aparecendo fora de posicao".
        //
        // O raciocinio de base continua valendo e a observacao dos clones
        // (fantasma andando em sincronia com o jogador, movido pelo pacote que
        // era do jogador enquanto o jogador anda por predicao) continua sendo a
        // melhor pista que temos. O que falta e um discriminador que separe
        // "shift porque O JOGADOR andou" de "shift que veio junto por acaso" --
        // provavelmente comparando o destino do 0x6D com o destino que a
        // predicao local ja escolheu para o jogador.
        //
        // (historico acima; o discriminador agora existe -- ver o bloco logo abaixo.)
        const std::vector<uint32> creNoTile = sdOrdemCriaturas(s_lastMappedPos);
        // [IDENTIDADE-ESP] REATIVADO (22/10/2026) COM O DISCRIMINADOR QUE FALTAVA.
        //
        // O log [DIVERGE] provou a causa dos buracos pretos em 4 de 4 sessoes: o 0x6D
        // cita o tile do PROPRIO jogador, esse tile tem tambem um monstro (lobo/urso)
        // e o client resolve o MONSTRO em vez do jogador. O monstro e movido, o
        // jogador fica, o shift de mapa aplica -- e cada passo seguinte repete isso
        // ate o jogador estar 8-9 tiles atras do servidor ([REANCORA-EU]) e as fatias
        // novas caem no lugar errado (tile preto). Assinatura identica nas 4 sessoes:
        //   cita == posicao do jogador no client, resolveu monstro, shift em seguida.
        //
        // A versao de 07/08 foi desligada porque agia com QUALQUER shift (">= 1" sem
        // guarda) e movia o jogador no lugar de monstros de verdade. Aqui exige tres
        // coisas ao mesmo tempo:
        //   1. o jogador esta NO tile citado (ou ja no destino, se o client
        //      pre-caminhou) -- o monstro dividia o tile com ele;
        //   2. o shift segue imediatamente (0x65 N, 0x66 L, 0x67 S, 0x68 O);
        //   3. a direcao do shift e a do passo citado (destino - origem).
        // Monstro que anda na vizinhanca nao cumpre 1.
        if (creNoTile.size() >= 2 && newPos.isValid()) {
            // Guarda obrigatoria: peekU8 no fim da mensagem lanca "eof reached"
            // e derruba o pacote inteiro. O resto do arquivo ja faz assim.
            const uint8 proximo = msg->getUnreadSize() > 0 ? msg->peekU8() : 0;
            int ddx = 0, ddy = 0;
            if (proximo == 0x65) ddy = -1;
            else if (proximo == 0x66) ddx = 1;
            else if (proximo == 0x67) ddy = 1;
            else if (proximo == 0x68) ddx = -1;
            const bool direcaoBate = (ddx != 0 || ddy != 0)
                && (int)newPos.x - (int)s_lastMappedPos.x == ddx
                && (int)newPos.y - (int)s_lastMappedPos.y == ddy
                && newPos.z == s_lastMappedPos.z;
            const Position pjEsp = m_localPlayer->getPosition();
            const bool jogadorAli = pjEsp == s_lastMappedPos || pjEsp == newPos;
            if (direcaoBate && jogadorAli) {
                static int s_esp = 0;
                if (++s_esp <= 100 || (s_esp % 100) == 0)
                    g_logger.error(stdext::format(
                        "[IDENTIDADE-ESP] #%d 0x6D em %s sp=%d resolveu '%s' id=%u, mas o jogador esta %s e "
                        "veio shift 0x%02x na direcao do passo -- quem o servidor move e o JOGADOR",
                        s_esp, stdext::to_string(s_lastMappedPos).c_str(), s_lastMappedStackpos,
                        thing->static_self_cast<Creature>()->getName().c_str(),
                        (unsigned)thing->getId(), stdext::to_string(pjEsp).c_str(), (unsigned)proximo));
                thing = m_localPlayer;
            }
        }
    }

    // [DIVERGE] Somente log. 0x6D seguido de shift de mapa em que o jogador local
    // NAO foi quem se moveu: cada caso e um passo do jogador que o client nao
    // aplicou (o centro anda, o jogador fica, e as fatias novas caem deslocadas).
    // Registra tudo o que decide a causa: o que o pacote citou, o que foi
    // resolvido, onde o client tem o jogador e o centro, e a distancia ao destino.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && m_localPlayer
        && !(thing && thing->isLocalPlayer()) && msg->getUnreadSize() > 0) {
        const uint8 proxDv = msg->peekU8();
        if (proxDv >= 0x64 && proxDv <= 0x68) {
            static int s_dv = 0;
            if (++s_dv <= 300 || (s_dv % 50) == 0) {
                const Position pj = m_localPlayer->getPosition();
                const Position cam = g_map.getCentralPosition();
                std::string res = "NADA";
                if (thing) res = thing->isCreature()
                    ? stdext::format("CRE'%s'#%u@%s", thing->static_self_cast<Creature>()->getName().c_str(),
                                     (unsigned)thing->getId(), stdext::to_string(thing->getPosition()).c_str())
                    : stdext::format("item%d", (int)thing->getId());
                g_logger.error(stdext::format(
                    "[DIVERGE] #%d 0x6D cita %s sp=%d byId=%d -> destino %s | resolveu %s | "
                    "jogador(client)=%s centro=%s dist(jogador,destino)=%d,%d | shift=0x%02x walking=%d",
                    s_dv, stdext::to_string(s_lastMappedPos).c_str(), s_lastMappedStackpos,
                    (int)s_lastMappedById, stdext::to_string(newPos).c_str(), res.c_str(),
                    stdext::to_string(pj).c_str(), stdext::to_string(cam).c_str(),
                    (int)pj.x - (int)newPos.x, (int)pj.y - (int)newPos.y,
                    (unsigned)proxDv, (int)m_localPlayer->isWalking()));
            }
        }
    }

    if (!thing || !thing->isCreature()) {
        // [STACKDBG] ESTE e o caso que separa "criatura ausente" de
        // "criatura em outro indice": aqui getMappedThing DEVOLVEU alguma
        // coisa (senao ja teria logado o miss) e essa coisa nao e criatura.
        // No log atual isso e 23% de todos os "no creature found to move" e
        // nao ha como saber o que estava no lugar.
        if (thing && !s_lastMappedById) {
            s_sdWrongKind++;
            int cidx = sdFirstCreatureIndex(s_lastMappedPos);
            if (cidx >= 0) {
                s_sdCreElsewhere++;
                int off = s_lastMappedStackpos - cidx;
                if (off >= -8 && off <= 7) s_sdOffsetHist[off + 8]++;
            } else {
                s_sdCreNone++;
            }
            MIRACLE_THROTTLE_LOG(stdext::format(
                "[STACKDBG] wrongKind pos=%s sp=%d achou=item%d/p%d 1aCriaturaEm=%d destino=%s tile=%s",
                stdext::to_string(s_lastMappedPos).c_str(), s_lastMappedStackpos,
                (int)thing->getId(), thing->getStackPriority(), cidx,
                stdext::to_string(newPos).c_str(), sdDumpTile(s_lastMappedPos).c_str()));
            if ((s_sdWrongKind % 200) == 0) sdDumpCounters();
        }
        g_logger.traceError("no creature found to move");
        return;
    }

    if (thing->isLocalPlayer() && g_game.getFeature(Otc::GameRubinotProtocol)) {
        s_jogadorNovaPos = newPos;       // [ANCORA-SHIFT]
        s_jogadorNovaMsg = s_msgCount;
    }
    Position sdOldPos = thing->getPosition();
    const int sdOldSp = s_lastMappedStackpos;
    int sdOldBefore = sdTileSize(sdOldPos);
    // [PILHA] Quantas criaturas o tile CITADO tinha no momento em que o servidor
    // enderecou (posicao, stackpos). Com 1 nao ha como errar de criatura; com
    // 2+ a resolucao e ambigua se as ordens divergirem -- e este e o unico
    // instante em que a troca de identidade pode nascer. Lido ANTES da remocao,
    // senao ja e tarde.
    const int sdCreNoTileCitado = (int)sdOrdemCriaturas(s_lastMappedPos).size();
    if (!g_map.removeThing(thing)) {
        // [RECUPERA] ESTE ramo e a fabrica de falha permanente, e ele NAO e uma
        // "miss": getMappedThing ACHOU a criatura -- ela estava mesmo em
        // tile(s_lastMappedPos)[s_lastMappedStackpos]. Quem falhou foi a
        // remocao, porque Map::removeThing procura em thing->getTile(), que e
        // g_map.getTile(thing->m_position), e o m_position da criatura aponta
        // para OUTRO tile (as vezes para um que nem existe mais).
        //
        // Medido no log: 8 "unable to remove creature" em parseCreatureMove e 8
        // "unable to remove thing" em parseTileTransformThing, estas ultimas
        // sempre coladas em "got a thing with invalid stackpos" (8/8), que e
        // Thing::getStackPos devolvendo -1 justamente porque getTile() e nulo.
        // Mesma assinatura, mesma causa.
        //
        // O 'return' antigo fazia duas coisas ruins de uma vez:
        //   - abandonava o movimento -> a criatura congela e o servidor segue
        //     andando com a dela. E a primeira falha de uma cadeia permanente,
        //     e nem sequer aparece como "no creature found to move".
        //   - deixava a criatura PRESA na lista do tile citado, ocupando um
        //     indice que nada mais consegue liberar (toda remocao futura vai
        //     continuar olhando o tile errado). A partir dai todo (pos,
        //     stackpos) daquele tile fica deslocado -- e e assim que o corpo
        //     acaba "um sqm ao lado".
        //
        // Tirar a criatura do tile que o SERVIDOR acabou de citar e a unica
        // leitura correta e nao inventa nada: o thing veio dali. Nao apaga item,
        // corpo nem loot -- toca exatamente no thing que o pacote nomeou.
        if (!s_lastMappedById && sdDetachFromCitedTile(thing, s_lastMappedPos)) {
            s_recDestrava6D++;
            static int s_d6d = 0;
            if (++s_d6d <= 40 || (s_d6d % 200) == 0)
                g_logger.error(stdext::format(
                    "[RECUPERA] #%d 6D destravou '%s' id=%u: preso em %s[%d] mas m_position=%s "
                    "(tile de m_position %s) -> segue para %s",
                    s_d6d, thing->isCreature() ? thing->static_self_cast<Creature>()->getName().c_str() : "?",
                    (unsigned)thing->getId(), stdext::to_string(s_lastMappedPos).c_str(),
                    s_lastMappedStackpos, stdext::to_string(sdOldPos).c_str(),
                    g_map.getTile(sdOldPos) ? "existe" : "NAO EXISTE",
                    stdext::to_string(newPos).c_str()));
            sdOldPos = s_lastMappedPos;
            sdOldBefore = sdTileSize(sdOldPos) + 1;   // ja saiu: reconstitui o "antes"
        } else {
            g_logger.traceError("unable to remove creature");
            return;
        }
    } else if (!s_lastMappedById && !(sdOldPos == s_lastMappedPos)) {
        // Saiu do tile do m_position, mas o servidor tirou-a de OUTRO tile.
        // Se ela estava nos dois, o addThing abaixo a poria num terceiro e ela
        // ficaria desenhada em dois lugares -- e o tile citado nunca mais
        // liberaria aquele indice.
        if (sdDetachFromCitedTile(thing, s_lastMappedPos))
            s_recDestrava6D++;
    }
    sdRec(sdOldPos, "6D sai", sdOldSp, thing, sdOldBefore);

    CreaturePtr creature = thing->static_self_cast<Creature>();

    // [mv] IDENTIDADE de todo movimento aplicado. A instrumentacao que faltava
    // para flagrar a TROCA SILENCIOSA: o 0x6D so cita (pos, stackpos), e quando
    // a pilha do client diverge da do servidor o pacote move a criatura ERRADA
    // sem nenhum erro -- e assim que nasce o monstro congelado com hp=100 (os
    // pacotes dele passam a ir para outra) e o proprio jogador ja acabou fora
    // do tile ("Saulete !foraDoTile" nos miss#17/18 de 06/08). Com o nome e o
    // id de CADA movimento no log, o proximo congelamento vem com a cena
    // completa: procura-se o ultimo [mv] da criatura congelada e ve-se quem
    // "roubou" os movimentos dela dali em diante. ~470 linhas/sessao.
    if (kTraceVerboso && g_game.getFeature(Otc::GameRubinotProtocol))
        g_logger.info(stdext::format("[mv] m=%u CRE#%u'%s' %s sp=%d cre=%d -> %s%s%s",
            s_msgCount, (unsigned)creature->getId(), creature->getName().c_str(),
            stdext::to_string(s_lastMappedPos).c_str(), s_lastMappedStackpos,
            sdCreNoTileCitado, stdext::to_string(newPos).c_str(),
            creature->isLocalPlayer() ? " [PLAYER]" : "",
            // A assinatura exata da troca de identidade: o servidor mandou mover
            // alguem de um tile com 2+ criaturas e quem o client escolheu foi o
            // PROPRIO JOGADOR. Se o jogador nao andou de verdade nesse instante,
            // esta linha e o bug inteiro, com posicao, indice e horario.
            (creature->isLocalPlayer() && sdCreNoTileCitado >= 2) ? " <<< AMBIGUO" : ""));
    // [DESLOC] O SERVIDOR ACABOU DE DIZER ONDE O JOGADOR ESTA.
    //
    // Sintoma relatado com print: "estou a 1 sqm a esquerda do que deveria".
    // Se a posicao do jogador no client diverge da do servidor, TODO pacote
    // endereçado por (posicao, stackpos) erra o alvo -- e o 0x6D/0x6B/0x6C
    // nunca enderecam por id neste fork (porId=0 em todas as sessoes). Isso
    // explica de uma vez o dano que nao aparece, a morte que nao chega e o
    // monstro que fica de pe: nao sao tres bugs, e o mundo do client deslocado.
    //
    // Bate com a medicao ja existente: offset(servidor-client)={1:15} e pilha
    // curta em exatamente um em 40 de 40 casos.
    //
    // Aqui so MEDIMOS. O servidor citou s_lastMappedPos como origem do
    // movimento do jogador; se o client acha que ele esta em outro lugar, a
    // diferenca e o deslocamento -- e o campo preWalking diz se e apenas a
    // predicao local legitima (que anda no maximo 1 passo a frente) ou drift
    // de verdade.
    if (creature->isLocalPlayer() && !s_lastMappedById && m_localPlayer) {
        const Position pc = m_localPlayer->getPosition();

        // [SANIDADE] GUARDA CONTRA POSICAO-LIXO DO JOGADOR (ponte/teleporte).
        // Um 0x6D e SEMPRE 1 tile, entao s_lastMappedPos (de onde o servidor diz
        // que o jogador saiu) e uma coordenada SANA e autoritativa. Medido ao
        // passar ponte: o stream desincronizou e o client pos o jogador em
        // 56576 18693 0 (dx=+23897 vs o servidor em 32679 32240 7) -> o jogador
        // "saiu do lugar", virou invisivel e sumiu. Se a posicao atual OU o
        // destino deste move estao absurdamente longe do que o servidor afirma,
        // NAO aplico o move-lixo: re-ancoro o jogador na coordenada do servidor,
        // re-centro e peco re-descricao da viewport. Limiar alto (50 tiles / 2
        // andares) para nunca pegar caminhada nem teleporte legitimo (que vem
        // por 0x64/redescricao, nao por 0x6D).
        const bool pcAbsurdo = pc.isValid() && s_lastMappedPos.isValid() &&
            (std::abs((int)pc.x - (int)s_lastMappedPos.x) > 50 ||
             std::abs((int)pc.y - (int)s_lastMappedPos.y) > 50 ||
             std::abs((int)pc.z - (int)s_lastMappedPos.z) > 2);
        const bool destAbsurdo = newPos.isValid() && s_lastMappedPos.isValid() &&
            (std::abs((int)newPos.x - (int)s_lastMappedPos.x) > 50 ||
             std::abs((int)newPos.y - (int)s_lastMappedPos.y) > 50 ||
             std::abs((int)newPos.z - (int)s_lastMappedPos.z) > 2);
        if (pcAbsurdo || destAbsurdo) {
            static int s_san = 0;
            if (++s_san <= 40 || (s_san % 100) == 0)
                g_logger.error(stdext::format(
                    "[SANIDADE] desync no move do jogador: client=%s destino=%s vs servidor=%s "
                    "-- re-ancorando no servidor + re-sync",
                    stdext::to_string(pc).c_str(), stdext::to_string(newPos).c_str(),
                    stdext::to_string(s_lastMappedPos).c_str()));
            if (!g_map.removeThing(thing))
                sdDetachFromCitedTile(thing, pc);
            g_map.addThing(thing, s_lastMappedPos, -1);
            g_map.setCentralPosition(s_lastMappedPos);
            g_game.forcarRedesenhoDoMapa();
            return;   // ignora o destino-lixo deste 0x6D
        }

        if (pc.isValid() && s_lastMappedPos.isValid() && !(pc == s_lastMappedPos)) {
            const int dx = (int)pc.x - (int)s_lastMappedPos.x;
            const int dy = (int)pc.y - (int)s_lastMappedPos.y;
            static int s_desl = 0;
            if (++s_desl <= 200 || (s_desl % 50) == 0)
                g_logger.error(stdext::format(
                    "[DESLOC] #%d m=%u servidor diz que o jogador saiu de %s, client acha "
                    "que ele esta em %s (dx=%+d dy=%+d dz=%+d) | preWalking=%d -> destino %s",
                    s_desl, s_msgCount, stdext::to_string(s_lastMappedPos).c_str(),
                    stdext::to_string(pc).c_str(), dx, dy, (int)pc.z - (int)s_lastMappedPos.z,
                    (int)m_localPlayer->isPreWalking(), stdext::to_string(newPos).c_str()));
        }
    }

    creature->allowAppearWalk(stepDuration);

    // [STACKDBG] stackPos = -1 faz Tile::addThing reinserir por PRIORIDADE de
    // tipo, nao pelo indice do servidor. E o unico ponto do parse que nao usa
    // o indice do servidor -- se a regra de prioridade do client divergir da
    // do servidor em algum tile, a divergencia nasce aqui e e permanente.
    const int sdNewBefore = sdTileSize(newPos);
    g_map.addThing(thing, newPos, -1);
    if (creature && creature->isLocalPlayer())
        s_msgMoveuPlayer = true;   // [MEDE-POS]
    // [DELTA] Registrar SEMPRE, fora de qualquer bloco com teto de log.
    //
    // Antes isto vivia dentro do dump limitado a 4000 amostras: passado o teto,
    // o mapa CONGELAVA e as comparacoes seguintes eram feitas contra registros
    // de milhares de mensagens atras -- foi isso que fabricou os 28 "negativos"
    // que eu quase usei como prova. Medicao com teto silencioso nao e medicao.
    //
    // Guardamos tambem quantas OUTRAS criaturas o tile ja tinha no momento da
    // insercao: com zero, a regra de ordenacao e um no-op (dar append ou
    // prepend da no mesmo indice) e o caso nao diz nada sobre ela. Sem separar
    // isso, os milhares de acertos triviais afogam o punhado de casos que
    // realmente testam a regra.
    if (thing->isCreature()) {
        const TilePtr& dstReg = g_map.getTile(newPos);
        const int idxReg = dstReg ? dstReg->getThingStackPos(thing) : -1;
        int outras = 0;
        if (dstReg) {
            for (const ThingPtr& th : dstReg->getThings())
                if (th && th->isCreature() && th.get() != thing.get()) outras++;
        }
        if (idxReg >= 0)
            s_ondeColoquei[thing->getId()] = std::make_pair(newPos,
                                                (idxReg << 1) | (outras > 0 ? 1 : 0));
    }
    sdRec(newPos, "6D entra", -1, thing, sdNewBefore);
    {
        // Confere na hora: em que indice a criatura FICOU no tile de destino.
        // O servidor vai citar esse tile no proximo 0x6D dela; se o indice do
        // client nao for o mesmo, o proximo passo ja falha.
        static int s_landed = 0;
        if (++s_landed <= 4000) {
            const TilePtr& dst = g_map.getTile(newPos);
            if (dst) {
                int idx = dst->getThingStackPos(thing);

                MIRACLE_THROTTLE_LOG(stdext::format("[STACKDBG] move ok destino=%s indiceClient=%d tile=%s",
                    stdext::to_string(newPos).c_str(), idx, sdDumpTile(newPos).c_str()));
            }
        }
    }
}

// ---------------------------------------------------------------------------
// [CONT-ITEM-NOVO] (22/09/2026) O RubinOT publica itens novos no SERVIDOR antes
// de o WASM receber o .dat correspondente -- a regra operacional (memoria
// rubinot-dat-defasado) e re-extrair dat+spr a cada build nativo novo, e entre
// um update deles e o nosso deploy o client fica com ids faltando.
//
// Ate aqui isso era so ruido no mapa, onde o [EXTRAS-SCAN] segura. Dentro da
// lista de um 0x6E nao havia rede nenhuma: o getItem estourava em "unable to
// create item with invalid id" e o catch de ProtocolGame::parseMessage (:2298)
// faz `return`, DESCARTANDO A MENSAGEM INTEIRA. Como o 0x6E e a unica coisa que
// cria a janela, o clique em "Open" nao fazia absolutamente nada -- nem erro
// visivel, porque o log do painel filtra "[cont]" e o MIRACLE_THROTTLE_LOG tem
// backoff exponencial.
//
// MEDIDO no locker de Venore, log de producao /var/log/ducaot-client de
// 22/09/2026 15:44:07Z ("opcode=0x6e prev=0x2a unread=7: unable to create item
// with invalid id 66155"), pacote inteiro fechado byte a byte:
//   6e |01| a90d0000 000000 |0600 "locker"| 05 01 01 01 00 |00000000|05000000|05
//      3502+3 | 28750+3 | 12902+3 | 12903+0 | 66155+3 | 00000000 (bloco final)
// Os quatro primeiros fecham; o quinto (66155) nao existe no .dat de 29/08, que
// tem items=66125. Ate 28/08 o locker tinha 4 itens (C:\dev\client_log.txt:
// "locker cap=4 ... itens=4") -- o update de hoje acrescentou o quinto.
//
// Como o id NAO esta no .dat, nao ha atributo que diga quantos bytes extras ele
// ocupa. A unica medida honesta e o FECHAMENTO do resto da lista:
//   - se ainda faltam itens, o proximo u32 tem que ser um id valido do .dat;
//   - se e o ultimo, tem que sobrar exatamente o bloco final de 4 bytes.
// No pacote acima: ultimo item, unread=7 depois do id -> k=3, solucao UNICA
// (k = unread-4). Nao adivinhamos: ou o fluxo fecha, ou desistimos e estouramos
// como antes -- comportamento novo so onde o antigo ja era perda total.
static int s_contItensDepois = -1;   // -1 = nao estamos lendo a lista de um 0x6E
struct SdGuardaListaContainer {
    explicit SdGuardaListaContainer(int n) { s_contItensDepois = n; }
    ~SdGuardaListaContainer() { s_contItensDepois = -1; }
};

static int sdExtrasDeItemDesconhecido(const InputMessagePtr& msg, int itensDepois)
{
    const std::string buf = msg->getBuffer();
    const int cur = (int)buf.size() - (int)msg->getUnreadSize();
    const int unread = (int)msg->getUnreadSize();
    for (int k = 0; k <= 16; k++) {
        if (itensDepois > 0) {
            if (cur + k + 4 > (int)buf.size())
                break;
            const uint32 prox = (uint32)(uint8)buf[cur + k]
                              | ((uint32)(uint8)buf[cur + k + 1] << 8)
                              | ((uint32)(uint8)buf[cur + k + 2] << 16)
                              | ((uint32)(uint8)buf[cur + k + 3] << 24);
            if (prox >= 100 && g_things.isValidDatId(prox, ThingCategoryItem))
                return k;
        } else if (unread - k == 4) {
            return k;                 // so sobrou o bloco final fixo: fecha
        }
    }
    return -1;                        // nao fecha: deixa estourar como antes
}

void ProtocolGame::parseOpenContainer(const InputMessagePtr& msg)
{
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        // O 0x6E do RubinOT NAO ocupa a mensagem inteira: os OITO pacotes 0x4B
        // com a descricao do mapa vem logo depois dele, na MESMA mensagem (o
        // primeiro 0x4B fica no offset 539 da captura). Drenar aqui destruia o
        // mapa antes de ele chegar ao parser -- era o bloqueador real.
        // Layout confirmado por fechamento exato (198 bytes, 3 amostras).
        int containerId = msg->getU8();
        ItemPtr containerItem = getItem(msg);
        std::string name = msg->getString();
        int capacity = msg->getU8();
        bool hasParent = (msg->getU8() != 0);
        msg->getU8();                             // depot search
        bool isUnlocked = (msg->getU8() != 0);
        bool hasPages = (msg->getU8() != 0);
        // ORDEM INVERTIDA em relacao ao Tibia padrao: vem firstIndex e DEPOIS
        // containerSize. Medido: backpack com 9 itens mandou [0][9], e com a
        // ordem antiga o client ficava com firstIndex=9, o que fazia todo
        // "slot -= m_firstIndex" dar negativo -- o remove virava "slot not
        // found" (item continuava desenhado) e o add caia no fim da lista.
        int firstIndex = (int)msg->getU32();
        int containerSize = (int)msg->getU32();
        int itemCount = msg->getU8();
        std::vector<ItemPtr> items(itemCount);
        for (int i = 0; i < itemCount; i++) {
            // Quantos itens ainda vem DEPOIS deste: e o que permite ao
            // [CONT-ITEM-NOVO] saber se pode exigir "id valido a seguir" ou
            // "so o bloco final de 4 bytes".
            SdGuardaListaContainer guarda(itemCount - 1 - i);
            items[i] = getItem(msg);
        }
        msg->skipBytes(4);                        // bloco final fixo
        // O id do ITEM do container entra no log de proposito: e por ele que o
        // TargetBot decide se um container aberto e destino de loot
        // (containersById[container:getContainerItem():getId()]). Sem esse
        // numero visivel, "No space" e indistinguivel de "container cheio".
        g_logger.info(stdext::format(
            "[cont] open cid=%d '%s' item=%d cap=%d parent=%d unlock=%d pages=%d size=%d firstIndex=%d itens=%d",
            containerId, name, containerItem ? (int)containerItem->getId() : 0,
            capacity, (int)hasParent, (int)isUnlocked, (int)hasPages,
            containerSize, firstIndex, itemCount));
        g_game.processOpenContainer(containerId, containerItem, name, capacity,
                                    hasParent, items, isUnlocked, hasPages,
                                    containerSize, firstIndex);
        return;
    }
    // Miracle opcode 0x6E (FUN_005840a0): u8 containerId, a full item,
    // string name, u8 capacity, u8 hasParent, GameContainerPagination block,
    // u8 itemCount, u8 (extra flag), then itemCount items.
    int containerId = msg->getU8();
    ItemPtr containerItem = getItem(msg);
    std::string name = msg->getString();
    int capacity = msg->getU8();
    bool hasParent = (msg->getU8() != 0);

    if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1220) {
        msg->getU8(); //can use depot search
    }

    bool isUnlocked = true;
    bool hasPages = false;
    int containerSize = 0;
    int firstIndex = 0;

    if (g_game.getFeature(Otc::GameContainerPagination)) {
        isUnlocked = (msg->getU8() != 0); // drag and drop
        hasPages = (msg->getU8() != 0); // pagination
        containerSize = msg->getU16(); // container size
        firstIndex = msg->getU16(); // first index
    }

    int itemCount = msg->getU8();
    msg->getU8(); // extra flag

    std::vector<ItemPtr> items(itemCount);
    for (int i = 0; i < itemCount; i++)
        items[i] = getItem(msg);

    g_game.processOpenContainer(containerId, containerItem, name, capacity, hasParent, items, isUnlocked, hasPages, containerSize, firstIndex);
}

void ProtocolGame::parseCloseContainer(const InputMessagePtr& msg)
{
    int containerId = msg->getU8();
    g_game.processCloseContainer(containerId);
}

void ProtocolGame::parseContainerAddItem(const InputMessagePtr& msg)
{
    int containerId = msg->getU8();
    int slot = 0;
    if (g_game.getFeature(Otc::GameContainerPagination)) {
        slot = msg->getU16(); // slot
    }
    ItemPtr item = getItem(msg);
    g_logger.info(stdext::format("[CONT] add cid=%d slot=%d id=%d cnt=%d sobrou=%d",
                                 containerId, slot, item ? (int)item->getId() : 0,
                                 item ? (int)item->getCountOrSubType() : 0, msg->getUnreadSize()));
    g_game.processContainerAddItem(containerId, item, slot);
}

void ProtocolGame::parseContainerUpdateItem(const InputMessagePtr& msg)
{
    int containerId = msg->getU8();
    int slot;
    if (g_game.getFeature(Otc::GameContainerPagination)) {
        slot = msg->getU16();
    } else {
        slot = msg->getU8();
    }
    ItemPtr item = getItem(msg);
    g_logger.info(stdext::format("[CONT] upd cid=%d slot=%d id=%d cnt=%d sobrou=%d",
                                 containerId, slot, item ? (int)item->getId() : 0,
                                 item ? (int)item->getCountOrSubType() : 0, msg->getUnreadSize()));
    g_game.processContainerUpdateItem(containerId, slot, item);
}

void ProtocolGame::parseContainerRemoveItem(const InputMessagePtr& msg)
{
    int containerId = msg->getU8();
    int slot;
    ItemPtr lastItem;
    if (g_game.getFeature(Otc::GameContainerPagination)) {
        slot = msg->getU16();

        // RubinOT: id em u32, como em todo o resto do fork. Com u16 o registro
        // fechava em 6 bytes (trace "72@17 00@23"), o parser lia lixo como
        // opcode e drenava o resto -- por isso o item saia da backpack no
        // servidor mas continuava desenhado na tela.
        int itemId = g_game.getFeature(Otc::GameRubinotProtocol)
                   ? (int)msg->getU32() : (int)msg->getU16();
        if (itemId != 0)
            lastItem = getItem(msg, itemId);
        g_logger.info(stdext::format("[CONT] rem cid=%d slot=%d lastId=%d sobrou=%d",
                                     containerId, slot, itemId, msg->getUnreadSize()));
    } else {
        slot = msg->getU8();
    }
    g_game.processContainerRemoveItem(containerId, slot, lastItem);
}

void ProtocolGame::parseAddInventoryItem(const InputMessagePtr& msg)
{
    int slot = msg->getU8();
    ItemPtr item = getItem(msg);
    g_game.processInventoryChange(slot, item);
}

void ProtocolGame::parseRemoveInventoryItem(const InputMessagePtr& msg)
{
    int slot = msg->getU8();
    g_game.processInventoryChange(slot, ItemPtr());
}

// Saldo mais recente vindo do 0xEE. O 0x7B do RubinOT nao carrega dinheiro, e
// o modulo da loja so recebe o valor por processPlayerGoods, entao guardamos
// aqui: 0x00 = banco, 0x01 = no bolso.
static uint64_t g_rubinotSaldoBanco = 0;
static uint64_t g_rubinotSaldoBolso = 0;

void ProtocolGame::parseOpenNpcTrade(const InputMessagePtr& msg)
{
    std::vector<std::tuple<ItemPtr, std::string, int, int64_t, int64_t>> items;
    std::string npcName;

    if (g_game.getFeature(Otc::GameNameOnNpcTrade))
        npcName = msg->getString();
    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        // Houve uma segunda decodificacao deste shop item id em u32, com os
        // dois bytes seguintes tratados como string vazia do 1240+. Foi
        // descartada: ela cobre os mesmos bytes que o campo extra do
        // cabecalho lido logo abaixo, e e a leitura de baixo que fecha o
        // pacote com resto zero no log vivo. Nao reintroduzir o u32 aqui.
        if(g_game.getProtocolVersion() >= 1220)
            msg->getU16(); // shop item id
        if (g_game.getProtocolVersion() >= 1240)
            msg->getString();
    }

    int listCount;

    // O 0x7A do RubinOT traz um u16 a mais antes da contagem e o id de item em
    // u32 (mesma largura ja corrigida no 0xCD). Lendo como u16 o cliente pegava
    // esse campo extra — que vem 0 — como contagem, nao entrava no laco e abria
    // a janela vazia, deixando 1923 bytes por ler e caindo num opcode falso.
    // Layout confirmado byte a byte: u32 id, u8 count, string nome, u32 peso,
    // u32 compra, u32 venda.
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);
    if (rubinot)
        msg->getU16(); // campo extra do cabecalho

    if (rubinot || g_game.getProtocolVersion() >= 986) // tbh not sure from what version
        listCount = msg->getU16();
    else
        listCount = msg->getU8();

    for (int i = 0; i < listCount; ++i) {
        uint32 itemId = rubinot ? msg->getU32() : msg->getU16();
        uint8 count = msg->getU8();

        ItemPtr item = Item::create(itemId);
        item->setCountOrSubType(count);

        std::string name = msg->getString();
        int weight = msg->getU32();
        int64_t buyPrice = (!rubinot && g_game.getFeature(Otc::GameDoubleTradeMoney)) ? msg->getU64() : static_cast<int32_t>(msg->getU32());
        int64_t sellPrice = (!rubinot && g_game.getFeature(Otc::GameDoubleTradeMoney)) ? msg->getU64() : static_cast<int32_t>(msg->getU32());
        items.push_back(std::make_tuple(item, name, weight, buyPrice, sellPrice));
    }

    if (rubinot)
        g_logger.info(stdext::format("[LOJA] '%s' %d itens, sobraram %d bytes",
            npcName, listCount, msg->getUnreadSize()));

    g_game.processOpenNpcTrade(items);
}

void ProtocolGame::parsePlayerGoods(const InputMessagePtr& msg)
{
    std::vector<std::tuple<ItemPtr, int>> goods;

    // O 0x7B do RubinOT NAO traz dinheiro: o saldo vem pelo 0xEE (tipo 0x00
    // banco, 0x01 no bolso). O corpo e u16 contagem + (u32 id, u16 quantidade),
    // confirmado byte a byte: "7b 02 00 | 0a 01 00 00 05 00 | 0c 01 00 00 05 00"
    // = 2 itens, health potion (266) x5 e mana potion (268) x5.
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);

    uint64_t money;
    if (rubinot)
        money = g_rubinotSaldoBanco + g_rubinotSaldoBolso;
    else if (g_game.getFeature(Otc::GameDoublePlayerGoodsMoney))
        money = msg->getU64();
    else
        money = msg->getU32();

    int size = rubinot ? msg->getU16() : msg->getU8();
    for (int i = 0; i < size; i++) {
        int itemId = rubinot ? (int)msg->getU32() : (int)msg->getU16();
        int amount;

        if (rubinot || g_game.getFeature(Otc::GameDoubleShopSellAmount))
            amount = msg->getU16();
        else
            amount = msg->getU8();

        goods.push_back(std::make_tuple(Item::create(itemId), amount));
    }

    if (rubinot)
        g_logger.info(stdext::format("[LOJA] carteira: %d itens, %d gold, sobraram %d bytes",
            size, (int)money, msg->getUnreadSize()));

    g_game.processPlayerGoods(money, goods);
}

void ProtocolGame::parseCloseNpcTrade(const InputMessagePtr&)
{
    g_game.processCloseNpcTrade();
}

void ProtocolGame::parseOwnTrade(const InputMessagePtr& msg)
{
    std::string name = g_game.formatCreatureName(msg->getString());
    int count = msg->getU8();

    std::vector<ItemPtr> items(count);
    for (int i = 0; i < count; i++)
        items[i] = getItem(msg);

    g_game.processOwnTrade(name, items);
}

void ProtocolGame::parseCounterTrade(const InputMessagePtr& msg)
{
    std::string name = g_game.formatCreatureName(msg->getString());
    int count = msg->getU8();

    std::vector<ItemPtr> items(count);
    for (int i = 0; i < count; i++)
        items[i] = getItem(msg);

    g_game.processCounterTrade(name, items);
}

void ProtocolGame::parseCloseTrade(const InputMessagePtr&)
{
    g_game.processCloseTrade();
}

void ProtocolGame::parseWorldLight(const InputMessagePtr& msg)
{
    Light light;
    light.intensity = msg->getU8();
    light.color = msg->getU8();

    g_map.setLight(light);
    g_stateBridge.onWorldLight(light.intensity, light.color); // [SSP]

    // [LUZMUNDO] Confirma o que/quando o RubinOT manda de luz-de-mundo. Se esta
    // linha NAO aparece nos primeiros segundos apos o login (so depois, via
    // broadcast de dia/noite), o "mapa preto pos-reload" era a janela sem luz --
    // e o default de dia em Map::init() a cobre. Se aparece com intensity baixa,
    // e dia/noite legitimo. Cap para nao afogar o log.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        static int s_luz = 0;
        if (++s_luz <= 20 || (s_luz % 50) == 0)
            g_logger.error(stdext::format("[LUZMUNDO] #%d m=%u intensity=%d color=%d",
                s_luz, s_msgCount, (int)light.intensity, (int)light.color));
    }
}

void ProtocolGame::parseMagicEffect(const InputMessagePtr& msg)
{
    Position pos = getPosition(msg);
    if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1203) {
        // RubinOT (FUN_140522ef0): mesmo laco do Tibia 12.x, com quatro
        // diferencas -- ids sao u16 (nao u8), cada entrada carrega 1 byte extra
        // proprietario, existe o tipo 6 (som) e ha SEMPRE um u8 depois do
        // END_LOOP. Sem isso o parser sobrava 2 bytes por entrada, o resto da
        // mensagem virava opcode ("unhandled-opcode 0x02 prev=0x83") e as fatias
        // de mapa que vinham na mesma mensagem eram descartadas: os retangulos
        // pretos. Layout validado contra 259 pacotes 0x83 reais, byte-exato.
        const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);
        // [EFX-0x83] (06/09/2026) MEDIDO, para nao repetir a hipotese errada:
        // cheguei a suspeitar que a area de uma magia viesse num UNICO 0x83 com
        // varios CREATE_EFFECT separados por DELTA, e que ignorar o DELTA
        // empilhasse tudo num tile. Isso foi REFUTADO com dado: medindo o tamanho
        // consumido de 283.263 pacotes 0x83 reais (rastro [op], client_log.txt), o
        // histograma tem so quatro valores -- 12B x123931, 15B x158381, 16B x634 e
        // 8B x317 -- e o maximo absoluto e 16 bytes. Uma entrada CREATE_EFFECT
        // custa 4 bytes, entao NUNCA existiu um 0x83 com duas entradas de efeito.
        // O RubinOT pinta area como N pacotes 0x83 INDEPENDENTES, cada um com
        // posicao ABSOLUTA (visto nos bytes: dois pacotes seguidos com efeito 13
        // em 32338,32222,7 e 32338,32223,7; rajadas de ate 75 numa mensagem).
        // O DELTA aparece so colado a missil (DISTREV) e som, 180/180 vezes, e
        // vale 0 em 180/180 -- por isso ele continua sendo lido e descartado.
        // O log abaixo conta quantos 0x83 chegam PERTO DO JOGADOR: e o que separa
        // "o servidor mandou 1 efeito" de "chegaram 9 e o client nao desenhou".
        const Position posBase = pos;
        int nEfeitos = 0, nDeltas = 0, nDeltaNaoZero = 0;
        std::string traco;
        Otc::MagicEffectsType_t effectType = (Otc::MagicEffectsType_t)msg->getU8();
        while (effectType != Otc::MAGIC_EFFECTS_END_LOOP) {
            if (effectType == Otc::MAGIC_EFFECTS_DELTA) {
                const uint8 d = msg->getU8();
                nDeltas++;
                if (d != 0) nDeltaNaoZero++;
                if (traco.size() < 180) traco += stdext::format("D%02x ", (int)d);
            } else if (effectType == Otc::MAGIC_EFFECTS_DELAY) {
                const uint8 a = msg->getU8();
                if (traco.size() < 180) traco += stdext::format("A%02x ", (int)a);
            } else if (effectType == Otc::MAGIC_EFFECTS_CREATE_DISTANCEEFFECT) {
                int shotId = rubinot ? (int)msg->getU16() : (int)msg->getU8();
                int8_t offsetX = static_cast<int8_t>(msg->getU8());
                int8_t offsetY = static_cast<int8_t>(msg->getU8());
                if (rubinot) msg->getU8();                  // extra (Missile+0xF4)
                if (!g_things.isValidDatId(shotId, ThingCategoryMissile)) {
                    static int s_mis = 0;
                    if (++s_mis <= 60 || (s_mis % 100) == 0)
                        g_logger.error(stdext::format(
                            "[MISSIL-DESCARTADO] #%d id=%d recusado por isValidDatId em %s",
                            s_mis, shotId, stdext::to_string(pos).c_str()));
                }
                if (g_things.isValidDatId(shotId, ThingCategoryMissile)) {
                    MissilePtr missile = MissilePtr(new Missile());
                    missile->setId(shotId);
                    missile->setPath(pos, Position(pos.x + offsetX, pos.y + offsetY, pos.z));
                    g_map.addThing(missile, pos);
                }
            } else if (effectType == Otc::MAGIC_EFFECTS_CREATE_DISTANCEEFFECT_REVERSED) {
                int shotId = rubinot ? (int)msg->getU16() : (int)msg->getU8();
                if (rubinot) msg->getU8();                  // extra vem ANTES dos offsets
                int8_t offsetX = static_cast<int8_t>(msg->getU8());
                int8_t offsetY = static_cast<int8_t>(msg->getU8());
                if (g_things.isValidDatId(shotId, ThingCategoryMissile)) {
                    MissilePtr missile = MissilePtr(new Missile());
                    missile->setId(shotId);
                    Position from(pos.x + offsetX, pos.y + offsetY, pos.z);
                    missile->setPath(from, pos);
                    g_map.addThing(missile, rubinot ? from : pos);
                }
            } else if (effectType == Otc::MAGIC_EFFECTS_CREATE_EFFECT) {
                int effectId = rubinot ? (int)msg->getU16() : (int)msg->getU8();
                if (rubinot) msg->getU8();                  // extra (Effect+0xE0)
                if (g_things.isValidDatId(effectId, ThingCategoryEffect)) {
                    EffectPtr effect = EffectPtr(new Effect());
                    effect->setId(effectId);
                    g_map.addThing(effect, pos);
                    nEfeitos++;
                    if (traco.size() < 180) traco += stdext::format("E%d@%d,%d ", effectId, pos.x, pos.y);
                } else {
                    // FILTRO MUDO -- e por aqui que o efeito some.
                    //
                    // Sintoma relatado: "nao estou vendo os spells sairem,
                    // exura gran, exori frigo, nem os danos". Esses dois sao
                    // centrados no PROPRIO jogador, entao nao dependem da
                    // criatura -- o problema e o efeito nao ser desenhado.
                    //
                    // O laco esta parseando certo (zero "tipo de efeito
                    // desconhecido" em todo o log), ou seja o id CHEGA. Ele e
                    // recusado por isValidDatId, que compara contra o .dat
                    // carregado. Se o RubinOT usa ids de efeito acima do que o
                    // nosso Tibia.dat tem, todo efeito novo cai aqui em
                    // silencio -- e ate agora nao havia uma linha de log
                    // dizendo isso.
                    static int s_efx = 0;
                    static int s_maxVisto = 0;
                    if (effectId > s_maxVisto) s_maxVisto = effectId;
                    if (++s_efx <= 60 || (s_efx % 100) == 0)
                        g_logger.error(stdext::format(
                            "[EFEITO-DESCARTADO] #%d id=%d recusado por isValidDatId "
                            "(maior id recusado ate agora=%d) em %s",
                            s_efx, effectId, s_maxVisto, stdext::to_string(pos).c_str()));
                }
            } else if (rubinot && effectType == Otc::MAGIC_EFFECTS_CREATE_SOUND_MAIN_EFFECT) {
                msg->getU8();    // source
                msg->getU16();   // soundId
                msg->getU8();    // extra
            } else {
                g_logger.debug(stdext::format("0x83: tipo de efeito desconhecido %d", (int)effectType));
            }
            effectType = (Otc::MagicEffectsType_t)msg->getU8();
        }
        if (rubinot)
            msg->getU8();   // byte apos o END_LOOP, lido sempre (mesmo com lista vazia)
        // Loga cada 0x83 que cai a <= 8 tiles do jogador (corta o ruido de efeito
        // de outros players -- sao centenas de milhares por sessao longa). Com uma
        // magia de area, uma rajada de N linhas com N posicoes distintas prova que
        // o servidor mandou a area; UMA linha so prova que ele recusou (o POFF de
        // recusa e um efeito unico no tile do lancador).
        {
            const LocalPlayerPtr& lp = g_game.getLocalPlayer();
            const bool perto = lp && lp->getPosition().isValid() && posBase.isValid() &&
                lp->getPosition().z == posBase.z &&
                std::abs((int)lp->getPosition().x - (int)posBase.x) <= 8 &&
                std::abs((int)lp->getPosition().y - (int)posBase.y) <= 8;
            static int s_efx = 0;
            if (perto && ++s_efx <= 600)
                g_logger.error(stdext::format(
                    "[EFX-0x83] #%d m=%u pos=%s efeitos=%d deltas=%d(nz=%d) traco=[%s]",
                    s_efx, s_msgCount, stdext::to_string(posBase).c_str(),
                    nEfeitos, nDeltas, nDeltaNaoZero, traco.c_str()));
        }
        return;
    }

    int effectId;
    if (g_game.getFeature(Otc::GameMagicEffectU16))
        effectId = msg->getU16();
    else
        effectId = msg->getU8();

    if (!g_things.isValidDatId(effectId, ThingCategoryEffect)) {
        // MIRACLE: silent skip
        return;
    }

    EffectPtr effect = EffectPtr(new Effect());
    effect->setId(effectId);
    g_map.addThing(effect, pos);
}

void ProtocolGame::parseAnimatedText(const InputMessagePtr& msg)
{
    Position position = getPosition(msg);
    int color = msg->getU8();
    std::string font;
    if(g_game.getFeature(Otc::GameAnimatedTextCustomFont))
        font = msg->getString();
    std::string text = msg->getString();

    AnimatedTextPtr animatedText = AnimatedTextPtr(new AnimatedText);
    animatedText->setColor(color);
    animatedText->setText(text);
    if (font.size())
        animatedText->setFont(font);

    g_map.addThing(animatedText, position);
}

void ProtocolGame::parseDistanceMissile(const InputMessagePtr& msg)
{
    Position fromPos = getPosition(msg);
    Position toPos = getPosition(msg);
    int shotId;
    if (g_game.getFeature(Otc::GameDistanceEffectU16))
        shotId = msg->getU16();
    else
        shotId = msg->getU8();

    if (!g_things.isValidDatId(shotId, ThingCategoryMissile)) {
        // MIRACLE: silent skip
        return;
    }

    MissilePtr missile = MissilePtr(new Missile());
    missile->setId(shotId);
    missile->setPath(fromPos, toPos);
    g_map.addThing(missile, fromPos);
}

void ProtocolGame::parseCreatureMark(const InputMessagePtr& msg)
{
    uint id = msg->getU32();
    int color = msg->getU8();

    CreaturePtr creature = sdCriaturaPorId(id);
    if (creature)
        creature->addTimedSquare(color);
    // MIRACLE: silent ignore — unknown creatures spam thousands of errors/sec and freeze WASM
}

void ProtocolGame::parseTrappers(const InputMessagePtr& msg)
{
    int numTrappers = msg->getU8();

    if (numTrappers > 8)
        ;  // MIRACLE: silent skip

    for (int i = 0; i < numTrappers; ++i) {
        uint id = msg->getU32();
        CreaturePtr creature = sdCriaturaPorId(id);
        if (creature) {
            //TODO: set creature as trapper
        } else
            ;  // MIRACLE: silent skip — was flooding console
    }
}

void ProtocolGame::parseCreatureHealth(const InputMessagePtr& msg)
{
    uint id = msg->getU32();
    int healthPercent = msg->getU8();
    int8 manaPercent = -1;
    if (g_game.getFeature(Otc::GameCreaturesMana)) {
        if (msg->getU8() == 0x01) {
            manaPercent = msg->getU8();
        }
    }

    CreaturePtr creature = sdCriaturaPorId(id);
    {
        // [HP8C] diagnostico 16/10: rotworm fica hp=100 durante a luta. Mede se o
        // servidor manda 0x8C para o alvo e se o id resolve para uma criatura.
        static int s_hp = 0;
        if (++s_hp <= 400)
            g_logger.error(stdext::format("[HP8C] #%d m=%u id=%u pct=%d achou=%d nome='%s'",
                s_hp, s_msgCount, id, healthPercent, (int)(creature != nullptr),
                creature ? creature->getName().c_str() : ""));
    }
    if (creature) {
        // 0x8C endereca por ID, entao e a prova mais forte de que o servidor
        // ainda conhece esta criatura -- e e o pacote que chove durante uma luta.
        creature->marcarPacoteDoServidor();
        creature->setHealthPercent(healthPercent);
        if (g_game.getFeature(Otc::GameCreaturesMana)) {
            creature->setManaPercent(manaPercent);
        }
    }

    // some servers has a bug in get spectators and sends unknown creatures updates
    // so this code is disabled
    /*
    else
        ;  // MIRACLE: silent skip
    */
}

void ProtocolGame::parseCreatureLight(const InputMessagePtr& msg)
{
    uint id = msg->getU32();

    Light light;
    light.intensity = msg->getU8();
    light.color = msg->getU8();

    CreaturePtr creature = sdCriaturaPorId(id);
    if (creature)
        creature->setLight(light);
    // MIRACLE: silent ignore — unknown creatures spam thousands of errors/sec and freeze WASM
}

void ProtocolGame::parseCreatureOutfit(const InputMessagePtr& msg)
{
    uint id = msg->getU32();
    Outfit outfit = getOutfit(msg);
    // RubinOT: o 0x8E carrega o MESMO bloco de outfit do registro de criatura,
    // inclusive os 3 bytes de padding que getCreature ja pulava a mao. Sem eles
    // o 0x8E lia 3 bytes a menos (7 quando ha montaria) e TUDO que vinha depois
    // dele na mesma mensagem virava lixo.
    // Medido em 79 pacotes 0x8E das capturas: com mount==0 sobram exatamente 3
    // bytes ate o proximo opcode (0x92), com mount!=0 sobram 4+3.
    // Era a excecao "trace=[6d@17 8f@30 8e@39 00@53 00@58]" do client_log.
    if (g_game.getFeature(Otc::GameRubinotProtocol))
        msg->skipBytes(3);

    CreaturePtr creature = sdCriaturaPorId(id);
    if (creature)
        creature->setOutfit(outfit);
    // MIRACLE: silent ignore — unknown creatures spam thousands of errors/sec and freeze WASM
}

void ProtocolGame::parseCreatureSpeed(const InputMessagePtr& msg)
{
    uint id = msg->getU32();

    int baseSpeed = -1;
    if (g_game.getProtocolVersion() >= 1059)
        baseSpeed = msg->getU16();

    int speed = msg->getU16();

    CreaturePtr creature = sdCriaturaPorId(id);
    if (creature) {
        creature->setSpeed(speed);
        if (baseSpeed != -1)
            creature->setBaseSpeed(baseSpeed);
    }

    // some servers has a bug in get spectators and sends unknown creatures updates
    // so this code is disabled
    /*
    else
        ;  // MIRACLE: silent skip
    */
}

void ProtocolGame::parseCreatureSkulls(const InputMessagePtr& msg)
{
    uint id = msg->getU32();
    int skull = msg->getU8();

    CreaturePtr creature = sdCriaturaPorId(id);
    if (creature)
        creature->setSkull(skull);
    // MIRACLE: silent ignore — unknown creatures spam thousands of errors/sec and freeze WASM
}

void ProtocolGame::parseCreatureShields(const InputMessagePtr& msg)
{
    uint id = msg->getU32();
    int shield = msg->getU8();

    CreaturePtr creature = sdCriaturaPorId(id);
    if (creature)
        creature->setShield(shield);
    // MIRACLE: silent ignore — unknown creatures spam thousands of errors/sec and freeze WASM
}

void ProtocolGame::parseCreatureUnpass(const InputMessagePtr& msg)
{
    uint id = msg->getU32();
    bool unpass = msg->getU8();

    CreaturePtr creature = sdCriaturaPorId(id);
    if (creature)
        creature->setPassable(!unpass);
    // MIRACLE: silent ignore — unknown creatures spam thousands of errors/sec and freeze WASM
}

void ProtocolGame::parseEditText(const InputMessagePtr& msg)
{
    uint id = msg->getU32();

    int itemId;
    if (g_game.getProtocolVersion() >= 1010) {
        // TODO: processEditText with ItemPtr as parameter
        ItemPtr item = getItem(msg);
        itemId = item->getId();
    } else
        itemId = msg->getU16();

    int maxLength = msg->getU16();
    std::string text = msg->getString();

    std::string writer = msg->getString();

    if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() > 1240)
        msg->getU8();

    std::string date = "";
    if (g_game.getFeature(Otc::GameWritableDate))
        date = msg->getString();

    g_game.processEditText(id, itemId, maxLength, text, writer, date);
}

void ProtocolGame::parseEditList(const InputMessagePtr& msg)
{
    int doorId = msg->getU8();
    uint id = msg->getU32();
    const std::string& text = msg->getString();

    g_game.processEditList(id, doorId, text);
}

void ProtocolGame::parsePremiumTrigger(const InputMessagePtr& msg)
{
    int triggerCount = msg->getU8();
    std::vector<int> triggers;
    for (int i = 0; i < triggerCount; ++i) {
        triggers.push_back(msg->getU8());
    }

    if (g_game.getProtocolVersion() <= 1096) {
        /*bool something = */msg->getU8()/* == 1*/;
    }
}

void ProtocolGame::parsePreyFreeRolls(const InputMessagePtr& msg)
{
    int slot = msg->getU8();
    int timeLeft = msg->getU16();

    g_lua.callGlobalField("g_game", "onPreyFreeRolls", slot, timeLeft);
}

void ProtocolGame::parsePreyTimeLeft(const InputMessagePtr& msg)
{
    int slot = msg->getU8();
    int timeLeft = msg->getU16();

    g_lua.callGlobalField("g_game", "onPreyTimeLeft", slot, timeLeft);
}

void ProtocolGame::parsePreyData(const InputMessagePtr& msg)
{
    int slot = msg->getU8();
    Otc::PreyState_t state = (Otc::PreyState_t)msg->getU8();
    // [PREY] a janela abre vazia mas o parser nao acusa estado desconhecido nem
    // erro no Lua -- ou seja o dado chega e a UI nao monta. Registra slot,
    // estado e, na selecao, quantos monstros e quais nomes vieram.
    {
        static int s_prey = 0;
        if (s_prey < 30) {
            s_prey++;
            g_logger.error(stdext::format("[PREY] slot=%d estado=%d sobra=%d",
                slot, (int)state, msg->getUnreadSize()));
        }
    }
    if (state == Otc::PREY_STATE_LOCKED) {
        Otc::PreyUnlockState_t unlockState = (Otc::PreyUnlockState_t)msg->getU8();
        int timeUntilFreeReroll = g_game.getProtocolVersion() >= 1252 ? msg->getU32() : msg->getU16();
        uint8_t lockType = g_game.getFeature(Otc::GameTibia12Protocol) ? msg->getU8() : 0;
        return g_lua.callGlobalField("g_game", "onPreyLocked", slot, unlockState, timeUntilFreeReroll, lockType);
    } else if (state == Otc::PREY_STATE_INACTIVE) {
        int timeUntilFreeReroll = g_game.getProtocolVersion() >= 1252 ? msg->getU32() : msg->getU16();
        uint8_t lockType = g_game.getFeature(Otc::GameTibia12Protocol) ? msg->getU8() : 0;
        return g_lua.callGlobalField("g_game", "onPreyInactive", slot, timeUntilFreeReroll, lockType);
    } else if (state == Otc::PREY_STATE_ACTIVE) {
        std::string currentHolderName = msg->getString();
        Outfit currentHolderOutfit = getOutfit(msg, true);
        Otc::PreyBonusType_t bonusType = (Otc::PreyBonusType_t)msg->getU8();
        int bonusValue = msg->getU16();
        int bonusGrade = msg->getU8();
        int timeLeft = msg->getU16();
        int timeUntilFreeReroll = g_game.getProtocolVersion() >= 1252 ? msg->getU32() : msg->getU16();
        uint8_t lockType = g_game.getFeature(Otc::GameTibia12Protocol) ? msg->getU8() : 0;
        return g_lua.callGlobalField("g_game", "onPreyActive", slot, currentHolderName, currentHolderOutfit, bonusType, bonusValue, bonusGrade, timeLeft, timeUntilFreeReroll, lockType);
    } else if (state == Otc::PREY_STATE_SELECTION || state == Otc::PREY_STATE_SELECTION_CHANGE_MONSTER) {
        Otc::PreyBonusType_t bonusType = Otc::PREY_BONUS_NONE;
        int bonusValue = -1, bonusGrade = -1;
        if (state == Otc::PREY_STATE_SELECTION_CHANGE_MONSTER) {
            bonusType = (Otc::PreyBonusType_t)msg->getU8();
            bonusValue = msg->getU16();
            bonusGrade = msg->getU8();
        }
        std::vector<std::string> names;
        std::vector<Outfit> outfits;
        int selectionSize = msg->getU8();
        for (int i = 0; i < selectionSize; ++i) {
            names.push_back(msg->getString());
            outfits.push_back(getOutfit(msg, true));
        }
        {
            static int s_sel = 0;
            if (s_sel < 12) {
                s_sel++;
                std::string quais;
                for (size_t i = 0; i < names.size(); ++i)
                    quais += names[i] + "(" + std::to_string(outfits[i].getId()) + ") ";
                g_logger.error(stdext::format("[PREY] selecao slot=%d n=%d: %s| sobra=%d",
                    slot, selectionSize, quais.c_str(), msg->getUnreadSize()));
            }
        }
        int timeUntilFreeReroll = g_game.getProtocolVersion() >= 1252 ? msg->getU32() : msg->getU16();
        uint8_t lockType = g_game.getFeature(Otc::GameTibia12Protocol) ? msg->getU8() : 0;
        return g_lua.callGlobalField("g_game", "onPreySelection", slot, bonusType, bonusValue, bonusGrade, names, outfits, timeUntilFreeReroll, lockType);
    } else if (state == Otc::PREY_ACTION_CHANGE_FROM_ALL) {
        Otc::PreyBonusType_t bonusType = (Otc::PreyBonusType_t)msg->getU8();
        int bonusValue = msg->getU16();
        int bonusGrade = msg->getU8();
        int count = msg->getU16();
        std::vector<int> races;
        for (int i = 0; i < count; ++i) {
            races.push_back(msg->getU16());
        }
        int timeUntilFreeReroll = g_game.getProtocolVersion() >= 1252 ? msg->getU32() : msg->getU16();
        uint8_t lockType = g_game.getFeature(Otc::GameTibia12Protocol) ? msg->getU8() : 0;
        return g_lua.callGlobalField("g_game", "onPreyChangeFromAll", slot, bonusType, bonusValue, bonusGrade, races, timeUntilFreeReroll, lockType);
    } else if (state == Otc::PREY_STATE_SELECTION_FROMALL) {
        int count = msg->getU16();
        std::vector<int> races;
        for (int i = 0; i < count; ++i) {
            races.push_back(msg->getU16());
        }
        int timeUntilFreeReroll = g_game.getProtocolVersion() >= 1252 ? msg->getU32() : msg->getU16();
        uint8_t lockType = g_game.getFeature(Otc::GameTibia12Protocol) ? msg->getU8() : 0;
        return g_lua.callGlobalField("g_game", "onPreyChangeFromAll", slot, races, timeUntilFreeReroll, lockType);
    } else {
        g_logger.error(stdext::format("Unknown prey data state: %i", (int)state));
    }
}


void ProtocolGame::parsePreyPrices(const InputMessagePtr& msg)
{
    int price = msg->getU32();
    int wildcard = -1, directly = -1;
    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        wildcard = msg->getU8();
        directly = msg->getU8();
        // RubinOT (FUN_140529f30): o handler PARA aqui. Le u32 e, sob a mesma
        // feature que ja liga os dois u8, mais nada -- 6 bytes de payload, nao
        // 16. O bloco ">= 1230" (2x u32 + 2x u8) nao existe neste fork e comia
        // 10 bytes do pacote seguinte: no log era
        // "[op] 0xe9 @58187" seguido de "opcode=0x00 prev=0xe9 unread=1836".
        // Fechamento em C:/dev/sess/109.61.94.18_7172_207/msg_0004.bin @44396:
        //   e9 e4570000 01 05 | 63 cb0f0000 01 | 98 01000000 01 | a2 ...
        // o 0x63 (ClientCheck) e o 0x98 (News) so caem no lugar se o 0xE9 tiver
        // 6 bytes; e o 0xA2 seguinte fecha contra a mensagem isolada de 42
        // bytes "a2 <10> a9 01 01 1a00 'Within Active Resting Area'".
        if (!g_game.getFeature(Otc::GameRubinotProtocol) &&
            g_game.getProtocolVersion() >= 1230) {
            msg->getU32();
            msg->getU32();
            msg->getU8();
            msg->getU8();
        }
    }
    g_lua.callGlobalField("g_game", "onPreyPrice", price, wildcard, directly);
}

void ProtocolGame::parseStoreOfferDescription(const InputMessagePtr& msg)
{
    msg->getU32(); // offer id
    msg->getString(); // description
}


void ProtocolGame::parsePlayerInfo(const InputMessagePtr& msg)
{
    // ---- RubinOT / Cellenium 1520 -- opcode 0x9F ----------------------------
    // Handler FUN_14052a430 do rubinot_dx.exe, traduzido instrucao a instrucao.
    // Registro de 12 + 2*N bytes (N = spellCount):
    //   u8 premium | u32 premiumExpiration | u8 vocation | u8 hasReachedMain
    //   u16 spellCount | u16 spellId x N | u8 magicShieldActive
    //   u8 spellArea  (CONDICIONAL: so existe se peekU8() <= 1)
    //
    // A diferenca que quebrava tudo: os spellIds sao u16 neste fork (o binario
    // so usa o ramo u8 quando clientVersion < 0x51e). Lendo u8 o parser parava
    // 13 bytes depois do inicio, caia num 0x00 -- que nao existe no switch -- e
    // o default drenava ~44 KB, engolindo o bestiario, os slots de prey, o
    // forge, os grupos de VIP e as mensagens de texto do login.
    //
    // Fechamento em 13 amostras (2 servidores, 2 chars, N=3 e N=75):
    //   0x9F (12+2N) -> 0xC1 (3B) -> 0x32/0x0C (43890B) -> 0xE8 ... fim exato.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        const bool premiumFlag = msg->getU8() != 0;
        msg->getU32();                        // premiumExpiration (unix)
        const int voc = msg->getU8();
        msg->getU8();                         // hasReachedMain (libera a prey window)

        const int nSpells = msg->getU16();
        std::vector<int> spellList;
        spellList.reserve(nSpells);
        for (int i = 0; i < nSpells; ++i)
            spellList.push_back(msg->getU16());

        msg->getU8();                         // magicShieldActive

        // O binario faz peek e so consome o byte se ele for <= 1.
        if (msg->getUnreadSize() > 0 && msg->peekU8() <= 1) {
            const bool spellArea = msg->getU8() == 1;
            g_lua.callGlobalField("g_game", "onUpdateSpellArea", spellArea);
        }

        m_localPlayer->setPremium(premiumFlag);
        m_localPlayer->setVocation(voc);
        m_localPlayer->setSpells(spellList);
        return;
    }

    bool premium = msg->getU8(); // premium
    if (g_game.getFeature(Otc::GamePremiumExpiration))
        /*int premiumEx = */msg->getU32(); // premium expiration used for premium advertisement
    int vocation = msg->getU8(); // vocation

    if (g_game.getFeature(Otc::GamePrey)) {
        /*bool preyEnabled = */msg->getU8()/* > 0*/;
    }

    int spellCount = msg->getU16();
    std::vector<int> spells;
    for (int i = 0; i < spellCount; ++i)
        spells.push_back(msg->getU8()); // spell id

    m_localPlayer->setPremium(premium);
    m_localPlayer->setVocation(vocation);
    m_localPlayer->setSpells(spells);
    g_stateBridge.emitPlayerState(); // [SSP]
}

void ProtocolGame::parsePlayerStats(const InputMessagePtr& msg)
{
    sdLoginMarco("primeiro 0xA0 (stats do jogador)", -1);
    // RubinOT 0xA0 -- 63 bytes de payload. Layout decodificado contra valores
    // conhecidos da conta (hp 855/895, cap 1005, exp 54.826.840, level 150,
    // mana 4345/4350, speed 720), nao por tentativa:
    //   @0  u32 health      @20 u16 level      @32 u32 mana
    //   @4  u32 maxHealth   @22 u8  levelPct   @36 u32 maxMana
    //   @8  u32 cap*100     @23..31 (9B)       @40..46 (7B)
    //   @12 u64 experience                     @47 u32 speed   @51..62 (12B)
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        double health     = msg->getU32();
        double maxHealth  = msg->getU32();
        double freeCap    = msg->getU32() / 100.0;
        double experience = (double)msg->getU64();
        double level      = msg->getU16();
        double levelPct   = msg->getU8();
        msg->skipBytes(9);
        double mana       = msg->getU32();
        double maxMana    = msg->getU32();
        // Cauda decodificada contra a captura, seguindo a ordem canonica do
        // Tibia 12 (ver o ramo generico logo abaixo: soul, stamina, baseSpeed,
        // regeneration, offlineTraining, storeXpBoost):
        //   @40 u8  soul      = 200
        //   @41 u16 stamina   = 2520  (42h, o maximo)
        //   @43 u16 speed     = 259
        //   @45 u16 regen     = 0
        //   @47 u16 training  = 720   (12h, o teto do offline training)
        //   @49 u16 storeXpBoost   @51 u8 canBuyMore   @52..62 (11B)
        //
        // Antes daqui saia um u32 lido em @47, ou seja o campo de TREINO era
        // usado como speed (dava 720) e o treino ficava sem ler, aparecendo
        // como -1:59 na janela de skills. Um erro so, dois sintomas.
        double soul       = msg->getU8();
        double stamina    = msg->getU16();
        double speed      = msg->getU16();
        double regen      = msg->getU16();
        double training   = msg->getU16();
        double storeXpBoost = msg->getU16();  // remainingStoreXpBoostSeconds (contagem do "Store Boost" nos skills)
        msg->getU8();     // canBuyMoreStoreXpBoosts
        msg->skipBytes(11);

        m_localPlayer->setHealth(health, maxHealth);
        m_localPlayer->setFreeCapacity(freeCap);
        m_localPlayer->setTotalCapacity(freeCap);
        m_localPlayer->setExperience(experience);
        m_localPlayer->setLevel(level, levelPct);
        m_localPlayer->setMana(mana, maxMana);
        m_localPlayer->setSoul(soul);
        m_localPlayer->setStamina(stamina);
        m_localPlayer->setBaseSpeed(speed);
        m_localPlayer->setSpeed(speed);
        m_localPlayer->setRegenerationTime(regen);
        m_localPlayer->setOfflineTrainingTime(training);
        m_localPlayer->setStoreXpBoostTime(storeXpBoost);
        // [STOREBOOST] TEMPORARIO -- confirmar que o servidor manda o tempo do
        // boost no 0xA0 e que ele cai por XP (kill), nao por relogio. Logando
        // junto a experience: se boost baixar sempre que exp sobe, esta certo e
        // o offset tambem. Remover apos confirmar em jogo.
        {
            static int s_sb = 0; static double s_lastExp = -1, s_lastBoost = -1;
            if (experience != s_lastExp || storeXpBoost != s_lastBoost) {
                if (++s_sb <= 60)
                    g_logger.error(stdext::format("[STOREBOOST] #%d boost=%d (%02d:%02d:%02d) exp=%.0f dExp=%.0f",
                        s_sb, (int)storeXpBoost, (int)storeXpBoost/3600, ((int)storeXpBoost%3600)/60, (int)storeXpBoost%60,
                        experience, s_lastExp < 0 ? 0.0 : experience - s_lastExp));
                s_lastExp = experience; s_lastBoost = storeXpBoost;
            }
        }
        return;
    }

    // MIRACLE 7.4 parsePlayerStats (opcode 0xa0) — decompiled from FUN_00588d40
    // and cross-checked against live captures. Fixed 31-byte layout, all small
    // types (the previous build wrongly enabled the GameDouble* features which
    // made it read u32/u64 fields and desync by ~24 bytes):
    //   u16 hp, u16 maxHp, u32 capacity(*100), u32 experience, u16 level,
    //   u8 levelPct, u16 mana, u16 maxMana, u8 magicLvl, u8 magicBase,
    //   u8 magicPct, u8 soul, u16 stamina, u16 speed, u16 regeneration
    if (g_game.getFeature(Otc::GameMiracleLoginLayout)) {
        double health     = msg->getU16();
        double maxHealth   = msg->getU16();
        double freeCap     = msg->getU32() / 100.0;
        double experience  = msg->getU32();
        double level       = msg->getU16();
        double levelPct    = msg->getU8();
        double mana        = msg->getU16();
        double maxMana     = msg->getU16();
        double magicLevel  = msg->getU8();
        double baseMagic   = msg->getU8();
        double magicPct    = msg->getU8();
        double soul        = msg->getU8();
        double stamina     = msg->getU16();
        double speed       = msg->getU16();
        double regen       = msg->getU16();

        m_localPlayer->setHealth(health, maxHealth);
        m_localPlayer->setFreeCapacity(freeCap);
        m_localPlayer->setTotalCapacity(freeCap);
        m_localPlayer->setExperience(experience);
        m_localPlayer->setLevel(level, levelPct);
        m_localPlayer->setMana(mana, maxMana);
        m_localPlayer->setMagicLevel(magicLevel, magicPct);
        m_localPlayer->setBaseMagicLevel(baseMagic);
        m_localPlayer->setSoul(soul);
        m_localPlayer->setStamina(stamina);
        m_localPlayer->setBaseSpeed(speed);
        m_localPlayer->setSpeed(speed);
        m_localPlayer->setRegenerationTime(regen);
        return;
    }

    double health;
    double maxHealth;

    if (g_game.getFeature(Otc::GameDoubleHealth)) {
        health = msg->getU32();
        maxHealth = msg->getU32();
    } else {
        health = msg->getU16();
        maxHealth = msg->getU16();
    }
    NDBG("  parsePlayerStats: hp=" << (int)health << "/" << (int)maxHealth << " unread=" << msg->getUnreadSize());

    double freeCapacity;
    if (g_game.getFeature(Otc::GameDoubleFreeCapacity))
        freeCapacity = msg->getU32() / 100.0;
    else
        freeCapacity = msg->getU16() / 100.0;

    double totalCapacity = freeCapacity;
    if (g_game.getFeature(Otc::GameTotalCapacity) && !g_game.getFeature(Otc::GameTibia12Protocol))
        totalCapacity = msg->getU32() / 100.0;

    double experience;
    if (g_game.getFeature(Otc::GameDoubleExperience))
        experience = msg->getU64();
    else
        experience = msg->getU32();

    double level;
    if (g_game.getFeature(Otc::GameDoubleLevel))
        level = msg->getU32();
    else
        level = msg->getU16();

    double levelPercent = msg->getU8();

    if (g_game.getFeature(Otc::GameExperienceBonus)) {
        if (g_game.getProtocolVersion() <= 1096) {
            /*double experienceBonus = */msg->getDouble();
        } else {
            /*int baseXpGain = */msg->getU16();
            if (!g_game.getFeature(Otc::GameTibia12Protocol)) {
                /*int voucherAddend = */msg->getU16();
            }
            /*int grindingAddend = */msg->getU16();
            /*int storeBoostAddend = */ msg->getU16();
            /*int huntingBoostFactor = */ msg->getU16();
        }
    }

    double mana;
    double maxMana;

    if (g_game.getFeature(Otc::GameDoubleHealth)) {
        mana = msg->getU32();
        maxMana = msg->getU32();
    } else {
        mana = msg->getU16();
        maxMana = msg->getU16();
    }

    double magicLevel = 0;
    if (!g_game.getFeature(Otc::GameTibia12Protocol)) {
        if (g_game.getFeature(Otc::GameDoubleMagicLevel))
            magicLevel = msg->getU16();
        else
            magicLevel = msg->getU8();
    }

    double baseMagicLevel = 0;
    if (!g_game.getFeature(Otc::GameTibia12Protocol)) {
        if (g_game.getFeature(Otc::GameSkillsBase))
            baseMagicLevel = msg->getU8();
        else
            baseMagicLevel = magicLevel;
    }

    double magicLevelPercent = 0;
    if (!g_game.getFeature(Otc::GameTibia12Protocol))
        magicLevelPercent = msg->getU8();

    double soul;
    if (g_game.getFeature(Otc::GameDoubleSoul))
        soul = msg->getU16();
    else
        soul = msg->getU8();

    double stamina = 0;
    if (g_game.getFeature(Otc::GamePlayerStamina))
        stamina = msg->getU16();

    double baseSpeed = 0;
    if (g_game.getFeature(Otc::GameSkillsBase))
        baseSpeed = msg->getU16();

    double regeneration = 0;
    if (g_game.getFeature(Otc::GamePlayerRegenerationTime))
        regeneration = msg->getU16();

    double training = 0;
    if (g_game.getFeature(Otc::GameOfflineTrainingTime)) {
        training = msg->getU16();
        if (g_game.getProtocolVersion() >= 1097) {
            /*int remainingStoreXpBoostSeconds = */msg->getU16();
            /*bool canBuyMoreStoreXpBoosts = */msg->getU8();
        }
    }

    m_localPlayer->setHealth(health, maxHealth);
    m_localPlayer->setFreeCapacity(freeCapacity);
    if (!g_game.getFeature(Otc::GameTibia12Protocol))
        m_localPlayer->setTotalCapacity(totalCapacity);
    m_localPlayer->setExperience(experience);
    m_localPlayer->setLevel(level, levelPercent);
    m_localPlayer->setMana(mana, maxMana);
    if (!g_game.getFeature(Otc::GameTibia12Protocol)) {
        m_localPlayer->setMagicLevel(magicLevel, magicLevelPercent);
        m_localPlayer->setBaseMagicLevel(baseMagicLevel);
    }
    m_localPlayer->setStamina(stamina);
    m_localPlayer->setSoul(soul);
    m_localPlayer->setBaseSpeed(baseSpeed);
    m_localPlayer->setRegenerationTime(regeneration);
    m_localPlayer->setOfflineTrainingTime(training);
    g_stateBridge.emitPlayerState(); // [SSP]
}

void ProtocolGame::parsePlayerSkills(const InputMessagePtr& msg)
{
    // ---- RubinOT / Cellenium 1520 — o 0xA1 tem TAMANHO VARIAVEL -------------
    // Payload de 143 bytes (registro 144) ou 155 (registro 156). NAO ha outras
    // variantes: a unica parte variavel e a lista [u8 id][CINT] no fim, cujo
    // contador vale 0 (-> 143) ou 2 (-> 143 + 2*6 = 155).
    //
    // O que quebrou DE NOVO: logo depois do primeiro CINT da cauda vem um u8
    // CRU, nao um CINT. Em todas as capturas antigas esse byte era 0x00, que o
    // leitor de CINT engolia como "len=0" -- indistinguivel. No char atual ele
    // vale 0x02, entao o leitor consumia 2 bytes extras, caia em cima de um
    // 0xFF e o lia como len=255. Dai em diante tudo desanda:
    //   - mensagem isolada de 144 bytes -> "opcode=0xa1 unread=0: eof reached"
    //   - no burst de login -> o contador da lista variavel cai em lixo e o
    //     loop [u8 id][CINT] come milhares de bytes: trace a1@8869 -> 39@14698,
    //     5829 bytes drenados, e o mapa da cidade nova nunca chega.
    //
    // Fechamento do modelo abaixo: 58/58 sitios (54 registros nas capturas
    // decifradas de sess/ + recovered_msgs/, mais os 4 dumps hex do
    // client_log.txt que derrubavam o modelo antigo), todos pousando em 0x9C
    // (Blessings), 0xA0 (PlayerData) ou no fim exato da mensagem.
    // O modelo antigo fechava 54/58 -- exatamente os 4 casos do log falhavam,
    // sempre com "cint len 255" no byte +86 do payload.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        // Menor registro bem-formado (lista variavel vazia). So e usado como
        // rede de seguranca quando a caminhada detecta desincronia.
        static const int RUBINOT_SKILLS_MIN = 143;

        const int start  = msg->getReadPos();
        const int msgEnd = start + msg->getUnreadSize();
        bool desync = false;

        // Le n bytes LE, mas SO se couberem no que resta da mensagem. Nenhum
        // campo desconhecido pode mais arrastar o parser para fora do registro.
        auto take = [&](int n) -> uint32 {
            if (desync || n < 0 || n > msg->getUnreadSize()) { desync = true; return 0; }
            uint32 v = 0;
            for (int i = 0; i < n; ++i) {
                uint8 b = msg->getU8();
                if (i < 4) v |= (uint32)b << (8 * i);
            }
            return v;
        };

        // CINT: [u8 len][len bytes LE]. len valido e 0..4 (observado 0,1,2,4).
        // Qualquer len maior significa que ja estamos fora de sincronia -- e o
        // 0xFF que drenava a mensagem cai exatamente aqui.
        auto cint = [&]() -> uint32 {
            if (desync || msg->getUnreadSize() < 1) { desync = true; return 0; }
            uint8 n = msg->getU8();
            if (n > 4) { desync = true; return 0; }
            return take(n);
        };

        // 8 blocos de (u16 level, u16 base, u16 ?, u16 percent x100).
        // Bloco 0 = magic level; blocos 1..7 = Fist..Fishing.
        int mLevel   = (int)take(2);
        int mBase    = (int)take(2);
        take(2);                             // igual ao level nas capturas (INCERTO)
        int mPercent = (int)take(2) / 100;   // vem multiplicado por 100
        m_localPlayer->setMagicLevel(mLevel, mPercent);
        m_localPlayer->setBaseMagicLevel(mBase);

        for (int s = Otc::Fist; s <= Otc::Fishing; ++s) {
            int level   = (int)take(2);
            int base    = (int)take(2);
            take(2);
            int percent = (int)take(2) / 100;
            m_localPlayer->setSkill((Otc::Skill)s, level, percent);
            m_localPlayer->setBaseSkill((Otc::Skill)s, base);
        }

        take(1);                             // desconhecido (0x00 nas capturas)
        uint32 cap = take(4);                // totalCapacity x100
        take(4);                             // baseCapacity x100
        m_localPlayer->setTotalCapacity(cap / 100.0);

        take(5);                             // tamanho provado, split INCERTO
        cint();
        take(1);                             // <<< AQUI: u8 CRU, nao CINT.
                                             // 0x00 em sess/*, 0x02 no char do log.
        for (int i = 0; i < 5; ++i) cint();
        take(6);                             // provavelmente [u16][u32]
        for (int i = 0; i < 2; ++i) cint();
        take(1); take(1);                    // 0x00 em todas as capturas

        uint32 n = take(1);                  // contador da lista variavel (0 ou 2)
        for (uint32 i = 0; i < n && !desync; ++i) { take(1); cint(); }  // [u8 id][CINT]
        for (int i = 0; i < 3; ++i) cint();  // cauda fixa

        // [LOGIN-MAPA] despeja SEMPRE (nao so em desync): a sonda anterior provou
        // que o parser NAO desanda -- ele acha que leu certo e para cedo. Logo
        // depois do registro ja aparece lista de u32 (f5 88 00 00 = 35061,
        // a9 9c 00 00 = 40105), ids de item que o modelo da cauda nao preve.
        // Precisamos do registro inteiro MAIS o que vem depois para fechar.
        {
            static int s_dump = 0;
            if (s_dump < 4) {
                s_dump++;
                const int fim = (int)msg->getReadPos() - (int)msg->getHeaderPos();
                std::string rec, dep, ant;
                const std::string buf = msg->getBuffer();
                // 32 bytes ANTES do registro: comparando os dois despejos, o
                // registro dentro do burst de login vem 2 bytes deslocado em
                // relacao ao isolado (falta um "18 00" no inicio). Quem consome
                // esses 2 bytes a mais esta aqui atras.
                for (int i = std::max(0, (int)start - 32); i < (int)start && i < (int)buf.size(); i++)
                    ant += stdext::format("%02x ", (int)(uint8)buf[i]);
                for (int i = (int)start; i < fim && i < (int)buf.size(); i++)
                    rec += stdext::format("%02x ", (int)(uint8)buf[i]);
                for (int i = fim; i < fim + 320 && i < (int)buf.size(); i++)
                    dep += stdext::format("%02x ", (int)(uint8)buf[i]);
                g_logger.error(stdext::format(
                    "[LOGIN-MAPA] skills #%d desandou=%d start=%d fim=%d lidos=%d fimMsg=%d | ANTES: %s | REG: %s | DEPOIS: %s",
                    s_dump, (int)desync, (int)start, fim, fim - (int)start, (int)msgEnd,
                    ant.c_str(), rec.c_str(), dep.c_str()));
            }
        }
        if (desync) {
            // [LOGIN-MAPA] O recuo evita drenar o burst, mas se o registro real
            // for o de 156 o parser fica 12 bytes curto e TUDO depois vira lixo:
            // medido no trace de hoje como 0x19 consumindo 270 bytes, o opcode
            // estendido 0x00 engolindo 13 KB como string, e 36-43 KB descartados
            // -- o mapa da cidade nova nao chega e a tela fica com tiles pretos.
            // Sem os bytes do registro nao da para consertar o modelo da cauda,
            // entao despeja o registro inteiro. So dispara quando desanda.
            {
                static int s_desync = 0;
                if (s_desync < 6) {
                    s_desync++;
                    std::string hx;
                    const std::string buf = msg->getBuffer();
                    for (int i = (int)start; i < (int)msgEnd && i < (int)start + 176 && i < (int)buf.size(); i++)
                        hx += stdext::format("%02x ", (int)(uint8)buf[i]);
                    g_logger.error(stdext::format("[LOGIN-MAPA] skills DESANDOU #%d start=%d fim=%d rec=%d: %s",
                        s_desync, (int)start, (int)msgEnd, (int)(msgEnd - start), hx.c_str()));
                }
            }
            msg->setReadPos((uint32)std::min(start + RUBINOT_SKILLS_MIN, msgEnd));
        }
        return;
    }

    // MIRACLE 7.4 parsePlayerSkills (opcode 0xa1) — decompiled FUN_005898e0:
    // exactly 13 skills, each u8 level + u8 base + u8 percent = 39 bytes.
    // Magic level is NOT here — it lives inside parsePlayerStats (0xa0). The
    // previous build read a bogus 3-byte magic block here, over-reading by 3.
    if (g_game.getFeature(Otc::GameMiracleSkillsLayout)) {
        for (int skill = 0; skill < 13; skill++) {
            int level   = msg->getU8();
            int base    = msg->getU8();
            int percent = msg->getU8();
            m_localPlayer->setSkill((Otc::Skill)skill, level, percent);
            m_localPlayer->setBaseSkill((Otc::Skill)skill, base);
        }
        return;
    }

    int lastSkill = Otc::Fishing + 1;
    if (g_game.getFeature(Otc::GameAdditionalSkills))
        lastSkill = Otc::LastSkill;

    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        int level = msg->getU16();
        int baseLevel = msg->getU16();
        msg->getU16(); // unknown
        int levelPercent = msg->getU16();
        m_localPlayer->setMagicLevel(level, levelPercent);
        m_localPlayer->setBaseMagicLevel(baseLevel);
    }

    // MIRACLE 7.4 CUSTOM: magic level (u8+u8+u8 = 3 bytes) comes at START of parsePlayerSkills
    // instead of in parsePlayerStats. Also ALL 13 skills use 3 bytes (level+base+percent).
    // ONLY enabled via GameMiracleSkillsLayout feature (set in miracle-hybrid/features.lua).
    // This keeps the standard OTCv8 parsing intact for other forks (DucaOT, Netunia, etc.).
    bool miracleSkillsLayout = g_game.getFeature(Otc::GameMiracleSkillsLayout);
    if (miracleSkillsLayout) {
        int mLevel = msg->getU8();
        int mBase = msg->getU8();
        int mPercent = msg->getU8();
        m_localPlayer->setMagicLevel(mLevel, mPercent);
        m_localPlayer->setBaseMagicLevel(mBase);
    }

    for (int skill = 0; skill < lastSkill; skill++) {
        int level;

        if (g_game.getFeature(Otc::GameDoubleSkills))
            level = msg->getU16();
        else
            level = msg->getU8();

        int baseLevel;
        if (g_game.getFeature(Otc::GameSkillsBase))
            if (g_game.getFeature(Otc::GameBaseSkillU16))
                baseLevel = msg->getU16();
            else
                baseLevel = msg->getU8();
        else
            baseLevel = level;

        int levelPercent = 0;
        // Critical, Life Leech and Mana Leech have no level percent — EXCEPT for miracle layout (all skills have percent)
        if (skill <= Otc::Fishing || miracleSkillsLayout) {
            if (g_game.getFeature(Otc::GameTibia12Protocol))
                msg->getU16(); // unknown

            if (g_game.getFeature(Otc::GameTibia12Protocol))
                levelPercent = msg->getU16();
            else
                levelPercent = msg->getU8();
        }

        m_localPlayer->setSkill((Otc::Skill)skill, level, levelPercent);
        m_localPlayer->setBaseSkill((Otc::Skill)skill, baseLevel);
    }

    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        uint32_t totalCapacity = msg->getU32();
        msg->getU32(); // base capacity?
        m_localPlayer->setTotalCapacity(totalCapacity);
    }
    g_stateBridge.emitPlayerState(); // [SSP]
}

void ProtocolGame::parsePlayerState(const InputMessagePtr& msg)
{
    // RubinOT 1520: o 0xA2 tem 10 bytes de payload, nao 4. Provado por
    // fechamento (sobra=0) em duas amostras:
    //   msg_0024 @492: a2 | 00 00 00 00 00 00 00 00 00 01 | a9 (RestingArea) @503
    //   msg_0030 (42B standalone): a2 | 00 40 00 00 00 00 00 00 00 01 |
    //                              a9 01 01 1a 00 "Within Active Resting Area"
    // Lendo so 4 bytes, os 6 restantes viravam "opcode" (0x00/0x01) e o handler
    // engolia o resto da mensagem -- inclusive os OITO blocos 0x4B de refresh
    // TOTAL do mapa que vinham logo depois. Como o 0x4B reancora a posicao
    // central (parseFloorDescription), perde-lo deixava client e servidor 1 tile
    // fora de fase para sempre: o mapa congelava e todo 0x6d seguinte caia em
    // tile vazio ("no thing at pos").
    // A divisao interna dos 10 bytes ainda nao esta decodificada (as duas
    // amostras diferem em um unico byte), entao mantemos a leitura atual do
    // u32 e so consumimos o resto.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        int states = msg->getU32();
        msg->skipBytes(6);
        m_localPlayer->setStates(states);
        return;
    }

    int states;
    // MIRACLE proto40: Miracle's 0xa2 player-state payload is a u32 (4 bytes) —
    // verified from live captures ("a2 00 00 00 00" then the next opcode). The
    // client read it as u16 (GamePlayerStateU16) and desynced 2 bytes, which
    // caused "opcode=0x00 prev=0xa2 ... eof reached".
    if (g_game.getFeature(Otc::GamePlayerStateU32) || g_game.getFeature(Otc::GameMiracleLoginLayout))
        states = msg->getU32();
    else if (g_game.getFeature(Otc::GamePlayerStateU16))
        states = msg->getU16();
    else
        states = msg->getU8();

    m_localPlayer->setStates(states);
    g_stateBridge.emitPlayerState(); // [SSP]
}

void ProtocolGame::parsePlayerCancelAttack(const InputMessagePtr& msg)
{
    uint seq = 0;
    if (g_game.getFeature(Otc::GameAttackSeq)) {
        // [A3-EOF] O 0xA3 do RubinOT NEM SEMPRE traz o seq: medido 1024+ excecoes
        // por sessao com "prev=0xa3 unread=0/1", ou seja o pacote acabou e este
        // getU32 lia alem do fim. A excecao aborta o RESTO DO LOTE -- e quando o
        // lote seguia com a descricao de mapa (teleporte de barco/escada), o mapa
        // se perdia: tela preta com as criaturas flutuando, so voltando com relog.
        // Le apenas se os 4 bytes existirem; sem eles seq=0, que e exatamente o
        // "cancela sempre" do processAttackCancel (seq==0), o comportamento certo
        // para um cancelamento sem sequencia.
        if (msg->getUnreadSize() >= 4) {
            seq = msg->getU32();
            // [A3-EXTRA] O 0xA3 do RubinOT passou a trazer OITO bytes: o u32 do
            // seq mais um u32 que e zero em 462 de 462 amostras. Lendo so 4, os
            // quatro zeros orfaos viravam "opcode 0x00", que le duas strings,
            // estoura, e o catch descarta o RESTO da mensagem -- em 11 casos
            // medidos levando junto opcode de criatura (6x 0x6B, 4x 0x6D, 1x
            // 0x6A, um deles com um Winter Wolf). E o "monstro que mata sem
            // aparecer", literal.
            // Gate em GameRubinotProtocol de proposito: este bloco esta dentro
            // de GameAttackSeq, que Miracle, Netunia e a base tambem ligam --
            // la o 0xA3 tem 4 bytes e comer mais 4 desalinharia EM SILENCIO.
            // So consome se realmente for zero: num pacote de 4 bytes o peek
            // encontraria o proximo opcode, que nunca e 0x00.
            if (g_game.getFeature(Otc::GameRubinotProtocol)
                && msg->getUnreadSize() >= 4 && msg->peekU32() == 0)
                msg->getU32();
        } else {
            static int s_a3 = 0;
            if (++s_a3 <= 10 || (s_a3 % 500) == 0)
                g_logger.error(stdext::format(
                    "[A3-EOF] #%d 0xA3 sem seq (restam %d bytes) -- lote preservado",
                    s_a3, (int)msg->getUnreadSize()));
        }
    }

    // [ALVO] O SINTOMA: "matei o lobo, o corpo caiu, e o target continuou preso
    // como se o monstro estivesse congelado ali". Medido: o servidor manda 0xA3
    // em TODAS as 146 mortes da sessao -- ou seja, ele SEMPRE pede o cancelamento
    // e o pedido chega. Quem decide se o cancelamento acontece e o seq:
    //
    //   Game::processAttackCancel(seq): if (seq == 0 || m_seq == seq) cancelAttack();
    //
    // e o m_seq do client, para protocolo >= 963, e o ID DA CRIATURA
    // (Game::attack: "m_seq = creature->getId()"). Se este fork mandar no 0xA3 um
    // contador de sequencia em vez do id da criatura, a comparacao nunca bate, o
    // cancelamento e DESCARTADO em silencio, e o alvo fica presoate o proximo
    // ataque -- exatamente o print do usuario.
    //
    // O 0xA3 chega 2195 vezes contra 146 mortes, entao ele NAO e so "cancelar":
    // vem tambem como ack de acao. Por isso NAO da para simplesmente ignorar o
    // seq e cancelar sempre -- isso derrubaria o alvo o tempo todo. Primeiro
    // medir os dois lados; a correcao depende do que o servidor manda.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        const CreaturePtr alvo = g_game.getAttackingCreature();
        const bool vaiCancelar = (seq == 0 || g_game.getSeq() == seq);

        // CRIATURA FANTASMA: o client tem, o servidor nao.
        //
        // Medido em 06/08: 1700+ pacotes 0xA3 seguidos para a MESMA criatura
        // (CRE#1612298487 'Winter Wolf'), sempre com hp=100 e sempre com
        // "seq==idDoAlvo", ou seja o cancelamento acontecia toda vez -- e algo
        // re-atacava logo em seguida, num laco infinito. Um alvo que o servidor
        // recusa 1700 vezes nao existe mais do lado dele; o client e que ficou
        // com uma copia viva de vida cheia. E por isso que o corpo "nao caiu":
        // para o client aquele lobo nunca morreu.
        //
        // LIMPEZA POR RECUSA REPETIDA REMOVIDA EM 06/08 19:2x.
        //
        // Ela tirava do mapa a criatura cujo alvo o servidor recusasse N vezes
        // seguidas. Mesmo defeito do ceifador do tile.cpp: apagar criatura do
        // mapa por heuristica de tempo/repeticao acaba apagando monstro real --
        // "os monstros ficam sumindo". O cancelamento do ALVO em si continua
        // (logo abaixo, no 0x6C), porque esse nao apaga nada: so solta a mira
        // quando o servidor confirma que a criatura saiu.
        // FANTASMA CONFIRMADO POR DUAS FONTES INDEPENDENTES -- nao por heuristica.
        //
        // Medido no log de 06/08 23:4x, e desta vez com a cadeia inteira visivel:
        //   [UNAWARE-RM] #72 'Winter Wolf' id=1611272908 de 32229 31084 5
        //   [ALVO] #294..#300 0xA3 seq=1611272908 ... -> CANCELA   (m=6677,6678,
        //                                                           6679,6680:
        //                                                           consecutivos)
        //   [QUADRADO] ... alvoDoCore=CRE#1611272908 ... @32229 31084 5
        // Ou seja: o client despejou a criatura por aware range, ela FICOU no
        // mapa (removeCreatureById virou no-op justamente para nao perder
        // criatura), o bot continuou mirando nela, o servidor recusou o ataque
        // pacote apos pacote e o alvo nunca soltava. O "monstro preso no target"
        // e esse laco.
        //
        // Por que agora da para apagar, se a limpeza anterior foi removida por
        // apagar monstro de verdade: aquela decidia por REPETICAO ("recusou N
        // vezes"), que qualquer monstro real fora de alcance produz. Aqui a
        // condicao e outra e nao e temporal -- a criatura tem de estar em
        // m_unawareEvicted, ou seja, o PROPRIO CLIENT ja concluiu que ela saiu
        // da viewport, e essa marca some assim que ela reaparece em um tile
        // (Map::addThing). Monstro vivo e visivel nunca esta nesse conjunto,
        // entao este ramo nao alcanca monstro real. Sao duas testemunhas
        // independentes dizendo a mesma coisa: o client nao a ve e o servidor
        // nao a aceita.
        if (alvo && vaiCancelar) {
            const std::set<uint32>& despejadas = g_map.dbgUnawareEvicted();
            if (despejadas.find(alvo->getId()) != despejadas.end()) {
                static int s_fant = 0;
                g_logger.error(stdext::format(
                    "[FANTASMA-ALVO] #%d removendo '%s' id=%u de %s: despejada por "
                    "aware range E recusada pelo servidor no 0xA3",
                    ++s_fant, alvo->getName().c_str(), (unsigned)alvo->getId(),
                    stdext::to_string(alvo->getPosition()).c_str()));
                // removeThing e quem faz o trabalho: tira do tile, entao ela
                // deixa de ser desenhada e deixa de aparecer como spectator --
                // e e por spectator que o bot escolhe alvo, entao e isso que
                // quebra o laco. NAO chamo removeCreatureById aqui porque ele e
                // um no-op de proposito (ver a nota em map.cpp): manter o
                // registro por id e o que permite o servidor reintroduzi-la
                // depois sem criar um segundo objeto.
                g_map.removeThing(alvo);
                // O quadrado estatico e independente do tile: sem apagar, sobra
                // uma mira desenhada numa criatura que nao existe mais.
                alvo->hideStaticSquare();
            }
        }

        static int s_a3 = 0;
        // So loga quando HA alvo: e o unico caso em que o cancelamento importa.
        if (alvo && (++s_a3 <= 300 || (s_a3 % 100) == 0))
            g_logger.error(stdext::format(
                "[ALVO] #%d 0xA3 seq=%u m_seq=%u alvo=CRE#%u'%s' hp=%d %s%s",
                s_a3, seq, (unsigned)g_game.getSeq(), (unsigned)alvo->getId(),
                alvo->getName().c_str(), (int)alvo->getHealthPercent(),
                vaiCancelar ? "-> CANCELA" : "-> IGNORADO (seq nao bate)",
                (seq == (unsigned)alvo->getId()) ? " [seq==idDoAlvo]" : ""));
    }

    // [RECUSA] casa o cancelamento com o texto que explica o motivo.
    // SEM exigir getAttackingCreature(): o alvo do bot vive no LUA, e o alvo do
    // core em C++ fica NULO exatamente nos momentos que interessam (o
    // [QUADRADO] ja mostrava "alvoDoCore=NENHUM" com quadrado na tela). Foi essa
    // guarda que fez o [RECUSA] dar zero na primeira tentativa -- mesmo erro que
    // ja tinha escondido o [ALVO] antes.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        if (s_ultimoTextoMsg == s_msgCount && !s_ultimoTexto.empty()) {
            static int s_r0 = 0;
            if (++s_r0 <= 300 || (s_r0 % 100) == 0)
                g_logger.error(stdext::format(
                    "[RECUSA] #%d m=%u ataque recusado -- motivo: %s",
                    s_r0, s_msgCount, s_ultimoTexto.substr(0, 160).c_str()));
        } else {
            s_a3Pendente = true;
            s_a3PendenteMsg = s_msgCount;
        }
    }

    g_game.processAttackCancel(seq);
}


void ProtocolGame::parsePlayerModes(const InputMessagePtr& msg)
{
    int fightMode = msg->getU8();
    int chaseMode = msg->getU8();
    bool safeMode = msg->getU8();

    // O RubinOT NAO manda o pvpMode: o registro tem 4 bytes (opcode + 3), nao 5.
    // Com o GamePVPMode ligado o handler comia um byte a mais, o parser lia o
    // 0x01 seguinte como opcode e o default drenava o resto da mensagem --
    // "unhandled-opcode 0x01 prev=0xa7", 32 vezes numa sessao so.
    // Confirmado tambem por fechamento: a mensagem isolada "a7 01 00 01" tem
    // exatamente 3 bytes de payload.
    int pvpMode = 0;
    if (g_game.getFeature(Otc::GamePVPMode) && !g_game.getFeature(Otc::GameRubinotProtocol))
        pvpMode = msg->getU8();

    g_game.processPlayerModes((Otc::FightModes)fightMode, (Otc::ChaseModes)chaseMode, safeMode, (Otc::PVPModes)pvpMode);
}

void ProtocolGame::parseSpellCooldown(const InputMessagePtr& msg)
{
    // [ANGULO-C] RubinOT: o id da magia e u16, nao u8 -- handler FUN_14052c770
    // le checkRead(2) e depois checkRead(4). Com u8 sobrava exatamente 1 byte
    // por magia lancada, e esse byte era sempre 0x00 (byte alto do cooldown u32),
    // que o parseMessage trata como "opcode 0" = extended opcode lua: ele faz
    // getString()+getString() com tamanho lixo, estoura "InputMessage eof
    // reached" e ABORTA a mensagem inteira. No log isso aparece como
    // "parse exception: opcode=0x00 prev=0xa4 unread=278/99/85" -- 278 bytes
    // descartados numa unica ocorrencia, com 0x83/0xA5/0xA2/0xA9/0xAA dentro.
    // Fechamento nos bytes: "a4 3d 00 70 17 00 00" e logo em seguida
    // "a5 01 d0 07 00 00" (0xA5 = u8 grupo + u32, esse continua certo).
    int spellId = g_game.getFeature(Otc::GameRubinotProtocol) ? (int)msg->getU16()
                                                              : (int)msg->getU8();
    int delay = msg->getU32();

    g_lua.callGlobalField("g_game", "onSpellCooldown", spellId, delay);
}

void ProtocolGame::parseSpellGroupCooldown(const InputMessagePtr& msg)
{
    int groupId = msg->getU8();
    int delay = msg->getU32();

    g_lua.callGlobalField("g_game", "onSpellGroupCooldown", groupId, delay);
}

void ProtocolGame::parseMultiUseCooldown(const InputMessagePtr& msg)
{
    int delay = msg->getU32();

    g_lua.callGlobalField("g_game", "onMultiUseCooldown", delay);
}

void ProtocolGame::parseTalk(const InputMessagePtr& msg)
{
    uint32_t statement = 0;
    if (g_game.getFeature(Otc::GameMessageStatements))
        statement = msg->getU32(); // channel statement guid

    std::string name = g_game.formatCreatureName(msg->getString());

    if (statement > 0 && g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() > 1240)
        msg->getU8();

    int level = 0;
    if (g_game.getFeature(Otc::GameMessageLevel)) {
        if (g_game.getFeature(Otc::GameDoubleLevel)) {
            level = msg->getU32();
        } else {
            level = msg->getU16();
        }
    }

    const uint8 rawMode = msg->getU8();
    Otc::MessageMode mode = Proto::translateMessageModeFromServer(rawMode);
    int channelId = 0;
    Position pos;

    // [ANGULO-C] RubinOT acrescentou modos de fala fora da faixa 0..43 do 1055+,
    // e o unico que aparece na pratica e o wire 52 (0x34): e o "Aaaaah..." de
    // beber pocao, e ele CARREGA POSICAO. Provas:
    //  1) tabela do binario (FUN_140505720): wire 52 -> modo interno 53; e a
    //     tabela de salto do parseTalk (idx = interno-1, em 0x14052d390) manda o
    //     interno 53 para o ramo POSITION(u16,u16,u8);
    //  2) bytes, em 3 amostras independentes do log: os 5 bytes depois do 0x34
    //     sao exatamente a mesma posicao que aparece no 0x83 (efeito grafico)
    //     logo em seguida -- 46 7e d6 7d 07 / 6d 7e d7 7d 07 / 70 7e dd 7d 07.
    // Sem isto o modo cai em MessageInvalid, nao le posicao, e o getString()
    // seguinte pega "d6 7d" como tamanho (32214) -> excecao -> mensagem inteira
    // abortada a cada pocao bebida.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && mode == Otc::MessageInvalid &&
        rawMode == 52) {
        mode = Otc::MessageSay;
        pos = getPosition(msg);
        std::string txt = msg->getString();
        if (!msg->eof()) {
            uint8 proximo = msg->peekU8();
            if (proximo <= 6 || proximo == 0xFE)
                msg->getU8();
        }
        g_game.processTalk(name, level, mode, txt, 0, pos);
        return;
    }

    switch (mode) {
    case Otc::MessageSay:
    case Otc::MessageWhisper:
    case Otc::MessageYell:
    case Otc::MessageMonsterSay:
    case Otc::MessageMonsterYell:
    case Otc::MessageNpcTo:
    case Otc::MessageBarkLow:
    case Otc::MessageBarkLoud:
    case Otc::MessageSpell:
    case Otc::MessageNpcFromStartBlock:
        pos = getPosition(msg);
        break;
    case Otc::MessageChannel:
    case Otc::MessageChannelManagement:
    case Otc::MessageChannelHighlight:
    case Otc::MessageGamemasterChannel:
        channelId = msg->getU16();
        break;
    case Otc::MessageNpcFrom:
    case Otc::MessagePrivateFrom:
    case Otc::MessageGamemasterBroadcast:
    case Otc::MessageGamemasterPrivateFrom:
    case Otc::MessageRVRAnswer:
    case Otc::MessageRVRContinue:
        break;
    case Otc::MessageRVRChannel:
        msg->getU32();
        break;
    default:
        // MIRACLE: silently skip unknown message modes to avoid throwing
        // exceptions that abort the entire parse message stream.
        break;
    }

    std::string text = msg->getString();

    // RubinOT: apos o texto vem um u8 de "categoria do falante" (o binario faz
    // peek e so consome se b <= 6 ou b == 0xFE), e alguns modos trazem extras.
    // Sem isso sobrava 1 byte por fala e o resto da mensagem -- inclusive as
    // fatias de mapa -- era descartado. Validado em 77 mensagens 0xAA reais.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && statement > 0 && mode != Otc::MessageInvalid) {
        if (!msg->eof()) {
            uint8 proximo = msg->peekU8();
            if (proximo <= 6 || proximo == 0xFE)
                msg->getU8();
        }
        if (mode == Otc::MessageChannelManagement || mode == Otc::MessageChannel ||
            mode == Otc::MessageChannelHighlight || mode == Otc::MessageGamemasterChannel) {
            if (!msg->eof()) msg->getU8();
            if (msg->getUnreadSize() >= 4) msg->getU32();
        } else if (mode == Otc::MessagePrivateFrom || mode == Otc::MessageGamemasterPrivateFrom) {
            if (msg->getUnreadSize() >= 4) msg->getU32();
        }
    }

    // [TALK-POS] (22/09/2026) O texto flutuante e colocado por
    // g_map.addThing(staticText, creaturePos, -1) (game_console/console.lua:1218),
    // ou seja EXATAMENTE nesta posicao. O jogador reportou a bolha aparecendo
    // ~4 tiles a sudoeste do personagem. O parse esta alinhado (nivel e texto
    // saem certos no console), entao ou o servidor cita outra posicao, ou a
    // posicao que o CLIENT acha que o jogador ocupa derivou. Esta linha mede as
    // duas juntas -- sem ela nao da para separar as duas hipoteses.
    if (g_game.getFeature(Otc::GameRubinotProtocol) && pos.isValid()) {
        static int s_talkPos = 0;
        const LocalPlayerPtr& eu = g_game.getLocalPlayer();
        if (eu && s_talkPos < 30) {
            const Position minha = eu->getPosition();
            const int dx = pos.x - minha.x, dy = pos.y - minha.y;
            if (name == eu->getName() && (dx || dy || pos.z != minha.z)) {
                s_talkPos++;
                g_logger.error(stdext::format(
                    "[TALK-POS] #%d fala minha em %s mas eu estou em %s (delta %+d,%+d,%+d) msg='%s'",
                    s_talkPos, stdext::to_string(pos).c_str(),
                    stdext::to_string(minha).c_str(), dx, dy, pos.z - minha.z,
                    text.substr(0, 24).c_str()));
            }
        }
    }

    g_game.processTalk(name, level, mode, text, channelId, pos);
}

void ProtocolGame::parseChannelList(const InputMessagePtr& msg)
{
    int count = msg->getU8();
    std::vector<std::tuple<int, std::string> > channelList;
    for (int i = 0; i < count; i++) {
        int id = msg->getU16();
        std::string name = msg->getString();
        // [ANGULO-C] RubinOT: cada entrada termina com um u8 (FUN_14052d400 le
        // checkRead(1) e converte em bool depois da string). Sem ele a leitura
        // anda 1 byte por canal e o id do canal seguinte sai deslocado -- no log
        // era "parse exception: opcode=0xab prev=0xffffffff unread=88", com o
        // client lendo id=0x0300 e tamanho de string 0x0900 logo apos
        // "Private Chat Channel".
        if (g_game.getFeature(Otc::GameRubinotProtocol))
            msg->getU8();
        channelList.push_back(std::make_tuple(id, name));
    }

    g_game.processChannelList(channelList);
}

void ProtocolGame::parseOpenChannel(const InputMessagePtr& msg)
{
    int channelId = msg->getU16();
    std::string name = msg->getString();

    if (g_game.getFeature(Otc::GameChannelPlayerList)) {
        int joinedPlayers = msg->getU16();
        for (int i = 0; i < joinedPlayers; ++i)
            g_game.formatCreatureName(msg->getString()); // player name
        int invitedPlayers = msg->getU16();
        for (int i = 0; i < invitedPlayers; ++i)
            g_game.formatCreatureName(msg->getString()); // player name
    }

    g_game.processOpenChannel(channelId, name);
}

void ProtocolGame::parseOpenPrivateChannel(const InputMessagePtr& msg)
{
    std::string name = g_game.formatCreatureName(msg->getString());

    g_game.processOpenPrivateChannel(name);
}

void ProtocolGame::parseOpenOwnPrivateChannel(const InputMessagePtr& msg)
{
    int channelId = msg->getU16();
    std::string name = msg->getString();

    if (g_game.getFeature(Otc::GameChannelPlayerList)) {
        int joinedPlayers = msg->getU16();
        for (int i = 0; i < joinedPlayers; ++i)
            g_game.formatCreatureName(msg->getString()); // player name
        int invitedPlayers = msg->getU16();
        for (int i = 0; i < invitedPlayers; ++i)
            g_game.formatCreatureName(msg->getString()); // player name
    }

    g_game.processOpenOwnPrivateChannel(channelId, name);
}

void ProtocolGame::parseCloseChannel(const InputMessagePtr& msg)
{
    int channelId = msg->getU16();

    g_game.processCloseChannel(channelId);
}

void ProtocolGame::parseRuleViolationChannel(const InputMessagePtr& msg)
{
    int channelId = msg->getU16();

    g_game.processRuleViolationChannel(channelId);
}

void ProtocolGame::parseRuleViolationRemove(const InputMessagePtr& msg)
{
    std::string name = msg->getString();

    g_game.processRuleViolationRemove(name);
}

void ProtocolGame::parseRuleViolationCancel(const InputMessagePtr& msg)
{
    std::string name = msg->getString();

    g_game.processRuleViolationCancel(name);
}

void ProtocolGame::parseRuleViolationLock(const InputMessagePtr& msg)
{
    g_game.processRuleViolationLock();
}

void ProtocolGame::parseTextMessage(const InputMessagePtr& msg)
{
    int code = msg->getU8();
    Otc::MessageMode mode = Proto::translateMessageModeFromServer(code);
    std::string text;
    std::string font;

    // DEBUG: log what comes through so we can debug missing messages
    MLOG(stdext::format("[parseTextMessage] code=%d mode=%d unread=%d",
        code, (int)mode, (int)msg->getUnreadSize()));

    // 2026-05-17 MIRACLE FIX: miracle 7.4 0xb4 message codes the user actually
    // SEES are mostly:
    //   24 → welcome / login / visit time   → keep MessageLogin (Server Log white)
    //   20 → big orange broadcast rule       → keep MessageMonsterSay (Default orange)
    //   21 → SERVER STATUS / NOTICE messages → was MessageStatus (top-center
    //         status label that auto-hides). Promote to MessageGame so they
    //         persist in the Default chat console where the user expects to
    //         see them.
    //   22 → look-at description             → keep MessageLook (centerGreen)
    //   25 → red warning                     → keep MessageWarning
    if (g_game.getFeature(Otc::GameMiracleLoginLayout)) {
        if (code == 21) {
            mode = Otc::MessageGame;
        }
    }

    switch (mode) {
    case Otc::MessageChannelManagement:
    {
        /*int channel = */msg->getU16();
        text = msg->getString();
        break;
    }
    case Otc::MessageGuild:
    case Otc::MessagePartyManagement:
    case Otc::MessageParty:
    {
        /*int channel = */msg->getU16();
        text = msg->getString();
        break;
    }
    case Otc::MessageDamageDealed:
    case Otc::MessageDamageReceived:
    case Otc::MessageDamageOthers:
    {
        Position pos = getPosition(msg);
        uint value[2];
        int color[2];

        // physical damage
        value[0] = msg->getU32();
        color[0] = msg->getU8();

        // magic damage
        value[1] = msg->getU32();
        color[1] = msg->getU8();
        if(g_game.getFeature(Otc::GameAnimatedTextCustomFont))
            font = msg->getString();
        text = msg->getString();

        {
            // [DANO] diagnostico 16/10: o numero de dano nao aparece no rotworm.
            static int s_dano = 0;
            if (++s_dano <= 400)
                g_logger.error(stdext::format(
                    "[DANO] #%d m=%u mode=%d pos=%s valido=%d v0=%u c0=%d v1=%u c1=%d texto='%s'",
                    s_dano, s_msgCount, (int)mode, stdext::to_string(pos).c_str(),
                    (int)pos.isMapPosition(), value[0], color[0], value[1], color[1],
                    text.substr(0, 80).c_str()));
        }
        // [ATACANTE-INVISIVEL] Somente log. "You lose N hitpoints due to an attack by
        // a <criatura>": o SERVIDOR diz quem bateu. Confere se o client conhece uma
        // criatura desse nome colada no jogador (<=1 sqm, no mesmo andar, com tile).
        // Se nao conhece, e um atacante que o client nao desenha/lista: o log mostra
        // se ela nao existe no client, se existe longe, ou se existe sem tile.
        if (mode == Otc::MessageDamageReceived && m_localPlayer && g_game.getFeature(Otc::GameRubinotProtocol)) {
            const std::string chave = " due to an attack by ";
            const size_t k = text.find(chave);
            if (k != std::string::npos) {
                std::string quem = text.substr(k + chave.size());
                if (quem.size() && quem.back() == '.') quem.pop_back();
                if (quem.compare(0, 2, "a ") == 0) quem = quem.substr(2);
                else if (quem.compare(0, 3, "an ") == 0) quem = quem.substr(3);
                std::string qn = quem;
                for (auto& ch : qn) ch = (char)tolower((unsigned char)ch);
                const Position pj = m_localPlayer->getPosition();
                int colados = 0, colSemTile = 0;
                std::string vistos;
                for (const auto& pair : g_map.dbgKnownCreatures()) {
                    const CreaturePtr& c = pair.second;
                    if (!c || c == m_localPlayer) continue;
                    std::string cn = c->getName();
                    for (auto& ch : cn) ch = (char)tolower((unsigned char)ch);
                    if (cn != qn) continue;
                    const Position cp = c->getPosition();
                    const bool mesmoAndar = cp.isValid() && cp.z == pj.z;
                    const int dx = std::abs((int)cp.x - (int)pj.x), dy = std::abs((int)cp.y - (int)pj.y);
                    const TilePtr t = cp.isValid() ? g_map.getTile(cp) : nullptr;
                    const bool temTile = t && t->getThingStackPos(c) >= 0;
                    if (mesmoAndar && dx <= 1 && dy <= 1) {
                        colados++;
                        if (!temTile) colSemTile++;
                    }
                    if (vistos.size() < 360 && mesmoAndar && dx <= 4 && dy <= 4)
                        vistos += stdext::format("#%u@%d,%d%s%s%s ", (unsigned)c->getId(), (int)cp.x - (int)pj.x,
                                                 (int)cp.y - (int)pj.y, temTile ? "" : "!SEM-TILE",
                                                 c->isRemoved() ? "!REMOVIDA" : "", c->getHealthPercent() <= 0 ? "!HP0" : "");
                }
                static int s_atq = 0, s_atqInv = 0;
                ++s_atq;
                if (colados == 0 || colSemTile > 0) s_atqInv++;
                if ((colados == 0 || colSemTile > 0) && s_atqInv <= 150)
                    g_logger.error(stdext::format(
                        "[ATACANTE-INVISIVEL] #%d '%s' bateu e o client NAO tem uma colada com tile "
                        "(coladas=%d semTile=%d) jogador=%s | do mesmo nome em <=4 sqm (dx,dy): %s",
                        s_atqInv, quem.c_str(), colados, colSemTile, stdext::to_string(pj).c_str(),
                        vistos.empty() ? "nenhuma" : vistos.c_str()));
                if ((s_atq % 25) == 0)
                    g_logger.error(stdext::format("[ATACANTE-INVISIVEL] resumo: %d ataques recebidos, %d sem atacante visivel",
                                                  s_atq, s_atqInv));
            }
        }

        for (int i = 0; i < 2; ++i) {
            if (value[i] == 0)
                continue;
            AnimatedTextPtr animatedText = AnimatedTextPtr(new AnimatedText);
            animatedText->setColor(color[i]);
            animatedText->setText(stdext::to_string(value[i]));
            if (font.size())
                animatedText->setFont(font);

            g_map.addThing(animatedText, pos);
        }
        break;
    }
    // RubinOT / Tibia 12.x: a experiencia e u64, cura e mana continuam u32.
    // O binario separa exatamente assim -- FUN_140530490 tem "case 0x17/0x1a/0x29"
    // (Heal=23, HealOthers=26, Mana=41) lendo FUN_140b6e170 (u32) e "case
    // 0x18/0x1b" (Exp=24, ExpOthers=27) escolhendo entre FUN_140b6e170 (u32) e
    // FUN_140b6e1c0 (u64) por "if (protocolVersion < 0x537)" = 1335. O nosso e
    // 1520, logo u64.
    // Fechamento por bytes: b4 1a | ea7d 7079 05 | 000f000000000000 | d7 | 3500
    // + "You gained 3840 experience points (VIP Boost Active)." (53 chars) --
    // 3840 = 0x0F00 e o valor do texto e 0xD7 = 215 = TEXTCOLOR_WHITE_EXP. Lendo
    // u32 sobravam 4 bytes: o getString pegava len=0, o proximo "opcode" caia em
    // 0x00 e o getString seguinte pedia 55040 bytes -> "opcode=0x00 prev=..."
    // e o pacote inteiro (com o loot) era descartado.
    case Otc::MessageExp:
    case Otc::MessageExpOthers:
    {
        Position pos = getPosition(msg);
        uint64 value = (g_game.getFeature(Otc::GameRubinotProtocol) &&
                        g_game.getProtocolVersion() >= 1335)
                       ? msg->getU64() : (uint64)msg->getU32();
        int color = msg->getU8();
        if(g_game.getFeature(Otc::GameAnimatedTextCustomFont))
            font = msg->getString();
        text = msg->getString();

        AnimatedTextPtr animatedText = AnimatedTextPtr(new AnimatedText);
        animatedText->setColor(color);
        animatedText->setText(stdext::to_string(value));
        if(font.size())
            animatedText->setFont(font);
        g_map.addThing(animatedText, pos);
        break;
    }
    case Otc::MessageHeal:
    case Otc::MessageMana:
    case Otc::MessageHealOthers:
    {
        Position pos = getPosition(msg);
        uint value = msg->getU32();
        int color = msg->getU8();
        if(g_game.getFeature(Otc::GameAnimatedTextCustomFont))
            font = msg->getString();
        text = msg->getString();

        AnimatedTextPtr animatedText = AnimatedTextPtr(new AnimatedText);
        animatedText->setColor(color);
        animatedText->setText(stdext::to_string(value));
        if(font.size())
            animatedText->setFont(font);
        g_map.addThing(animatedText, pos);
        break;
    }
    case Otc::MessageInvalid:
        // MIRACLE: Try to read string anyway and dispatch as generic Game message.
        // The miracle 7.4 mode map (added in v11) covers most modes, but unknown
        // codes still arrive (e.g. server broadcasts with custom mode bytes).
        // Reading as string lets the user see the message in the chat.
        try {
            text = msg->getString();
            MLOG(stdext::format("[parseTextMessage] MessageInvalid code dispatched as Game: '%s'", text.substr(0, 80)));
            g_game.processTextMessage(Otc::MessageGame, text);
        } catch (...) {
            // String read failed — drain remaining bytes silently
            while (!msg->eof()) msg->getU8();
        }
        return;
    default:
        text = msg->getString();
        break;
    }

    // O servidor manda dezenas de 0xB4 por sessao. Registrar o texto e a forma
    // mais barata de descobrir o que ele esta instruindo (ex.: para onde ir para
    // escolher vocacao) sem ficar adivinhando pelo comportamento.
    {
        // 06/09/2026: isto era g_logger.INFO -- e so linhas de ERROR sobem para
        // o log da VPS (o shell so faz POST do que passa por printErr). Resultado:
        // em toda a investigacao das magias nao havia UMA linha de texto do
        // servidor no log, e as recusas ("You need a premium account.", "You need
        // a target.", "You do not have enough mana.") eram invisiveis -- a queixa
        // "exori ico nao funciona" nao tinha como ser respondida. Na tela essas
        // mensagens vao para o statusLabel (MessageSettings.statusSmall, sem aba
        // de console), um texto pequeno no rodape que some em segundos: facil de
        // perder, ainda mais num slot em miniatura no painel.
        static int s_tm = 0, s_tmFalha = 0;
        const bool ehFalha = (mode == Otc::MessageFailure || mode == Otc::MessageStatus ||
                              mode == Otc::MessageWarning);
        int& cont = ehFalha ? s_tmFalha : s_tm;
        if (cont < (ehFalha ? 200 : 60)) {
            cont++;
            g_logger.error(stdext::format("[msg] code=%d mode=%d%s: %s",
                code, (int)mode, ehFalha ? " FALHA" : "", text.substr(0, 220).c_str()));
        }
    }

    // [RECUSA] guarda o texto e casa com um 0xA3 que tenha vindo ANTES nesta
    // mesma mensagem. CORRIGIDO em 09/08: so grava quando mode==MessageFailure
    // (19) -- o modo que o Tibia usa de fato para recusa de acao (exausto, muito
    // longe, caminho bloqueado etc). Sem esse filtro, QUALQUER texto que chegasse
    // no mesmo pacote batido do 0xA3 virava "motivo" -- e o 0xA3 chega 2195x
    // contra so 146 mortes (ver comentario acima em parsePlayerCancelAttack),
    // entao quase sempre vem colado num pacote de "matei o bicho": o [RECUSA]
    // media coisas como "motivo: Loot of a winter wolf: ..." -- coincidencia de
    // timing, nao motivo de recusa nenhum. Confirmado contra o otclient oficial
    // (opentibiabr/otclient): o 0xA3 la nao carrega motivo algum, essa
    // correlacao e so heuristica deste fork, e so faz sentido presa ao modo
    // certo.
    if (mode == Otc::MessageFailure) {
        s_ultimoTexto = text;
        s_ultimoTextoMsg = s_msgCount;
    }
    if (s_a3Pendente && s_a3PendenteMsg == s_msgCount && mode == Otc::MessageFailure) {
        s_a3Pendente = false;
        static int s_r1 = 0;
        if (++s_r1 <= 300 || (s_r1 % 100) == 0)
            g_logger.error(stdext::format(
                "[RECUSA] #%d m=%u ataque recusado -- motivo (texto veio depois) mode=%d: %s",
                s_r1, s_msgCount, (int)mode, text.substr(0, 160).c_str()));
    }

    g_game.processTextMessage(mode, text);
}

void ProtocolGame::parseCancelWalk(const InputMessagePtr& msg)
{
    Otc::Direction direction = (Otc::Direction)msg->getU8();

    g_game.processWalkCancel(direction);
}

void ProtocolGame::parseWalkWait(const InputMessagePtr& msg)
{
    int millis = msg->getU16();
    m_localPlayer->lockWalk(millis);
}

void ProtocolGame::parseFloorChangeUp(const InputMessagePtr& msg)
{
    s_msgAbsoluto = true;   // [MEDE-POS]
    Position pos;
    if (g_game.getFeature(Otc::GameMapMovePosition))
        pos = getPosition(msg);
    else
        pos = g_map.getCentralPosition();
    AwareRange range = g_map.getAwareRange();
    pos.z--;

    // [ANDAR-ORDEM] O centro TEM de mudar DEPOIS de ler a descricao do andar.
    //
    // setCentralPosition dispara removeUnawareThings(): movendo o centro +1,+1
    // ANTES de os tiles novos chegarem, o cliente descarta a fileira da borda, e
    // a descricao que vem logo depois e aplicada com a posicao ANTIGA -- sobra
    // uma linha vazia. E o "sempre falta uma fileira ao mudar de andar" relatado
    // em jogo. O OTClient original faz nesta ordem: le a descricao, depois move o
    // centro; este fork tinha invertido.
    Position newPos = pos;
    newPos.x++;
    newPos.y++;

    // MIRACLE proto46: parseFloorChangeUp parses the tile stream INLINE, exactly
    // like the decompile FUN_0058b310 — standard OTClient logic but with the
    // underground floor range 3 (not the stock 2). The previous build drained the
    // whole packet and requested a fresh 0x42 map, which blanked the map on every
    // stairs/ladder use and ate any opcodes packed after it. pos.z is already
    // decremented above, so it now holds the destination floor.
    if (g_game.getFeature(Otc::GameMiracleLoginLayout)) {
        int skip = 0;
        // [ANDAR-TROCA] Mesma rede dos ramos padrao (ver abaixo). Nao roda no
        // RubinOT, mas o [SKIP-ABSURDO] passou a poder lancar daqui.
        try {
            if (pos.z == Otc::SEA_FLOOR) {
                // emerged to the surface: stream floors 4..0 with offset 4..8
                for (int z = Otc::SEA_FLOOR - 3, off = 4; z >= 0; --z, ++off)
                    skip = setFloorDescription(msg, pos.x - range.left, pos.y - range.top, z,
                                               range.horizontal(), range.vertical(), off, skip);
            } else if (pos.z > Otc::SEA_FLOOR) {
                // still underground: one newly-revealed floor at pos.z-3, offset 4
                setFloorDescription(msg, pos.x - range.left, pos.y - range.top, pos.z - 3,
                                    range.horizontal(), range.vertical(), 4, skip);
            }
        } catch (const std::exception& e) {
            static int s_atmu = 0;
            if (++s_atmu <= 20)
                g_logger.error(stdext::format("[ANDAR-TROCA] #%d (miracle) subida z=%d abortada: %s",
                                              s_atmu, (int)pos.z, e.what()));
        }
        return;
    }

    // [ANDAR-TROCA] (08/09/2026) Sem este try/catch, uma excecao aqui pulava o
    // setCentralPosition abaixo e o mapa ficava ancorado no andar ANTERIOR --
    // divergencia de um andar inteiro entre a janela desenhada e a caixa
    // descrita, que na tela e quase tudo preto ate o proximo reancoramento.
    // Os tiles ja aplicados sao validos; o que se perde parando aqui e o resto
    // desta descricao.
    int skip = 0;
    try {
        if (pos.z == Otc::SEA_FLOOR)
            for (int i = Otc::SEA_FLOOR - Otc::AWARE_UNDEGROUND_FLOOR_RANGE; i >= 0; i--)
                skip = setFloorDescription(msg, pos.x - range.left, pos.y - range.top, i, range.horizontal(), range.vertical(), 8 - i, skip);
        else if (pos.z > Otc::SEA_FLOOR)
            skip = setFloorDescription(msg, pos.x - range.left, pos.y - range.top, pos.z - Otc::AWARE_UNDEGROUND_FLOOR_RANGE, range.horizontal(), range.vertical(), 3, skip);
    } catch (const std::exception& e) {
        static int s_atu = 0;
        if (++s_atu <= 40)
            g_logger.error(stdext::format(
                "[ANDAR-TROCA] #%d subida para z=%d abortada em %s (o centro foi movido "
                "assim mesmo): %s", s_atu, (int)pos.z,
                stdext::to_string(newPos).c_str(), e.what()));
    }

    // [ANDAR-ORDEM] agora sim: tiles ja aplicados, pode mover o centro.
    g_map.setCentralPosition(newPos);
    g_lua.callGlobalField("g_game", "onTeleport", m_localPlayer, newPos, pos);
}

void ProtocolGame::parseFloorChangeDown(const InputMessagePtr& msg)
{
    s_msgAbsoluto = true;   // [MEDE-POS]
    Position pos;
    if (g_game.getFeature(Otc::GameMapMovePosition))
        pos = getPosition(msg);
    else
        pos = g_map.getCentralPosition();
    AwareRange range = g_map.getAwareRange();
    pos.z++;

    // [ANDAR-ORDEM] O centro TEM de mudar DEPOIS de ler a descricao do andar.
    //
    // setCentralPosition dispara removeUnawareThings(): movendo o centro +1,+1
    // ANTES de os tiles novos chegarem, o cliente descarta a fileira da borda, e
    // a descricao que vem logo depois e aplicada com a posicao ANTIGA -- sobra
    // uma linha vazia. E o "sempre falta uma fileira ao mudar de andar" relatado
    // em jogo. O OTClient original faz nesta ordem: le a descricao, depois move o
    // centro; este fork tinha invertido.
    Position newPos = pos;
    newPos.x--;
    newPos.y--;

    // MIRACLE proto46: parse the tile stream INLINE (decompile FUN_0058b550),
    // underground floor range 3. pos.z is already incremented above.
    if (g_game.getFeature(Otc::GameMiracleLoginLayout)) {
        int skip = 0;
        // [ANDAR-TROCA] ver comentario do ramo de subida.
        try {
            if (pos.z == Otc::UNDERGROUND_FLOOR) {
                // descended to the first underground floor: floors 8..11, offset -1..-4
                for (int z = pos.z, off = -1; z <= pos.z + 3; ++z, --off)
                    skip = setFloorDescription(msg, pos.x - range.left, pos.y - range.top, z,
                                               range.horizontal(), range.vertical(), off, skip);
            } else if (pos.z > Otc::UNDERGROUND_FLOOR && pos.z <= 28) {
                // deeper underground: one newly-revealed floor at pos.z+3, offset -4
                setFloorDescription(msg, pos.x - range.left, pos.y - range.top, pos.z + 3,
                                    range.horizontal(), range.vertical(), -4, skip);
            }
        } catch (const std::exception& e) {
            static int s_atmd = 0;
            if (++s_atmd <= 20)
                g_logger.error(stdext::format("[ANDAR-TROCA] #%d (miracle) descida z=%d abortada: %s",
                                              s_atmd, (int)pos.z, e.what()));
        }
        return;
    }

    // [ANDAR-TROCA] Mesma protecao da subida. Descer buraco/escada e o caminho
    // mais comum de "ir pra hunt", e era justamente o que nao tinha rede.
    int skip = 0;
    try {
        if (pos.z == Otc::UNDERGROUND_FLOOR) {
            int j, i;
            for (i = pos.z, j = -1; i <= pos.z + Otc::AWARE_UNDEGROUND_FLOOR_RANGE; ++i, --j)
                skip = setFloorDescription(msg, pos.x - range.left, pos.y - range.top, i, range.horizontal(), range.vertical(), j, skip);
        } else if (pos.z > Otc::UNDERGROUND_FLOOR && pos.z < Otc::MAX_Z - 1)
            skip = setFloorDescription(msg, pos.x - range.left, pos.y - range.top, pos.z + Otc::AWARE_UNDEGROUND_FLOOR_RANGE, range.horizontal(), range.vertical(), -3, skip);
    } catch (const std::exception& e) {
        static int s_atd = 0;
        if (++s_atd <= 40)
            g_logger.error(stdext::format(
                "[ANDAR-TROCA] #%d descida para z=%d abortada em %s (o centro foi movido "
                "assim mesmo): %s", s_atd, (int)pos.z,
                stdext::to_string(newPos).c_str(), e.what()));
    }

    // [ANDAR-ORDEM] tiles aplicados; agora move o centro (ver comentario acima).
    g_map.setCentralPosition(newPos);
    g_lua.callGlobalField("g_game", "onTeleport", m_localPlayer, newPos, pos);
}

void ProtocolGame::parseOpenOutfitWindow(const InputMessagePtr& msg)
{
    Outfit currentOutfit = getOutfit(msg);
    std::vector<std::tuple<int, std::string, int> > outfitList;

    if (g_game.getFeature(Otc::GameNewOutfitProtocol)) {
        int outfitCount = g_game.getFeature(Otc::GameTibia12Protocol) ? msg->getU16() : msg->getU8();
        for (int i = 0; i < outfitCount; i++) {
            int outfitId = msg->getU16();
            std::string outfitName = msg->getString();
            int outfitAddons = msg->getU8();
            if (g_game.getFeature(Otc::GameTibia12Protocol)) {
                bool locked = msg->getU8() > 0;
                if (locked) {
                    msg->getU32(); // store offer id
                }
            }
            outfitList.push_back(std::make_tuple(outfitId, outfitName, outfitAddons));
        }
    } else {
        int outfitStart, outfitEnd;
        if (g_game.getFeature(Otc::GameLooktypeU16)) {
            outfitStart = msg->getU16();
            outfitEnd = msg->getU16();
        } else {
            outfitStart = msg->getU8();
            outfitEnd = msg->getU8();
        }

        for (int i = outfitStart; i <= outfitEnd; i++)
            outfitList.push_back(std::make_tuple(i, "", 0));
    }

    std::vector<std::tuple<int, std::string> > mountList;
    std::vector<std::tuple<int, std::string> > wingList;
    std::vector<std::tuple<int, std::string> > auraList;
    std::vector<std::tuple<int, std::string> > shaderList;
    std::vector<std::tuple<int, std::string> > healthBarList;
    std::vector<std::tuple<int, std::string> > manaBarList;
    if (g_game.getFeature(Otc::GamePlayerMounts)) {
        int mountCount = g_game.getFeature(Otc::GameTibia12Protocol) ? msg->getU16() : msg->getU8();
        for (int i = 0; i < mountCount; ++i) {
            int mountId = msg->getU16(); // mount type
            std::string mountName = msg->getString(); // mount name
            if (g_game.getFeature(Otc::GameTibia12Protocol)) {
                bool locked = msg->getU8() > 0;
                if (locked) {
                    msg->getU32(); // store offer id
                }
            }

            mountList.push_back(std::make_tuple(mountId, mountName));
        }
    }

    if (g_game.getFeature(Otc::GameWingsAndAura)) {
        int wingCount = msg->getU8();
        for (int i = 0; i < wingCount; ++i) {
            int wingId = msg->getU16();
            std::string wingName = msg->getString();
            wingList.push_back(std::make_tuple(wingId, wingName));
        }
        int auraCount = msg->getU8();
        for (int i = 0; i < auraCount; ++i) {
            int auraId = msg->getU16();
            std::string auraName = msg->getString();
            auraList.push_back(std::make_tuple(auraId, auraName));
        }
    }

    if (g_game.getFeature(Otc::GameOutfitShaders)) {
        int shaderCount = msg->getU8();
        for (int i = 0; i < shaderCount; ++i) {
            int shaderId = msg->getU16();
            std::string shaderName = msg->getString();
            shaderList.push_back(std::make_tuple(shaderId, shaderName));
        }
    }

    if (g_game.getFeature(Otc::GameHealthInfoBackground)) {
        int count = msg->getU8();
        for (int i = 0; i < count; ++i) {
            int id = msg->getU16();
            std::string name = msg->getString();
            healthBarList.push_back(std::make_tuple(id, name));
        }

        count = msg->getU8();
        for (int i = 0; i < count; ++i) {
            int id = msg->getU16();
            std::string name = msg->getString();
            manaBarList.push_back(std::make_tuple(id, name));
        }
    }

    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        msg->getU8(); // tryOnMount, tryOnOutfit
        msg->getU8(); // mounted?
    }

    g_game.processOpenOutfitWindow(currentOutfit, outfitList, mountList, wingList, auraList, shaderList, healthBarList, manaBarList);
}

void ProtocolGame::parseVipAdd(const InputMessagePtr& msg)
{
    uint id, iconId = 0, status;
    std::string name, desc = "";
    bool notifyLogin = false;

    id = msg->getU32();
    name = g_game.formatCreatureName(msg->getString());
    if (g_game.getFeature(Otc::GameAdditionalVipInfo)) {
        desc = msg->getString();
        iconId = msg->getU32();
        notifyLogin = msg->getU8();
    }
    status = msg->getU8();

    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        int groups = msg->getU8();
        for (int i = 0; i < groups; ++i)
            msg->getU8(); // group id
    }

    // UM BYTE A MAIS NO RUBINOT -- e o que derrubava a tela inteira.
    //
    // Medido byte a byte numa captura real (client_log, "parse exception:
    // opcode=0x00 prev=0xd2 unread=1006"). Cada entrada de VIP no fio e:
    //
    //   d2  4b781600  0a00  "Aaronzinho"  00 00 00 00 00 00 00 00 00 00
    //       u32 id    u16   nome          <--------- 10 bytes --------->
    //
    // e o parser consumia 9: desc(2, vazia) + icon(4) + notify(1) + status(1) +
    // groups(1). O byte que sobrava virava o "opcode" seguinte -- como 0x00 nao
    // existe, o parser abortava e DESCARTAVA o resto da mensagem: 1006 bytes de
    // uma vez, levando junto a descricao de mapa que vinha na mesma mensagem.
    // Na tela isso e o mapa preto.
    //
    // A lista de VIP chega no login e a cada amigo que entra ou sai, por isso o
    // preto aparecia "do nada" no meio do jogo.
    //
    // Nao sei QUAL campo e (os 10 bytes vem todos zerados nas tres entradas
    // capturadas, entao nao da para distinguir). O que a captura prova sem
    // ambiguidade e o TAMANHO. Se um dia aparecer captura com valor nao-zero
    // aqui, da para nomear o campo.
    if (g_game.getFeature(Otc::GameRubinotProtocol))
        msg->getU8();

    g_game.processVipAdd(id, name, status, desc, iconId, notifyLogin);
}

void ProtocolGame::parseVipState(const InputMessagePtr& msg)
{
    uint id = msg->getU32();
    // [D3-STATUS] O formato real e u32 id + u8 status = 6 bytes; sem o u8 o
    // parser fecha 1 byte cedo e o status vira opcode: 0x00 estoura, 0x01 cai no
    // dreno de opcode desconhecido -- os dois descartam o resto da mensagem, e
    // 100% dos rabos perdidos comecavam num 0xB4 TextMessage, dois deles levando
    // junto 0xA0 PlayerStats e dado de criatura.
    // NAO ligo GameLoginPending no features.lua: ela tambem inverte
    // parseLogin->parsePendingGame e o gate de processGameStart -- trocaria um
    // defeito por dois. Amplio a condicao so aqui.
    if (g_game.getFeature(Otc::GameLoginPending) || g_game.getFeature(Otc::GameRubinotProtocol)) {
        uint status = msg->getU8();
        g_game.processVipStateChange(id, status);
    } else {
        g_game.processVipStateChange(id, 1);
    }
}

void ProtocolGame::parseVipLogout(const InputMessagePtr& msg)
{
    uint id = msg->getU32();
    g_game.processVipStateChange(id, 0);
}

void ProtocolGame::parseVipGroupData(const InputMessagePtr& msg)
{
    int size = msg->getU8();
    for (int i = 0; i < size; ++i) {
        msg->getU8(); // group id
        msg->getString(); // group name
        msg->getU8(); // unkown
    }

    msg->getU8(); // max vip groups
}

void ProtocolGame::parseTutorialHint(const InputMessagePtr& msg)
{
    int id = msg->getU8();
    g_game.processTutorialHint(id);
}

void ProtocolGame::parseCyclopediaMapData(const InputMessagePtr& msg)
{
    if (g_game.getFeature(Otc::GameTibia12Protocol)) {
        int type = msg->getU8();
        switch (type) {
        case 0:
            break;
        case 1:
        {
            int count = msg->getU16();
            for (int i = 0; i < count; ++i) {
                msg->getU8();
                msg->getU8();
                msg->getU8();
                msg->getU8();
            }
            count = msg->getU16();
            for (int i = 0; i < count; ++i) {
                msg->getU16();
            }
            count = msg->getU16();
            for (int i = 0; i < count; ++i) {
                msg->getU16();
            }
            break;
        }
        case 2: // raid
        {
            getPosition(msg);
            msg->getU8();
            break;
        }
        case 3:
        {
            msg->getU8();
            msg->getU8();
            msg->getU8();
            break;
        }
        case 4:
        {
            msg->getU8();
            msg->getU8();
            msg->getU8();
            break;
        }
        // [DD-LAYOUT] O contador esta um byte ADIANTE do que se lia aqui.
        //
        // Layout do servidor, medido byte a byte em 25 dumps de producao:
        //     [dd][05][u16 areaId][u8 A][u8 B][u8 count] + count * (pos 5B + u8)
        // O codigo antigo lia u16, u8, e tomava o TERCEIRO campo (o B, em +5)
        // como contagem -- quando o count real esta em +6.
        //
        // POR QUE ISSO PINTAVA O MAPA DE PRETO. Distribuicao medida de (B,count):
        // (7,0) 19x, (7,7) 8x, (7,9) 8x, (0,0) 9x. Nos 19 casos em que o servidor
        // manda count=0 nos liamos 7 e engoliamos 42 bytes a mais, caindo 15
        // bytes DENTRO da mensagem de texto que vem logo atras:
        //     "You have entere|d the subarea Svargrond Surroundings."
        // O 'd' de "entered" e 0x64 = GameServerFullMap, e o getPosition seguinte
        // lia " the" como coordenada: x=29728 y=25960 z=32 -- exatamente o que o
        // log [BOX] registrou ("centro 29728 25960 32", com z=32 impossivel).
        // Dai vinha o [MAPDESC] EOF/desync nz=30, o setMapDescription apagando
        // tiles reais e o [B-CLEAN] comendo a criatura que estava na tela.
        //
        // Confirmacao a jusante: com este layout os bytes seguintes casam
        // perfeitamente com 0x8F CreatureSpeed (u32+u16+u16) e 0x92
        // CreatureUnpass (u32+u8), e a caminhada decodifica 90 ocorrencias de
        // 0xDD sem uma unica dessincronizacao.
        case 5:
        {
            if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                msg->getU16();              // areaId
                msg->getU8();               // A
                msg->getU8();               // B  <- era lido como contagem
                const int count = msg->getU8();
                for (int i = 0; i < count; ++i) {
                    getPosition(msg);
                    msg->getU8();
                }
            } else {
                msg->getU16();
                msg->getU8();
                const int count = msg->getU8();
                for (int i = 0; i < count; ++i) {
                    getPosition(msg);
                    msg->getU8();
                }
            }
            break;
        }
        case 6:
        {
            break;
        }
        // [DD-LAYOUT] O type 7 carrega um u8. Fechamento independente num dump de
        // producao: `dd 07 00` seguido de `b4 13 1f 00` + exatamente 31 bytes de
        // "Your questlog has been updated." (0x1f = 31). Sem consumir o 00 o
        // parser lia o 0xb4 um byte cedo demais.
        case 7:
        {
            if (g_game.getFeature(Otc::GameRubinotProtocol))
                msg->getU8();
            break;
        }
        // [ANGULO-C] O type 8 NAO e vazio no RubinOT: le u16 + u8 (3 bytes).
        // Fonte: decompilacao de sub_140726950 (handler do 0xDD neste dump),
        // case 8 -> sub_140B758A0 (getU16) + sub_1406FF4D0 (getU8).
        //
        // Com o `break` vazio o parser saia 3 bytes adiantado e lia dado como
        // opcode. No client_log isso aparecia como uma familia de orfaos SEMPRE
        // com prev=0xdd -- 0x0d, 0x0e, 0x02, 0x4d, 0x77 -- com dumps de forma
        // identica: `<u16 V> <u8 K> d9 <u16 V>` e logo atras um 0x6C RemoveThing
        // com posicao valida. Ou seja, o 0x6C da criatura ia junto no dreno do
        // orfao. Numa sessao com este case corrigido, "no creature found to move"
        // caiu de 109 para 0 e os orfaos com prev=0xdd sumiram.
        //
        // O log abaixo NAO consome bytes -- e so para conseguir medir quantas
        // vezes o type 8 chega por sessao e correlacionar numa validacao isolada.
        case 8:
        {
            if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                msg->getU16();
                msg->getU8();
                MIRACLE_THROTTLE_LOG(stdext::format(
                    "[0xdd-t8] consumido u16+u8, unread=%d", (int)msg->getUnreadSize()));
            }
            break;
        }
        case 9:
        {
            msg->getU32();
            msg->getU32();
            int count = msg->getU8();
            for (int i = 0; i < count; ++i) {
                msg->getU16();
                msg->getU32();
                msg->getU32();
                msg->getU8();
            }
            break;   // [DD-9] faltava: caia no case 10 e lia um u16 a mais
        }
        case 10:
        {
            msg->getU16();
            break;
        }
        // [DD-LAYOUT] O type 11 tem o MESMO formato do 10: um u16. Media em 21
        // blocos hex de producao. Prova causal direta no log: o dump
        // `dd 0a 0e 02 dd 0b 0e 02` traz o u16 0x020e nos dois, e com o case 11
        // sem consumi-lo o byte baixo 0x0e aparecia como
        // "[unhandled-opcode] 0x0e prev=0xdd".
        //
        // (O valor NAO e o mesmo campo do type 5: 10 e 11 so assumem {0, 0x1c} e
        // sempre concordam entre si, enquanto o do type 5 difere em 21 de 21
        // blocos. Sao coisas diferentes com o mesmo tamanho.)
        case 11:
        {
            if (g_game.getFeature(Otc::GameRubinotProtocol))
                msg->getU16();
            break;
        }
        // [DD-LAYOUT] Subtipo que nao conhecemos: DRENA em vez de voltar.
        //
        // O `if (type != 0) return` abaixo devolvia o controle tendo consumido
        // so o byte do tipo, e o parser passava a ler o PAYLOAD como se fossem
        // opcodes -- o mecanismo exato que produziu o mapa preto. Perder o resto
        // desta mensagem custa caro, mas e local e se recupera na proxima;
        // dessincronizar corrompe o mapa e as criaturas ate o relogin.
        default:
        {
            if (g_game.getFeature(Otc::GameRubinotProtocol)) {
                MIRACLE_THROTTLE_LOG(stdext::format(
                    "[DD-LAYOUT] subtipo 0xDD DESCONHECIDO type=%d, drenando %d byte(s) "
                    "-- anote e meca o layout antes de tratar",
                    type, (int)msg->getUnreadSize()));
                while (!msg->eof())
                    msg->getU8();
                return;
            }
            break;
        }
        }
        if (type != 0)
            return;
    }

    Position pos = getPosition(msg);
    int icon = msg->getU8();
    std::string description = msg->getString();

    bool remove = false;
    if (g_game.getFeature(Otc::GameMinimapRemove))
        remove = msg->getU8() != 0;

    if (!remove)
        g_game.processAddAutomapFlag(pos, icon, description);
    else
        g_game.processRemoveAutomapFlag(pos, icon, description);
}

void ProtocolGame::parseQuestLog(const InputMessagePtr& msg)
{
    std::vector<std::tuple<int, std::string, bool> > questList;
    int questsCount = msg->getU16();
    for (int i = 0; i < questsCount; i++) {
        int id = msg->getU16();
        std::string name = msg->getString();
        bool completed = msg->getU8();
        questList.push_back(std::make_tuple(id, name, completed));
    }

    g_game.processQuestLog(questList);
}

void ProtocolGame::parseQuestLine(const InputMessagePtr& msg)
{
    std::vector<std::tuple<std::string, std::string, int>> questMissions;
    int questId = msg->getU16();
    int missionCount = msg->getU8();
    for (int i = 0; i < missionCount; i++) {
        int missionId = 0;
        if (g_game.getFeature(Otc::GameTibia12Protocol) || g_game.getFeature(Otc::GameMissionId))
            missionId = msg->getU16();

        std::string missionName = msg->getString();
        std::string missionDescrition = msg->getString();
        questMissions.push_back(std::make_tuple(missionName, missionDescrition, missionId));
    }

    g_game.processQuestLine(questId, questMissions);
}

void ProtocolGame::parseChannelEvent(const InputMessagePtr& msg)
{
    uint16 channelId = msg->getU16();
    std::string name = g_game.formatCreatureName(msg->getString());
    uint8 type = msg->getU8();

    g_lua.callGlobalField("g_game", "onChannelEvent", channelId, name, type);
}

void ProtocolGame::parseItemInfo(const InputMessagePtr& msg)
{
    std::vector<std::tuple<ItemPtr, std::string>> list;
    int size = msg->getU8();
    for (int i = 0; i < size; ++i) {
        ItemPtr item(new Item);
        item->setId(msg->getU16());
        item->setCountOrSubType(g_game.getFeature(Otc::GameCountU16) ? msg->getU16() : msg->getU8());

        std::string desc = msg->getString();
        list.push_back(std::make_tuple(item, desc));
    }

    g_lua.callGlobalField("g_game", "onItemInfo", list);
}

void ProtocolGame::parsePlayerInventory(const InputMessagePtr& msg)
{
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);
    int size = msg->getU16();

    // ---- RubinOT / Cellenium 1520 -------------------------------------------
    // A entrada NAO e [u32 id][u8 subtype][u16 count]: o count e um inteiro de
    // TAMANHO VARIAVEL, entao a entrada mede 6, 7, 8 ou 9 bytes. Com o u16 fixo
    // cada entrada comia 1 byte a mais e o registro fechava 12..17 bytes depois
    // do fim real -- o 0x1C/0x83/0x6C/0x4B que vem colado eram lidos como lixo,
    // caia no default, a mensagem inteira era drenada e os blocos 0x4B do mapa
    // novo se perdiam (mapa nao chega ao viajar de barco; so relogar resolve).
    //
    //   u16 size
    //   size x [ u32 id | u8 subtype | count ]
    //
    // count = "prefix varint": os 2 bits altos do PRIMEIRO byte dizem quantos
    // bytes EXTRA vem depois, e o valor e big-endian com os 6 bits baixos do
    // primeiro byte como parte mais significativa:
    //   0x00..0x3f -> 1 byte,  v = b
    //   0x40..0x7f -> 2 bytes, v = ((b & 0x3f) << 8) | b1
    //   0x80..0xbf -> 3 bytes
    //   0xc0..0xff -> 4 bytes
    // Provas (o valor decodificado bate com o item):
    //   41 f4 -> 500 no id 10295 (municao)   40 6f -> 111 no id 9650
    //   40 5a ->  90 no 3031 (gold coin)     40 58 ->  88 no 3035 (platinum)
    //
    // FECHAMENTO: 20 registros completos nas capturas decifradas (sess/*/msg_0004,
    // cellenium_msgs*/msg_0003, frame4.bin, map_stream.bin, probe_stream*.bin,
    // recovered_msgs/1.2.3.19_*_msg_0004) -- em TODOS o numero de entradas lidas
    // bate exatamente com o u16 size e o registro termina no byte onde comeca o
    // proximo record. Duas cardinalidades diferentes: size=18 -> 113 bytes
    // (16 counts de 1 byte + 2 de 2), size=7 -> 45 bytes (7 counts de 1 byte).
    // Nas 20 amostras o subtype foi sempre 0x00 e o count nunca passou de 2 bytes.
    // O mesmo modelo reproduz byte a byte o dump do client vivo (o registro que
    // desandava) e para exatamente no 0x1C que precede o 0x83/0x6C na posicao
    // 32340,31108,6 -- a posicao do proprio jogador no log.
    if (rubinot) {
        for (int i = 0; i < size; ++i) {
            msg->getU32();                  // item id (u32 neste fork)
            msg->getU8();                   // subtype / tier (0x00 nas capturas)
            const uint8 c = msg->getU8();   // count, primeiro byte
            for (int extra = (c >> 6); extra > 0; --extra)
                msg->getU8();
        }
        return;
    }

    for (int i = 0; i < size; ++i) {
        msg->getU16();  // id
        msg->getU8();   // subtype
        msg->getU16();  // count
    }
}

void ProtocolGame::parseModalDialog(const InputMessagePtr& msg)
{
    uint32 id = msg->getU32();
    std::string title = msg->getString();
    std::string message = msg->getString();

    int sizeButtons = msg->getU8();
    std::vector<std::tuple<int, std::string> > buttonList;
    for (int i = 0; i < sizeButtons; ++i) {
        std::string value = msg->getString();
        int id = msg->getU8();
        buttonList.push_back(std::make_tuple(id, value));
    }

    int sizeChoices = msg->getU8();
    std::vector<std::tuple<int, std::string> > choiceList;
    for (int i = 0; i < sizeChoices; ++i) {
        std::string value = msg->getString();
        int id = msg->getU8();
        choiceList.push_back(std::make_tuple(id, value));
    }

    int enterButton, escapeButton;
    if (g_game.getProtocolVersion() > 970) {
        escapeButton = msg->getU8();
        enterButton = msg->getU8();
    } else {
        enterButton = msg->getU8();
        escapeButton = msg->getU8();
    }

    bool priority = msg->getU8() == 0x01;

    g_game.processModalDialog(id, title, message, buttonList, enterButton, escapeButton, choiceList, priority);
}

void ProtocolGame::parseClientCheck(const InputMessagePtr& msg)
{
    const uint32 n = msg->getU32();
    // RubinOT (FUN_1405396f0): o u8 so vem quando o u32 e diferente de zero.
    // No corpus todas as amostras tem n != 0, entao o comportamento e igual ao
    // padrao; o guard existe para nao desandar o pacote se aparecer n == 0.
    if (!g_game.getFeature(Otc::GameRubinotProtocol) || n != 0)
        msg->getU8();
}

void ProtocolGame::parseGameNews(const InputMessagePtr& msg)
{
    msg->getU32();
    msg->getU8();
}

void ProtocolGame::parseMessageDialog(const InputMessagePtr& msg)
{
    msg->getU8();
    msg->getString();
}

void ProtocolGame::parseBlessDialog(const InputMessagePtr& msg)
{
    // parse bless amount
    uint8_t totalBless = msg->getU8(); // total bless

    // parse each bless
    for (int i = 0; i < totalBless; i++) {
        msg->getU16(); // bless bit wise
        msg->getU8(); // player bless count
        if (g_game.getProtocolVersion() >= 1220) {
            msg->getU8(); // store?
        }
    }

    // parse general info
    msg->getU8(); // premium
    msg->getU8(); // promotion
    msg->getU8(); // pvp min xp loss
    msg->getU8(); // pvp max xp loss
    msg->getU8(); // pve exp loss
    msg->getU8(); // equip pvp loss
    msg->getU8(); // equip pve loss
    msg->getU8(); // skull
    msg->getU8(); // aol

    // parse log
    uint8_t logCount = msg->getU8(); // log count
    for (int i = 0; i < logCount; i++) {
        msg->getU32(); // timestamp
        msg->getU8(); // color message (0 = white loss, 1 = red)
        msg->getString(); // history message
    }
}

void ProtocolGame::parseResourceBalance(const InputMessagePtr& msg)
{
    uint8_t type = msg->getU8();
    // RubinOT: a largura do valor DEPENDE DO TIPO -- nao e u64 sempre, nem
    // "u32 so no 0x50" (esse era o remendo anterior, achado por tentativa).
    //
    // Prova pela decompilacao (rubinot_dx.exe, tabela de salto 0x140514c24
    // indice 0xEE-9 -> FUN_14053d590): o handler monta na pilha um
    // vector<uint8> LITERAL de OITO tipos, com dois movs imediatos
    //     mov dword [rsp+0x38], 0x21201f1e   -> 1e 1f 20 21
    //     mov dword [rsp+0x3c], 0x57563c50   -> 50 3c 56 57
    // copia para o heap (operator new(8)) e faz uma busca linear pelo tipo
    // lido (0x14053d657: "cmp byte [rcx], sil"). Se ACHOU, le 4 bytes inline
    // em little endian (0x14053d66f, checkRead(4)); se NAO achou, chama
    // 0x140b6e1c0 = getU64 (checkRead(8)). Em seguida, e SO se o tipo for
    // 0xCA, le mais um u8 (0x14053d6c3: "cmp sil, 0xca").
    //
    // Fechamento por bytes no log vivo (client_log.txt, excecao
    // "opcode=0x00 prev=0xee unread=631"), tres registros 0xEE em sequencia:
    //     @51903 ee <tipo u64>  + 8 bytes 00            -> proximo em 51913
    //     @51913 ee 56 00 00 00 00                      -> proximo em 51919
    //     @51919 ee 57 00 00 00 00                      -> proximo em 51925 = 0x5B
    // Com o modelo antigo (10 bytes fixos) o parser lia o opcode em 51923,
    // que e o 3o byte do valor do tipo 0x57 (0x00), e a mensagem morria com
    // 631 bytes por ler. Os tres 0xEE de @51518/@51528/@51538 (que ja fechavam
    // em 0x61 com 10 bytes) sao todos de tipo fora da lista, entao continuam
    // lendo u64 -- a mudanca nao regride o caminho de login que ja funcionava.
    uint64_t amount;
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        // 0x59: visto no login como "ee 59 00 00 00 00" seguido do 0xD4 (grupos de
        // VIP) -- o servidor manda u32, nao u64 (04/12/2026, 7 capturas).
        static const uint8_t kU32Types[9] = { 0x1E, 0x1F, 0x20, 0x21, 0x50, 0x3C, 0x56, 0x57, 0x59 };
        bool is32 = false;
        for (int i = 0; i < 9; ++i)
            if (kU32Types[i] == type) { is32 = true; break; }
        amount = is32 ? (uint64_t)msg->getU32() : msg->getU64();
        if (type == 0xCA)
            msg->getU8();   // FUN_14053d590 @0x14053d6c9
        // guarda o saldo para a loja: o 0x7B do RubinOT nao manda dinheiro
        if (type == 0x00) g_rubinotSaldoBanco = amount;
        else if (type == 0x01) g_rubinotSaldoBolso = amount;
    } else {
        amount = msg->getU64();
    }
    g_lua.callGlobalField("g_game", "onResourceBalance", type, amount);
}

void ProtocolGame::parseServerTime(const InputMessagePtr& msg)
{
    uint8_t minutes = msg->getU8();
    uint8_t seconds = msg->getU8();
    g_lua.callGlobalField("g_game", "onServerTime", minutes, seconds);
}

void ProtocolGame::parseQuestTracker(const InputMessagePtr& msg)
{
    msg->getU8();
    msg->getU16();
}

void ProtocolGame::parseImbuementWindow(const InputMessagePtr& msg)
{
    int itemId = msg->getU16();
    int slots = msg->getU8();

    std::map<int, std::tuple<Imbuement, int, int>> activeSlots;
    for (int i = 0; i < slots; ++i) {
        bool info = msg->getU8() == 1;
        if (info) {
            Imbuement imbuement = getImbuementInfo(msg);
            int duration = msg->getU32();
            int removalCost = msg->getU32();
            activeSlots[i] = std::make_tuple(imbuement, duration, removalCost);
        }
    }

    int imbuements_size = msg->getU16();
    std::vector<Imbuement> imbuements;
    for (int i = 0; i < imbuements_size; ++i) {
        imbuements.push_back(getImbuementInfo(msg));
    }

    std::vector<ItemPtr> needItems;
    int needItems_count = msg->getU32();
    for (int i = 0; i < needItems_count; ++i) {
        int item = msg->getU16();
        int count = msg->getU16();
        needItems.push_back(Item::create(item, count));
    }

    g_lua.callGlobalField("g_game", "onImbuementWindow", itemId, slots, activeSlots, imbuements, needItems);
}

void ProtocolGame::parseCloseImbuementWindow(const InputMessagePtr&)
{
    g_lua.callGlobalField("g_game", "onCloseImbuementWindow");
}

// [BESTIARY] 0xD5 -- lista de racas. Decodificado do wire real:
//   d5 | 16 00 (=22 racas) | 08 00 "Amphibic" 0b 00 0b 00 | 07 00 "Aquatic" 28 00 28 00 | ...
// ou seja: u16 quantidade, e por raca string(nome) + u16 total + u16 conhecidos.
// Chega em resposta ao openCyclopedia (0xE1). Antes nao havia case: caia em
// "[unhandled-opcode] 0xd5" e a aba Bestiary abria vazia.
void ProtocolGame::parseRubinotBestiaryRaces(const InputMessagePtr& msg)
{
    const int quantidade = (int)msg->getU16();
    std::vector<BestiaryRace> racas;
    for (int i = 0; i < quantidade && msg->getUnreadSize() >= 6; ++i) {
        BestiaryRace r;
        r.name = msg->getString();
        r.total = msg->getU16();
        r.known = msg->getU16();
        racas.push_back(r);
    }
    static int s_br = 0;
    if (++s_br <= 10) {
        // O pacote nao acaba nas racas: sobram bytes (medido: 148). Despejo o
        // resto para decodificar -- e o candidato natural a ser o bloco de
        // charms, que ainda nao aparece na aba.
        const std::string buf = msg->getBuffer();
        const int off = (int)buf.size() - (int)msg->getUnreadSize();
        const int n = std::min<int>(160, (int)buf.size() - off);
        std::string hx;
        for (int k = 0; k < n; k++) hx += stdext::format("%02x", (int)(uint8)buf[off + k]);
        g_logger.error(stdext::format("[BESTIARY] 0xD5 %d racas (sobra=%d) 1a='%s' resto:%s",
            (int)racas.size(), (int)msg->getUnreadSize(),
            racas.empty() ? "" : racas[0].name.c_str(), hx.c_str()));
    }

    g_lua.callGlobalField("g_game", "updateBestiaryGroup", racas);
}

// [BESTIARY] 0xD6 -- monstros de uma raca, resposta ao clique no grupo.
// Decodificado do wire (Amphibic, que tem 11 monstros):
//   d6 | 08 00 "Amphibic" | 0b 00 | 06 01 00 01 02 01 00 00 | 0b 01 00 01 01 01 00 00 | ...
// O lua (bestiary.lua:203-205) le cada entrada como ARRAY: [1]=id, [2]=nivel,
// [3]=experiencia extra -- por isso devolvo tuplas, que o push_luavalue converte
// em tabela indexada.
void ProtocolGame::parseRubinotBestiaryOverview(const InputMessagePtr& msg)
{
    const std::string raca = msg->getString();
    const int quantidade = (int)msg->getU16();
    std::vector<std::tuple<int, int, int>> monstros;
    for (int i = 0; i < quantidade && msg->getUnreadSize() >= 8; ++i) {
        const int id = (int)msg->getU16();
        msg->getU8();                          // 0 em todas as amostras
        const int nivel = (int)msg->getU8();   // 1..4 (a UI mostra nivel-1 " / 3")
        msg->getU8();                          // dificuldade
        msg->getU8();                          // ocorrencia
        const int extra = (int)msg->getU16();
        monstros.push_back(std::make_tuple(id, nivel, extra));
    }
    static int s_bo = 0;
    if (++s_bo <= 10)
        g_logger.error(stdext::format("[BESTIARY] 0xD6 raca='%s' %d monstros (sobra=%d)",
            raca.c_str(), (int)monstros.size(), (int)msg->getUnreadSize()));

    g_lua.callGlobalField("g_game", "updateBestiaryOverview", raca, monstros, 0);
}

// [BESTIARY] 0xD7 -- dados de um monstro. Por enquanto extraio o NOME (que e o
// que falta na lista: nao ha base de monstros local) e despejo o RESTO em hex,
// porque a pagina de detalhe do lua exige campos que ainda nao decodifiquei
// (health, armor, experience, elements, location...). Emitir a pagina com esses
// campos zerados mostraria numero errado como se fosse real -- prefiro so o nome.
void ProtocolGame::parseRubinotBestiaryMonster(const InputMessagePtr& msg)
{
    const int raceId = (int)msg->getU16();
    // ATENCAO: esta string e o nome da RACA (Amphibic, Dragon...), NAO o nome do
    // monstro. Medido: pedindo os monstros 262/267/271 (todos da raca Amphibic)
    // o servidor devolveu 'Amphibic' nos tres. Com a raca Dragon isso enganava,
    // porque raca e monstro tem o mesmo nome. Ou seja: o servidor NAO manda o
    // nome do monstro -- o client oficial o tira da tabela local dele. Nao
    // registro mais nada aqui para nao encher a lista de nome errado.
    const std::string raca = msg->getString();

    static int s_bm = 0;
    if (++s_bm <= 6) {
        const std::string buf = msg->getBuffer();
        const int off = (int)buf.size() - (int)msg->getUnreadSize();
        const int n = std::min<int>(600, (int)buf.size() - off);
        std::string hx;
        for (int k = 0; k < n; k++) hx += stdext::format("%02x", (int)(uint8)buf[off + k]);
        g_logger.error(stdext::format("[BESTIARY] 0xD7 monstro=%d raca='%s' resto(%d):%s",
            raceId, raca.c_str(), (int)msg->getUnreadSize(), hx.c_str()));
    }
    while (!msg->eof()) msg->getU8();   // drena: o layout completo ainda nao foi fechado
}

// [HIGHSCORE] 0xB1 do RubinOT. Layout portado do handler lua de
// modules/game_protocol/protocol.lua (que NUNCA roda neste servidor -- ver o
// gate GameTibia12Protocol). A UI e mods/game_highscores, que espera:
//   onHighscores(mundos, mundoSel, vocacoes, vocacaoSel, categorias,
//                categoriaSel, pagina, paginas, personagens, ultimaAtualizacao)
// e cada personagem como array [1]=rank [2]=nome [3]=vocacao [4]=mundo
// [5]=level [6]=ehJogador [7]=pontos.
void ProtocolGame::parseRubinotHighscores(const InputMessagePtr& msg)
{
    // [HIGHSCORE-RAW] Despejo unico do corpo inteiro. O dump da excecao (2038)
    // corta em cur+64, entao dos ~1878 bytes desta resposta so 288 chegavam ao
    // log e a cauda (paginacao, layout por entrada, lastUpdate) ficava cega.
    {
        static int s_hs = 0;
        if (++s_hs <= 2) {
            const std::string buf = msg->getBuffer();
            const int off = (int)buf.size() - (int)msg->getUnreadSize();
            std::string hx;
            for (size_t k = (size_t)off; k < buf.size(); ++k)
                hx += stdext::format("%02x", (int)(uint8)buf[k]);
            g_logger.error(stdext::format("[HIGHSCORE-RAW] corpo de %d bytes: %s",
                (int)msg->getUnreadSize(), hx.c_str()));
        }
    }

    // Resposta curta `b1 01` = sem dados (sendHighscoresNoData do Canary). Seguir
    // lendo daqui estoura o buffer. E chamar onHighscores com listas vazias seria
    // PIOR que nao chamar: ele abre com clearOptions() nos tres combos
    // (highscores.lua:252/260/269) e apagaria os filtros ja carregados, sem
    // caminho de volta sem uma resposta completa.
    const int semDados = (int)msg->getU8();
    if (semDados != 0) {
        g_logger.error("[HIGHSCORE] 0xB1 respondeu sem dados -- filtros preservados");
        return;
    }

    std::vector<std::string> mundos;
    const int nm = (int)msg->getU8();
    for (int i = 0; i < nm; ++i) mundos.push_back(msg->getString());
    const std::string mundoSel = msg->getString();

    // [HIGHSCORE-2B] AQUI estava a janela vazia. Ha dois bytes entre o mundo
    // selecionado e a lista de vocacoes que o parse anterior nao consumia. Medido
    // no pacote real (client_log.txt:9130738): `... 08 00 'Malveria' 00 00 07`.
    // Sem consumi-los, o primeiro 0x00 virava "0 vocacoes", vocacaoSel comia
    // `00 07 ff ff`, nc saia 0xff=255 e o parse estourava num getString de
    // 0xffff -- excecao capturada em 2046, que so loga e retorna, entao
    // onHighscores NUNCA era chamado. Combos vazios, tabela vazia, "1/?".
    // Leitura FIXA de 2 bytes de proposito: sob as duas hipoteses vivas (string
    // vazia de tiposPvp ecoada, ou os dois u8 Game World Category / BattlEye do
    // Canary) o campo ocupa exatamente 2 bytes. Os valores vao para o log; se um
    // dia sairem diferentes de zero, o [HIGHSCORE-RAW] acima diz o que sao.
    const int campoA = (int)msg->getU8();
    const int campoB = (int)msg->getU8();

    // Vocacoes e categorias sobem para o lua COM O ID COMO CHAVE, nao como array
    // denso: o handler faz vocations[selectedVocation] (highscores.lua:264) e o
    // getIndex() devolve a CHAVE ao servidor no proximo filtro (:241-249, usado
    // em :331 e :352). Os ids reais nao sao 1..N -- sao 0xFFFFFFFF=(all), 0=None,
    // 1=Sorcerer, 2=Druid, 3=Paladin, 4=Knight, 5=Monk.
    std::map<double, std::string> vocacoes;
    const int nv = (int)msg->getU8();
    for (int i = 0; i < nv; ++i) {
        const double vid = (double)msg->getU32();
        vocacoes[vid] = msg->getString();
    }
    // double, nao int: 0xFFFFFFFF ("todas") vira -1 em int. E o mesmo cuidado que
    // game.cpp:1451 ja documenta no caminho de envio e que faltou aqui.
    const double vocacaoSel = (double)msg->getU32();

    std::map<int, std::string> categorias;
    const int nc = (int)msg->getU8();
    for (int i = 0; i < nc; ++i) {
        const int cid = (int)msg->getU8();
        categorias[cid] = msg->getString();
    }
    const int categoriaSel = (int)msg->getU8();

    // pagina ANTES de paginas: e a ordem da assinatura de onHighscores no mod
    // OFICIAL extraido (mods-ported/game_highscores/highscores.lua:251), que e o
    // contrato C++->lua do proprio cliente do RubinOT. Estava invertido.
    const int pagina = (int)msg->getU16();
    const int paginas = (int)msg->getU16();

    // ehJogador vai como bool porque em Lua o numero 0 e VERDADEIRO -- com int,
    // `if character[6] then` (highscores.lua:296) pintava TODAS as linhas de verde.
    std::vector<std::tuple<int, std::string, int, std::string, int, bool, double>> personagens;
    const int ne = (int)msg->getU8();
    for (int i = 0; i < ne && msg->getUnreadSize() >= 8; ++i) {
        const int rank = (int)msg->getU32();
        const std::string nome = msg->getString();
        msg->getString();                       // titulo (a UI nao usa)
        const int voc = (int)msg->getU8();
        const std::string mundo = msg->getString();
        const int level = (int)msg->getU16();
        const bool ehJogador = msg->getU8() != 0;
        const double pontos = (double)msg->getU64();
        personagens.push_back(std::make_tuple(rank, nome, voc, mundo, level, ehJogador, pontos));
    }
    if (msg->getUnreadSize() >= 7) { msg->getU8(); msg->getU8(); msg->getU8(); }
    const int ultimaAtualizacao = (msg->getUnreadSize() >= 4) ? (int)msg->getU32() : 0;

    // Ids de vocacao vistos nas entradas: o filtro anuncia 0..5, mas as entradas
    // trazem ids promovidos (13 visto em jogo) que nao estao na lista. Logar os
    // distintos diz de que faixa eles sao sem precisar de outra sessao.
    {
        std::set<int> vistos;
        for (const auto& e : personagens) vistos.insert(std::get<2>(e));
        std::string ids;
        for (int v : vistos) ids += stdext::format("%d ", v);
        g_logger.error(stdext::format("[HIGHSCORE-VOC] ids nas entradas: %s| lista do filtro tem %d",
            ids.c_str(), (int)vocacoes.size()));
    }

    // 'sobra' tem de ser 0. Se nao for, ainda ha campo desconhecido na cauda.
    g_logger.error(stdext::format(
        "[HIGHSCORE] 0xB1 %d mundos, %d vocacoes, %d categorias, %d entradas | pag %d/%d | campo2b=%d,%d (sobra=%d)",
        (int)mundos.size(), (int)vocacoes.size(), (int)categorias.size(), (int)personagens.size(),
        pagina, paginas, campoA, campoB, (int)msg->getUnreadSize()));

    g_lua.callGlobalField("g_game", "onHighscores", mundos, mundoSel, vocacoes, vocacaoSel,
                          categorias, categoriaSel, pagina, paginas, personagens, ultimaAtualizacao);
}

void ProtocolGame::parseCyclopedia(const InputMessagePtr& msg)
{
    // [BESTIARY-RESP] A resposta da Bestiary/Charms do RubinOT chega aqui (0xDA)
    // e o layout ainda NAO foi decodificado -- o corpo antigo lia um u16 e
    // ignorava. Enquanto nao ha formato, despejo os bytes para decodificar com
    // dado real (o pedido correspondente sai em sendRubinotBestiary*). NAO
    // consumir alem do u16 de proposito: sem saber o tamanho, drenar erraria.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        static int s_cyc = 0;
        if (++s_cyc <= 12) {
            const std::string buf = msg->getBuffer();
            const int off = (int)buf.size() - (int)msg->getUnreadSize();
            const int n = std::min<int>(160, (int)buf.size() - off);
            std::string hx;
            for (int k = 0; k < n; k++) hx += stdext::format("%02x", (int)(uint8)buf[off + k]);
            g_logger.error(stdext::format(
                "[BESTIARY-RESP] #%d 0xDA unread=%d hex:%s",
                s_cyc, (int)msg->getUnreadSize(), hx.c_str()));
        }
    }
    msg->getU16(); // race id
}

void ProtocolGame::parseCyclopediaNewDetails(const InputMessagePtr& msg)
{
    // No RubinOT o 0xD9 NAO e "cyclopedia new details": e o BestiaryTracker
    // (confirmado pela tabela ServerPackets do client oficial). E, pior, este
    // handler nao consumia NADA -- so registrava -- entao o byte seguinte era
    // lido como opcode e o resto da mensagem ia embora no dreno. Como junto vao
    // os pacotes que movem o centro do mapa, e isso que deixava o personagem
    // desenhado longe de onde esta (medido: "[CENTRO] ... dx=+11 dy=-11").
    //
    // Layout, de duas amostras independentes do log. Depois do texto
    // "You have unlocked '<monstro>' info." vem a mesma trinca repetida em tres
    // opcodes, com o id de raca igual nos tres:
    //
    // CORRECAO 17/08: o registro tem DOIS bytes, nao tres. Li tres antes e
    // passei a comer o 0x6C do pacote seguinte, gerando orfaos novos com
    // prev=0xd9 (0xd6, 0xbd, 0x33). A ancora e o 0x6C (RemoveThing) logo apos,
    // cuja posicao valida fecha o tamanho. Tres amostras, todas com 2 bytes:
    //   d9 | 2b 04 | 6c 33 7f e3 7e 07 04   -> x=32563 y=32483 z=7
    //   d9 | 2b 04 | 6c 2e 7f dc 7e 07 03   -> x=32558 y=32476 z=7
    //   d9 | 04 01 | 6c 1a 7e 54 79 07 03   -> x=32282 y=31060 z=7
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        const uint16 raca = msg->getU16();
        // [PONTE-BESTIARY] o tracker chega junto com o loot da criatura morta:
        // e a unica ocasiao em que o servidor liga um raceId a um monstro
        // concreto. Registrando aqui, o Bestiary passa a exibir nome (e imagem,
        // pela juncao com o outfit aprendido no mundo) conforme o jogador caca.
        if (raca > 0 && !g_ultimoLootNome.empty()) {
            g_things.setMonsterName((int)raca, g_ultimoLootNome);
            static int s_pb = 0;
            if (++s_pb <= 40 || (s_pb % 100) == 0)
                g_logger.error(stdext::format("[PONTE-BESTIARY] #%d raca=%d -> '%s'",
                    s_pb, (int)raca, g_ultimoLootNome.c_str()));
            g_ultimoLootNome.clear();
        }
        g_lua.callGlobalField("g_game", "onBestiaryTracker", (int)raca);
        return;
    }
    g_logger.info("parseCyclopediaNewDetails should be implemented in lua");
}

void ProtocolGame::parseDailyRewardState(const InputMessagePtr& msg)
{
    msg->getU8(); // state
}

void ProtocolGame::parseOpenRewardWall(const InputMessagePtr& msg)
{
    const uint8_t shrine = msg->getU8(); // bonus shrine (1) or instant bonus (0)
    const uint32_t nextRewardTime = msg->getU32(); // next reward time
    const uint8_t dayStreakDay = msg->getU8(); // day streak day
    const uint8_t wasDailyRewardTaken = msg->getU8(); // taken (player already took reward?)

    // [MURAL] a janela abriu sozinha durante a caçada. Duas causas possiveis:
    // um 0xE2 legitimo (e o modulo Lua abre a janela sem olhar 'shrine'), ou um
    // 0xE2 falso vindo do lixo deixado pelos pacotes de prey (0xE6/0xE8/0xE9),
    // que quebram sempre no deslocamento 45 e largam ~140 bytes por ler.
    // Valores absurdos aqui apontam para a segunda.
    g_logger.error(stdext::format("[MURAL] shrine=%d proxima=%u streak=%d pegou=%d sobrou=%d",
        (int)shrine, (unsigned)nextRewardTime, (int)dayStreakDay,
        (int)wasDailyRewardTaken, msg->getUnreadSize()));

    std::string message;
    if (wasDailyRewardTaken) {
        message = msg->getString();
    }

    // [MURAL-TXT] O DESEMPATE. O sentido de wasDailyRewardTaken ja foi invertido
    // uma vez neste fork com base numa amostra ruim, e ha dois comentarios
    // contraditorios sobre ele em mods/game_dailyreward. A string que o servidor
    // manda JUNTO decide sem ambiguidade e sem chute:
    //   "...already collected/claimed..."  -> pegou=1 significa JA COLETOU
    //   "Are you sure you want to pick..." -> pegou=1 significa HA PREMIO
    // (uma amostra antiga trazia a segunda, mas veio de um 0xE2 de procedencia
    // duvidosa; por isso registro sempre, em abertura legitima.)
    g_logger.error(stdext::format("[MURAL-TXT] pegou=%d mensagem='%s'",
        (int)wasDailyRewardTaken, message.c_str()));

    // [ANGULO-C] RubinOT (FUN_140544490): no lugar do u32 fixo vem um u8
    // SELETOR e o campo depende dele -- 1 => u16, 2 => u32, qualquer outro =>
    // nada. Depois disso sim os dois u16. Com o u32 fixo o client fechava 1 byte
    // ANTES do fim e lia o ultimo byte como "opcode 0x00" (extended opcode lua),
    // que faz getString() e estoura: no log,
    // "parse exception: opcode=0x00 prev=0xe2 unread=0", trace e2@37 -> 00@97.
    // Bytes da amostra: 01 | 00000000 | 00 | 01 | 2a00 "Are you sure you want to
    // pick this reward?" | 02 | d0 33 73 6a | 00 00 | 07 00 => 60 bytes de payload,
    // exatamente o tamanho da mensagem.
    //
    // MAPEAMENTO PRA UI (INCERTO -- baseado so nessa unica amostra, precisa
    // confirmar visualmente): o valor do seletor bate com timestamp Unix de
    // 2026 (0x6a7333d0 = 1785908688) -- interpretado aqui como "serverSave".
    // O u16 final (7 na amostra) e um numero pequeno plausivel de token, vira
    // "jokerToken". "dayStreakDay" vira currentIndex (indice do streak).
    // "dailyState" nao tem campo proprio no parser nativo -- reaproveitei
    // wasDailyRewardTaken. Se a janela mostrar numero errado de joker ou de
    // streak, e aqui que corrigir primeiro.
    uint32_t serverSave = 0;
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        const int sel = msg->getU8();
        if (sel == 1) serverSave = msg->getU16();
        else if (sel == 2) serverSave = msg->getU32();
    } else {
        serverSave = msg->getU32(); // time left to pickup reward without loosing streak
    }
    const uint16_t dayStreakLevel = msg->getU16(); // day streak level

    // O SEGUNDO u16 NAO E INCONDICIONAL. Duas amostras reais:
    //
    //   A (60B, ja documentada acima): shrine=01 taken=01 <string> sel=02 <u32>
    //      | 00 00 | 07 00        -> DOIS u16 no fim
    //   B (10B, capturada em 10/08): shrine=00 taken=00 (sem string) sel=00
    //      | 08 00                -> UM u16 no fim
    //
    // Com o modelo fixo de dois u16 o parser estourava na amostra B:
    // "parse exception: opcode=0xe2 prev=0xee unread=0: InputMessage eof
    // reached" -- e a excecao DRENA o resto da mensagem, levando junto tudo que
    // vinha depois.
    //
    // Duas regras explicam as duas amostras igualmente bem: "so quando
    // taken==1" e "so quando sel!=0" -- nas duas capturas taken e sel variam
    // JUNTOS (A: 1/2, B: 0/0), entao o fechamento nao discrimina. Em vez de
    // escolher uma no chute, leio o campo apenas se ele existir de fato.
    //
    // Limite conhecido: se um dia chegar um 0xE2 no MEIO de uma mensagem e sem
    // esse u16, este teste consumiria 2 bytes do proximo opcode. Nas duas
    // amostras o 0xE2 fecha exatamente no fim da mensagem, entao o caso nao
    // aparece hoje -- mas e o ponto a revisar se surgir desalinhamento depois
    // de um 0xE2.
    const uint16_t jokerToken = (msg->getUnreadSize() >= 2) ? msg->getU16() : 0;

    // 'shrine' e 'wasDailyRewardTaken' sao booleanos: so 0 ou 1 sao possiveis
    // num pacote legitimo. Medido na caçada, com a janela abrindo sozinha:
    // "[MURAL] shrine=125 proxima=43015 streak=0 pegou=194 sobrou=139" — valores
    // impossiveis, ou seja um 0xE2 lido de dentro de lixo. Abrir a janela nesse
    // caso ainda TRAVA A ENTRADA do jogador (setInputLockWidget no modulo Lua),
    // no meio da caçada. O pacote ja foi consumido igual, so nao avisamos o Lua.
    // [MURAL] sobraram 5 bytes no pacote legitimo -- ha campos no fim que o
    // parser nao le, e a janela monta os premios diarios em branco. Despeja o
    // que sobrou para modelar o que falta.
    if (msg->getUnreadSize() > 0) {
        static int s_sobra = 0;
        if (s_sobra < 6) {
            s_sobra++;
            std::string hx;
            const std::string buf = msg->getBuffer();
            int cur = (int)buf.size() - (int)msg->getUnreadSize();
            for (int i = cur; i < (int)buf.size() && i < cur + 64; i++)
                hx += stdext::format("%02x ", (int)(uint8)buf[i]);
            g_logger.error(stdext::format("[MURAL] sobraram %d bytes: %s",
                msg->getUnreadSize(), hx.c_str()));
        }
    }

    if (shrine > 1 || wasDailyRewardTaken > 1) {
        g_logger.error(stdext::format("[MURAL] pacote invalido ignorado (shrine=%d pegou=%d)",
            (int)shrine, (int)wasDailyRewardTaken));
        return;
    }

    g_lua.callGlobalField("g_game", "onOpenRewardWall", (bool)shrine, nextRewardTime,
                          (int)dayStreakDay, message, (int)wasDailyRewardTaken,
                          (int)jokerToken, serverSave, (int)dayStreakLevel);
}

void ProtocolGame::parseDailyReward(const InputMessagePtr& msg)
{
    // [E4] o mural mostra os premios em branco. O 0xE2 (a janela) chega e le
    // certo, mas as IMAGENS vem daqui. Nao ha um so registro de 0xE4 no log, e
    // trace so aparece em mensagem que teve opcode orfao -- entao ausencia la
    // nao prova ausencia. Esta sonda responde se ele chega mesmo.
    {
        static int s_e4 = 0;
        if (s_e4 < 8) {
            s_e4++;
            std::string hx;
            const std::string buf = msg->getBuffer();
            int cur = (int)buf.size() - (int)msg->getUnreadSize();
            for (int i = cur; i < (int)buf.size() && i < cur + 96; i++)
                hx += stdext::format("%02x ", (int)(uint8)buf[i]);
            g_logger.error(stdext::format("[E4] #%d, %d bytes por ler, inicio: %s",
                s_e4, msg->getUnreadSize(), hx.c_str()));
        }
    }

    // [ANGULO-C] RubinOT 0xE4 -> FUN_140544a80 (tabela de salto 0x140514c24,
    //   indice 0xE4-9). NAO e loja nem market: e o "daily reward basic", a
    //   DEFINICAO do mural de recompensa diaria. O handler oficial termina em
    //     call FUN_14058eea0(..., "g_game", "onDailyReward", vecFree, vecPrem, mapBonus)
    //   em 0x1405457d4 -- as duas strings sao montadas inline a partir de
    //   .rdata 0x1428fb6c0 ("g_game") e 0x142907d90 ("onDailyReward").
    //   Os u32 de 1000 que pareciam "preco" sao o campo weight/amount do item
    //   (exercise weapons), nao ha preco nenhum aqui.
    //
    //   Layout (item id e u32 neste fork; string = u16 len + bytes):
    //     u8 days
    //     days x { bloco FREE ; bloco PREMIUM }        <- dois blocos por dia
    //       bloco: u8 type
    //         type == 1: u8 itemsToSelect, u8 n,
    //                    n x { u32 itemId, string name, u32 weight }
    //         type == 2: u8 n,
    //                    n x { u8 kind
    //                          kind == 1 -> u32 itemId, string name, u8 count
    //                          kind == 2 -> u8  value   (prey wildcards)
    //                          kind == 3 -> u16 value   (xp boost, em minutos)
    //                          outro    -> nada }
    //         outro: nada
    //     u8 nBonus ; nBonus x { string name, u8 bonusId }
    //     u8 maxBonuses
    //
    //   Fechamento por bytes em 22 capturas decifradas independentes
    //   (sess/**/msg_0003.bin, msg_0005/0006 e recovered_msgs/*, dos dois
    //   servidores: 109.61.94.18 e 1.2.3.19): corpo = 1208 bytes apos o opcode,
    //   days=7, blocos free e premium identicos por dia, 6 bonus
    //   ("Hit Point Regeneration" .. "Soul Point Regeneration"), maxBonuses=0,
    //   e o byte imediatamente seguinte e 0xCD -- opcode valido na tabela de
    //   salto (FUN_140549210), que abre com u16 count=300 e registros
    //   u32 itemId + u64. Com o handler antigo (so 1 u8) o client lia o 0x02 do
    //   "type" como opcode e drenava o resto da mensagem
    //   ("[unhandled-opcode] 0x02 prev=0xe4 unread=52804").
    //   Obs: o ramo type==2/kind==1 (u32+string+u8) nao aparece nas capturas,
    //   veio so da decompilacao.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        // {itemId, name, weight/count}
        typedef std::tuple<int, std::string, int> DailyRewardItem;
        // {kind, value} -- kind 2 = prey wildcards, kind 3 = xp boost (min)
        typedef std::tuple<int, int> DailyRewardBonusItem;
        // {day, isPremium, type, itemsToSelect, items, bonusItems}
        typedef std::tuple<int, bool, int, int,
                           std::vector<DailyRewardItem>,
                           std::vector<DailyRewardBonusItem>> DailyRewardBundle;

        std::vector<DailyRewardBundle> bundles;
        const int days = msg->getU8();
        for (int day = 1; day <= days; ++day) {
            for (int bundle = 0; bundle < 2; ++bundle) { // 0 = free, 1 = premium
                std::vector<DailyRewardItem> items;
                std::vector<DailyRewardBonusItem> bonusItems;
                int itemsToSelect = 0;

                const int type = msg->getU8();
                if (type == 1) {
                    itemsToSelect = msg->getU8();
                    const int size = msg->getU8();
                    for (int i = 0; i < size; ++i) {
                        const int itemId = msg->getU32();
                        const std::string name = msg->getString();
                        const int weight = msg->getU32();
                        items.push_back(DailyRewardItem(itemId, name, weight));
                    }
                } else if (type == 2) {
                    const int size = msg->getU8();
                    for (int i = 0; i < size; ++i) {
                        const int kind = msg->getU8();
                        if (kind == 1) { // item com quantidade fixa
                            const int itemId = msg->getU32();
                            const std::string name = msg->getString();
                            const int count = msg->getU8();
                            items.push_back(DailyRewardItem(itemId, name, count));
                        } else if (kind == 2) { // prey wildcards
                            bonusItems.push_back(DailyRewardBonusItem(kind, msg->getU8()));
                        } else if (kind == 3) { // xp boost (minutos)
                            bonusItems.push_back(DailyRewardBonusItem(kind, msg->getU16()));
                        }
                        // qualquer outro kind nao consome nada (igual ao oficial)
                    }
                }
                // type != 1 && type != 2 -> bloco vazio, nada a ler

                bundles.push_back(DailyRewardBundle(day, bundle == 1, type,
                                                    itemsToSelect, items, bonusItems));
            }
        }

        std::vector<std::tuple<std::string, int>> bonuses;
        const int bonusCount = msg->getU8();
        for (int i = 0; i < bonusCount; ++i) {
            const std::string name = msg->getString();
            const int bonusId = msg->getU8();
            bonuses.push_back(std::tuple<std::string, int>(name, bonusId));
        }

        const int maxBonuses = msg->getU8();

        g_lua.callGlobalField("g_game", "onDailyReward", bundles, bonuses, maxBonuses);
        return;
    }

    uint8_t count = msg->getU8(); // state

    // TODO: implement daily reward usage
}

void ProtocolGame::parseDailyRewardHistory(const InputMessagePtr& msg)
{
    uint8_t historyCount = msg->getU8(); // history count

    // {timestamp, isPremium, description, daystreak} -- vira tabela 1-based
    // {[1]=timestamp,[2]=isPremium,[3]=description,[4]=daystreak} do lado Lua
    // (push_luavalue de std::tuple, ver luavaluecasts.h). E exatamente o
    // formato que mods/game_dailyreward/dailyreward.lua ja espera em
    // onDailyRewardHistory (info[1]=data, info[3]=descricao, info[4]=streak).
    typedef std::tuple<uint32, bool, std::string, uint16> DailyRewardHistoryEntry;
    std::vector<DailyRewardHistoryEntry> history;
    for (int i = 0; i < historyCount; i++) {
        const uint32 timestamp = msg->getU32();
        const bool isPremium = msg->getU8() > 0;
        const std::string description = msg->getString();
        const uint16 daystreak = msg->getU16();
        history.push_back(DailyRewardHistoryEntry(timestamp, isPremium, description, daystreak));
    }

    g_lua.callGlobalField("g_game", "onDailyRewardHistory", history);
}

Imbuement ProtocolGame::getImbuementInfo(const InputMessagePtr& msg)
{
    Imbuement i;
    i.id = msg->getU32();
    i.name = msg->getString();
    i.description = msg->getString();
    i.group = msg->getString();
    i.imageId = msg->getU16();
    i.duration = msg->getU32();
    i.premiumOnly = msg->getU8() > 0;
    int size = msg->getU8();
    for (int j = 0; j < size; ++j) {
        int id = msg->getU16();
        std::string description = msg->getString();
        int count = msg->getU16();
        i.sources.push_back(std::make_pair(Item::create(id, count), description));
    }
    i.cost = msg->getU32();
    i.successRate = msg->getU8();
    i.protectionCost = msg->getU32();
    return i;
}

void ProtocolGame::parseLootContainers(const InputMessagePtr& msg)
{
    msg->getU8(); // quickLootFallbackToMainContainer ? 1 : 0
    int containers = msg->getU8();
    // RubinOT (FUN_14055d420 do client oficial, build de maio): cada entrada e
    // u8 + u32 + u32 (9 bytes), nao u8 + u16 (3 bytes). Com 3 bytes o parser
    // consumia so um terco do registro e o resto virava opcodes de lixo.
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);
    for (int i = 0; i < containers; ++i) {
        msg->getU8(); // id?
        if (rubinot) {
            msg->getU32();
            msg->getU32();
        } else {
            msg->getU16();
        }
    }
}

void ProtocolGame::parseSupplyStash(const InputMessagePtr& msg)
{
    int size = msg->getU16();
    for (int i = 0; i < size; ++i) {
        msg->getU16(); // item id
        msg->getU32(); // unknown
    }
    msg->getU16(); // available slots?
}

void ProtocolGame::parseSpecialContainer(const InputMessagePtr& msg)
{
    msg->getU8();
    if (g_game.getProtocolVersion() >= 1220) {
        msg->getU8();
    }
}

void ProtocolGame::parseDepotState(const InputMessagePtr& msg)
{
    msg->getU8(); // unknown, true/false
    if (g_game.getProtocolVersion() >= 1230) {
        msg->getU8(); // unknown
    }
}

void ProtocolGame::parseTournamentLeaderboard(const InputMessagePtr& msg)
{
    msg->getU8();
    msg->getU8();
}

void ProtocolGame::parseKillTracker(const InputMessagePtr& msg)
{
    msg->getString();
    msg->getU16();
    msg->getU8();
    msg->getU8();
    msg->getU8();
    msg->getU8();
    msg->getU8();
    int corpseSize = msg->getU8(); // corpse size
    for (int i = 0; i < corpseSize; i++) {
        getItem(msg); // corpse item    
    }
}

void ProtocolGame::parseSupplyTracker(const InputMessagePtr& msg)
{
    // RubinOT (1520): o registro e um u32 com o id do item consumido -- o fork
    // alargou o thing id para 32 bits aqui tambem. O handler generico lia u16 e
    // DEIXAVA 2 BYTES para tras; o parser lia esse lixo como opcode e drenava o
    // resto da mensagem. Como o 0xCE dispara quando o jogador gasta suprimento
    // (comida, potion, runa, municao) em pleno combate, o que vinha atras na
    // mesma mensagem -- inclusive a remocao da criatura morta -- se perdia.
    // Era a causa do "as vezes o monstro morre e continua de pe": so quebrava
    // quando o consumo caia junto com a morte.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        msg->getU32();
        return;
    }
    msg->getU16();
}

void ProtocolGame::parseItemClassesRubinot(const InputMessagePtr& msg)
{
    // Espelha FUN_140523f70 do client oficial (forge / classificacao de itens,
    // "onForgeInit"). Os gates de versao do binario -- cores >= 1312, as duas
    // tabelas de convergence >= 1330, maxDust em u16 a partir de 1312 -- todos
    // entram com 1520, por isso nada aqui e condicional.
    //
    // [ITEMCLASS-HEX] diagnostico 16/10: no login este handler termina 4 bytes
    // ALEM do fim real (o registro 0xEE seguinte comeca 4 bytes antes de onde o
    // parser para; sobram ~3,5KB que viram "opcode 0x00" e a excecao descarta).
    // Despeja o payload + 24 bytes seguintes para fechar o layout byte a byte.
    {
        static int s_ic = 0;
        if (++s_ic <= 3) {
            const std::string ib = msg->getBuffer();
            const int ioff = (int)ib.size() - (int)msg->getUnreadSize();
            std::string ihx;
            for (int i = ioff; i < (int)ib.size() && i < ioff + 640; ++i)
                ihx += stdext::format("%02x", (int)(uint8)ib[i]);
            g_logger.error(stdext::format("[ITEMCLASS-HEX] #%d off=%d unread=%d hex:%s",
                s_ic, ioff, (int)msg->getUnreadSize(), ihx.c_str()));
        }
    }
    const int classCount = msg->getU8();
    for (int i = 0; i < classCount; ++i) {
        msg->getU8();                       // class id
        const int tierCount = msg->getU8();
        for (int j = 0; j < tierCount; ++j) {
            msg->getU8();                   // tier id
            msg->getU64();                  // preco de upgrade
        }
    }

    const int gradeCount = msg->getU8();    // tier -> exalted cores
    for (int i = 0; i < gradeCount; ++i) {
        msg->getU8();
        msg->getU8();
    }

    for (int t = 0; t < 2; ++t) {           // convergence fusion, convergence transfer
        const int n = msg->getU8();
        for (int i = 0; i < n; ++i) {
            msg->getU8();                   // tier
            msg->getU64();                  // preco
        }
    }

    // Cauda: o servidor do RubinOT manda UM unico byte aqui (BR=0x00, EU=0x03
    // nas 7 capturas de 04/12/2026), nao os 15 bytes "dust" do client oficial
    // (percent/sliver/core/max dust/custos/chances). Com o modelo antigo o
    // parser lia 14 bytes DO PROXIMO registro (os 0xEE de saldo, 0x61, 0x60, 0xB9,
    // VIP, Cyclopedia...), caia num opcode de lixo e o default drenava o resto
    // do login: sumiam lista de VIP, gold/bank, mensagens de boas-vindas e tudo o
    // que vinha atras (~1,3KB no BR, ~5,4KB na EU) desde outubro.
    // Validado byte a byte (tail_emu.py): com 1 byte a cauda fecha com sobra=0.
    msg->getU8();
    {
        static int s_icf = 0;
        if (++s_icf <= 3)
            g_logger.error(stdext::format("[ITEMCLASS-FIM] #%d classes=%d lido ate sobra=%d",
                s_icf, classCount, (int)msg->getUnreadSize()));
    }
}

void ProtocolGame::parseImpactTracker(const InputMessagePtr& msg)
{
    const int trackerType = msg->getU8();
    msg->getU32();

    // RubinOT: o registro tem mais dois campos -- um u8 e o NOME de quem causou
    // o dano. Sem eles o parser parava 6 bytes depois do opcode, lia o u8
    // seguinte como opcode (0x02, que nao existe) e o default drenava o resto da
    // mensagem. Como o 0xCC dispara a cada golpe, isso derrubava justamente os
    // pacotes de combate que vinham logo atras -- inclusive a remocao da
    // criatura, e por isso os monstros nao caiam mortos na hora.
    //
    // Medido no dump da excecao, duas amostras identicas em estrutura:
    //   cc | u8 | u32 | 02 | 13 00 "Muglex Clan Footman" | b4 (TextMessage)...
    // O 0xB4 logo em seguida ("You lose 5 hitpoints due to an attack by a
    // muglex clan footman.") confirma onde o registro termina.
    // CORRECAO: os dois campos extras sao CONDICIONAIS. As duas amostras que eu
    // tinha eram as duas de dano RECEBIDO; quando e o jogador que causa o dano o
    // registro e mais curto. Lendo sempre, o parser passava do fim nesses casos
    // -- e como o 0xCC vem antes dos pacotes de combate, os hits que o jogador
    // dava e a morte do monstro sumiam.
    //
    // Sem conhecer os valores de tipo, decidimos pelo formato: os extras so sao
    // consumidos se o que vem a seguir REALMENTE for [u8][u16 len][len bytes] e
    // couber no que resta da mensagem. Assim os dois formatos funcionam e nunca
    // se le alem do fim. O tipo vai para o log para permitir tornar isto
    // determinístico depois.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        // O u8 extra existe SEMPRE; so a string com o nome da fonte e condicional.
        // Medido nos dois casos:
        //   dano causado :  cc | 01 | 0a 00 00 00 | 02 | b4 (TextMessage)
        //   dano recebido:  cc | ?? | ........ | 02 | 13 00 "Muglex Clan Footman"
        // A versao anterior pulava o u8 junto com a string quando decidia que
        // nao havia fonte -- sobrava 1 byte e o parser desandava justamente nos
        // hits que o jogador dava.
        //
        // NOTA 2026-08-16: cheguei a condicionar este u8 ao tipo 0, lendo o
        // 0xb4 seguinte como opcode de TextMessage. Estava ERRADO: o caso de
        // dano do parseTextMessage le DOIS pares valor/cor, e o dado real so
        // tem um -- ele comeria o tamanho da string. O 0xb4 e mesmo campo
        // deste registro. O desalinhamento vinha do 0x19, corrigido pelo
        // Emerson em 92a2434 (Position | u32 | u8 | string).
        // [CC-TIPO] O TIPO decide, sem adivinhar bytes. Espelha exatamente o
        // handler lua de modules/game_protocol/protocol.lua:612-621, que ja
        // estava certo:  type > 0 -> u8;  type > 1 -> string.
        //
        // O que estava aqui era pior que o estouro: um dreno heuristico que
        // varria os proximos bytes procurando [u16 len][ASCII] e consumia se
        // achasse -- ou seja, podia engolir EM SILENCIO a string do 0xB4 que vem
        // colado, desalinhando sem excecao nenhuma para avisar.
        //
        // E o getU8 incondicional acima estava errado no type 0 (cura): comia o
        // 0xB4 seguinte, o parser lia o modo 0x19 como opcode e estourava.
        // A NOTA de 16/08 que defendia o getU8 incondicional estava factualmente
        // errada -- ela dizia que o ramo de dano do parseTextMessage le DOIS
        // pares valor/cor, mas o modo no fio e MessageHeal, cujo ramo le UM par
        // (Position + u32 + u8 + string). Os dois pares sao de outro ramo.
        if (trackerType > 0) {
            msg->getU8();
            if (trackerType > 1)
                msg->getString();   // nome da fonte do dano
        }
        static int s_imp = 0;
        if (s_imp < 60) {
            s_imp++;
            g_logger.info(stdext::format("[IMP] tipo=%d resto=%d",
                trackerType, (int)msg->getUnreadSize()));
        }
    }
}

// [PRECO-DP] 04/12/2026 -- fechamento DETERMINISTICO de um bloco 0xCD do RubinOT.
//
// Fato medido (capturas do proxy, 2 sessoes, byte-a-byte): desde 03/12 o servidor
// manda a tabela de precos INTEIRA no pacote de login, em 13 blocos 0xCD
// encadeados: 12 x [cd 2c 01] (300 registros) + [cd 20 01] (288 registros) =
// 3888 itens, terminando num 0x82 (world light). Cada registro e
// [u32 id][u8 tier OPCIONAL][u64 preco] (12 ou 13 bytes) e a presenca do tier
// NAO esta no fio. Um item com tier aparece uma vez por tier (mesmo id repetido,
// tier 0,1,2...), e a ordem dos ids NAO e estritamente crescente.
//
// O fecho antigo (palpite do .dat + olhada de 1 registro no proximo id) falhou:
// os ids deste bloco sao PEQUENOS (133..~5000), e ler um registro com tier como
// se nao tivesse devolve o proximo id deslocado 8 bits (id<<8), que continua
// "crescente e < 1.000.000" para qualquer id < 3906 -- a checagem passava e o
// parse andava 29 bytes errado SO NO PRIMEIRO BLOCO. Resultado: o resto do
// pacote de login (~89 KB: containers, bestiario...) virava lixo.
//
// Aqui o tipo de cada registro sai de uma PD sobre o bloco inteiro: o estado e
// (registros lidos, quantos tinham tier) e a posicao e 12*i + tiers. Um caminho
// e valido se todo id esta em [100, 262143] (ou 0), todo preco tem os 16 bits
// altos zerados, todo byte de tier <= 63, e o byte seguinte ao ultimo registro e
// o fim da mensagem, um novo 0xCD com count plausivel ou qualquer opcode != 0.
// Entre os caminhos validos vence o de MENOR custo:
//   +64 por id com o byte baixo zero (um registro lido FORA DE FASE devolve
//       sempre id<<8, ou seja, byte baixo 0; ids reais multiplos de 256 sao ~0,4%),
//   +1  por discordar do palpite do .dat (so desempata).
// Nas 2 capturas (13 blocos cada) o fim do bloco e UNICO e o caminho vencedor
// do bloco ambiguo (ids 133,139,236..268...) e o correto, conferido a olho.
static bool resolveItemsPriceBlock(const uint8_t* raw, const int resta, const int count,
                                   const std::function<bool(uint32)>& palpiteTier,
                                   std::vector<uint8_t>& comTier, int& fimOff)
{
    if (count <= 0 || count > 1200) return false;
    const int N = count;
    const int W = N + 1;
    const int INF = 0x3fffffff;
    const uint32 ID_MIN = 100, ID_MAX = 262143;
    const int TIER_MAX = 63;

    const auto rd32 = [&](int o) -> uint32 {
        return (uint32)raw[o] | ((uint32)raw[o + 1] << 8) | ((uint32)raw[o + 2] << 16) | ((uint32)raw[o + 3] << 24);
    };
    const auto rd64 = [&](int o) -> uint64 {
        return (uint64)rd32(o) | ((uint64)rd32(o + 4) << 32);
    };

    std::vector<int> custo((size_t)(N + 1) * W, INF);
    std::vector<uint8_t> via((size_t)(N + 1) * W, 0);   // como chegou: 0 sem tier, 1 com tier
    custo[0] = 0;

    for (int i = 0; i < N; ++i) {
        for (int d = 0; d <= i; ++d) {
            const int c0 = custo[(size_t)i * W + d];
            if (c0 >= INF) continue;
            const int off = 12 * i + d;
            if (off + 12 > resta) continue;
            const uint32 id = rd32(off);
            if (id != 0 && (id < ID_MIN || id > ID_MAX)) continue;
            const int susp = ((id & 0xFF) == 0) ? 64 : 0;
            const bool pal = palpiteTier(id);

            // registro de 12 bytes: sem tier
            if ((rd64(off + 4) >> 48) == 0) {
                const int c = c0 + susp + (pal ? 1 : 0);
                const size_t k = (size_t)(i + 1) * W + d;
                if (c < custo[k]) { custo[k] = c; via[k] = 0; }
            }
            // registro de 13 bytes: com tier
            if (off + 13 <= resta && raw[off + 4] <= TIER_MAX && (rd64(off + 5) >> 48) == 0) {
                const int c = c0 + susp + (pal ? 0 : 1);
                const size_t k = (size_t)(i + 1) * W + d + 1;
                if (c < custo[k]) { custo[k] = c; via[k] = 1; }
            }
        }
    }

    int melhor = INF, melhorD = -1;
    for (int d = 0; d <= N; ++d) {
        const int c = custo[(size_t)N * W + d];
        if (c >= INF) continue;
        const int off = 12 * N + d;
        int extra;
        if (off == resta) {
            extra = 0;                                   // a mensagem acaba aqui
        } else if (off < resta) {
            const uint8_t nb = raw[off];
            if (nb == 0x00) continue;                    // 0x00 nao abre opcode nenhum
            if (nb == 0xCD) {                            // proximo bloco encadeado
                if (off + 3 > resta) continue;
                const int nc = raw[off + 1] | (raw[off + 2] << 8);
                if (nc < 1 || nc > 1200) continue;
                extra = 0;
            } else {
                extra = 4;                               // outro opcode qualquer
            }
        } else {
            continue;
        }
        if (c + extra < melhor) { melhor = c + extra; melhorD = d; }
    }
    if (melhorD < 0) return false;

    comTier.assign((size_t)N, 0);
    int d = melhorD;
    for (int i = N; i > 0; --i) {
        const uint8_t v = via[(size_t)i * W + d];
        comTier[(size_t)i - 1] = v;
        if (v) --d;
    }
    fimOff = 12 * N + melhorD;
    return true;
}

void ProtocolGame::parseItemsPrices(const InputMessagePtr& msg)
{
    uint16_t count = msg->getU16();

    // ---- RubinOT / Cellenium 1520 -------------------------------------------
    // Registro = [u32 itemId][u8 tier -- SO se o item for "classified"][u64 price].
    // O byte de tier NAO e auto-descritivo: o client oficial consulta o
    // ThingType e le esse byte apenas quando o item tem o atributo 46 (0x2e).
    // Desmontado de rubinot_dx.exe FUN_140549210: canRead(4) id; hasAttr(0x2e) ?
    // canRead(1) tier; getU64 price.
    //
    // Fechamento deterministico: com o conjunto de itens com atributo 46 tirado
    // de rubinot-assets/Rubinot.dat, os dois blocos 0xCD encadeados fecham em
    // 3773 e 6268 nas duas capturas, com ids ascendentes 48483..65908, pousando
    // num 0x82 seguido de VIP groups legitimo.
    //
    // O handler antigo (u16 id + u32 price) parava em 1803 bytes, no meio da
    // tabela -- e como o 0xCD e o PRIMEIRO opcode da mensagem de login (~52 KB),
    // todo o resto virava lixo.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        // [PRECO] O u64 era lido e DESCARTADO -- e e a unica fonte de preco que
        // chega ao client (o 0x76 da inspecao nao traz preco nenhum). Guardar
        // alimenta o "Average Market Price" da Cyclopedia. O calculo do byte de
        // tier acima NAO muda: o alinhamento dos ~52 KB da mensagem de login
        // depende dele.
        // 04/09/2026 -- O .dat virou PALPITE, nao verdade.
        //
        // Um registro e [u32 id][u8 tier OPCIONAL][u64 preco]: 12 ou 13 bytes, e
        // qual dos dois NAO esta no fio. Consultar o .dat (atributo 46) funciona
        // enquanto o nosso .dat concorda com o do servidor -- e um unico item em
        // desacordo desloca TODO o resto da mensagem. Medido em producao: depois
        // de "[PRECO] 0xCD guardou 300 precos (bloco 20)" vinha
        // "parse exception: opcode=0x00 prev=0xcd unread=4264", a conexao caia, o
        // reconnect pedia token e o jogador via a caixa de 2FA. A validacao
        // original so cobria os DOIS blocos do login; o 0xCD tambem chega durante
        // o jogo, e e la que o desacordo aparecia.
        //
        // Agora os DADOS confirmam o palpite. Um registro fecha bem quando:
        //   (a) o proximo id e MAIOR que o atual -- o servidor manda em ordem
        //       crescente, e essa e a checagem forte;
        //   (b) o preco nao e lixo (bits altos zerados).
        // Se o ramo palpitado nao fecha e o outro fecha, usa o outro. Quando os
        // dois fecham, mantem o palpite do .dat -- na duvida, nao inventa.
        static int s_precoLog = 0;
        const int pos0 = msg->getReadPos();
        const int resta0 = (int)msg->getUnreadSize();
        const auto restaEm = [&](int pos) { return resta0 - (pos - pos0); };

        // [PRECO-DP] 04/12/2026 -- caminho principal: PD sobre o bloco inteiro
        // (ver resolveItemsPriceBlock). O palpite do .dat vira so desempate.
        // Se a PD nao achar fecho valido, cai no fecho guloso antigo logo abaixo.
        {
            const auto palpiteTier = [&](uint32 id) -> bool {
                if (!g_things.isValidDatId(id, ThingCategoryItem)) return false;
                const ThingTypePtr& tt = g_things.getThingType(id, ThingCategoryItem);
                return tt && tt->hasAttr((ThingAttr)46);
            };
            const std::string bufMsg = msg->getBuffer();
            const uint8_t* raw = (const uint8_t*)bufMsg.data() + ((int)bufMsg.size() - resta0);
            std::vector<uint8_t> flagsTier;
            int fimOff = 0;
            if (resolveItemsPriceBlock(raw, resta0, (int)count, palpiteTier, flagsTier, fimOff)) {
                int guardadosDp = 0, discordaDat = 0;
                for (uint16_t i = 0; i < count; ++i) {
                    const uint32 itemId = msg->getU32();
                    const bool comTierDp = flagsTier[i] != 0;
                    if (comTierDp != palpiteTier(itemId)) discordaDat++;
                    if (comTierDp) msg->getU8();       // tier / upgrade classification
                    const uint64 precoDp = msg->getU64();
                    if (itemId != 0) { g_things.setItemPrice(itemId, precoDp); guardadosDp++; }
                }
                if (++s_precoLog <= 40)
                    g_logger.error(stdext::format("[PRECO] 0xCD PD guardou %d precos (bloco %d, %d discordam do .dat, resto=%d)",
                                                  guardadosDp, s_precoLog, discordaDat, (int)msg->getUnreadSize()));
                return;
            }
            g_logger.error(stdext::format("[PRECO] 0xCD PD NAO achou fecho (count=%d resta=%d) -- usando o fecho guloso antigo",
                                          (int)count, resta0));
        }

        const auto fecha = [&](int ini, bool comTier, bool ultimo, uint32 id) -> bool {
            const int posPreco = ini + 4 + (comTier ? 1 : 0);
            if (restaEm(posPreco) < 8) return false;
            const int salvo = msg->getReadPos();
            msg->setReadPos(posPreco);
            const uint64 preco = msg->getU64();
            bool ok = ((preco >> 48) == 0);
            if (ok && !ultimo) {
                if (restaEm(posPreco + 8) < 4) ok = false;
                else { const uint32 prox = msg->getU32(); ok = (prox > id && prox < 1000000); }
            }
            msg->setReadPos(salvo);
            return ok;
        };

        int guardados = 0, corrigidos = 0;
        for (uint16_t i = 0; i < count; ++i) {
            const int ini = msg->getReadPos();
            if (restaEm(ini) < 12) break;          // a mensagem acabou antes do count
            const uint32 itemId = msg->getU32();

            bool comTier = false;
            if (g_things.isValidDatId(itemId, ThingCategoryItem)) {
                const ThingTypePtr& tt = g_things.getThingType(itemId, ThingCategoryItem);
                comTier = (tt && tt->hasAttr((ThingAttr)46));
            }
            const bool ultimo = (i + 1 == count);
            if (!fecha(ini, comTier, ultimo, itemId) && fecha(ini, !comTier, ultimo, itemId)) {
                comTier = !comTier;
                corrigidos++;
            }

            if (comTier) msg->getU8();             // tier / upgrade classification
            const uint64 preco = msg->getU64();
            if (itemId != 0) { g_things.setItemPrice(itemId, preco); guardados++; }
        }
        if (++s_precoLog <= 20 || corrigidos > 0)
            g_logger.error(stdext::format("[PRECO] 0xCD guardou %d precos (bloco %d, %d corrigidos, resto=%d)",
                                          guardados, s_precoLog, corrigidos, (int)msg->getUnreadSize()));
        return;
    }

    // MIRACLE 7.4 opcode 0xcd (FUN_005906e0): each entry is u16 itemId + u8,
    // NOT the modern u16 + u32 market-price layout. Reading u32 over-read
    // ~3 bytes per entry (~650 bytes total) and desynced the login message.
    if (g_game.getFeature(Otc::GameMiracleLoginLayout)) {
        for (uint16_t i = 0; i < count; ++i) {
            msg->getU16(); // itemId
            msg->getU8();  // flag/tier
        }
        return;
    }
    for (uint16_t i = 0; i < count; ++i) {
        /*uint16_t itemId = */msg->getU16();
        /*uint32_t price = */msg->getU32();
    }
}

void ProtocolGame::parseLootTracker(const InputMessagePtr& msg)
{
    // RubinOT (1520): u32 itemId + 3 bytes + string com o nome do item.
    // Fechamento em duas amostras do log, ambas terminando no 0x85 (que neste
    // fork tem 3 bytes de payload), byte a byte:
    //   cf | f9 0d 00 00 | 02 00 00 | 04 00 "meat"             -> 85 02 e2 0a
    //   cf | 37 28 00 00 | 01 00 00 | 0f 00 "winter wolf fur"  -> 85 02 e2 0a
    // Os ids 3577 e 10295 sao exatamente os da mensagem "Loot of a winter wolf".
    // O handler generico lia string + item completo + lista de pares de string,
    // estourava o fim da mensagem e drenava o resto.
    // Os 3 bytes do meio sao 02/01 seguidos de 00 00 nas duas amostras; nao
    // consegui separar se e u8+u16 ou 3x u8 -- para o parse da no mesmo, e por
    // isso nao dou nome a eles.
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        msg->getU32();      // item id
        msg->skipBytes(3);
        msg->getString();   // nome do item
        return;
    }

    msg->getU8();
    if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1220) {
        msg->getU8();
    }
    msg->getU8();
    msg->getString();
    getItem(msg);
    msg->getU8();

    uint8_t count = msg->getU8();
    for (uint8_t i = 0; i < count; ++i) {
        msg->getString();
        msg->getString();
    }
}

void ProtocolGame::parseItemDetail(const InputMessagePtr& msg)
{
    // [INSPECT] 0x76 = inspecao de item (aba Items da Cyclopedia).
    //
    // O corpo antigo era um ESBOCO (getItem + getString): lia bytes errados e
    // NAO emitia sinal nenhum, entao "Basic Item Details" ficava sempre vazio e
    // sobrava um byte solto no lote ("[unhandled-opcode] 0x01 prev=0x76").
    //
    // Por que corrigir o lua nao adiantava: o handler de
    // modules/game_protocol/protocol.lua NUNCA e registrado neste servidor --
    // registerProtocol() sai na primeira linha quando GameTibia12Protocol esta
    // desligada, que e o caso do Cellenium. Quem trata o 0x76 e ESTA funcao.
    //
    // Layout do RubinOT (o mesmo ja validado byte-a-byte no handler lua):
    //   u8 isPlayer | u8 (=1) | u32 (0) | u8 quantidade
    //   por item: [u8 se isPlayer] | string nome | u32 idItem | u16
    //             u8 nImbuements (u16 cada) | u8 nDetalhes (string+string cada)
    if (!g_game.getFeature(Otc::GameRubinotProtocol)) {
        getItem(msg);
        msg->getString(); // item name
        return;
    }

    const uint8 isPlayer = msg->getU8();
    msg->getU8();            // sempre 1 no RubinOT
    msg->getU32();           // sempre 0 nas amostras
    const int quantidade = (int)msg->getU8();

    std::string nome;
    std::vector<std::tuple<std::string, std::string>> detalhes;

    for (int i = 0; i < quantidade; ++i) {
        if (msg->getUnreadSize() < 2)
            break;                       // pacote curto: para sem estourar o lote
        if (isPlayer > 0)
            msg->getU8();
        const std::string n = msg->getString();
        if (msg->getUnreadSize() < 7)
            break;
        msg->getU32();                   // id do item (readAddItem do RubinOT)
        msg->getU16();                   // extra por item
        const int nImb = (int)msg->getU8();
        for (int k = 0; k < nImb && msg->getUnreadSize() >= 2; ++k)
            msg->getU16();
        if (msg->getUnreadSize() < 1)
            break;
        const int nDet = (int)msg->getU8();
        std::vector<std::tuple<std::string, std::string>> d;
        for (int k = 0; k < nDet && msg->getUnreadSize() >= 4; ++k) {
            const std::string dn = msg->getString();
            const std::string dd = msg->getString();
            d.push_back(std::make_tuple(dn, dd));
        }
        if (i == 0) { nome = n; detalhes = d; }
    }

    // Bloco do JOGADOR: so aparece quando isPlayer>0 (inspecionar alguem). Nao
    // alimenta a aba Items, mas TEM de ser consumido, senao sobra byte no lote.
    if (isPlayer > 0 && msg->getUnreadSize() >= 3) {
        msg->getString();                        // nome do jogador
        const uint16 lookType = msg->getU16();
        if (lookType != 0) {
            for (int k = 0; k < 5 && msg->getUnreadSize() >= 1; ++k)
                msg->getU8();                    // cores + addons
        } else if (msg->getUnreadSize() >= 2) {
            msg->getU16();                       // lookTypeEx
        }
        if (msg->getUnreadSize() >= 1) {
            const int n2 = (int)msg->getU8();
            for (int k = 0; k < n2 && msg->getUnreadSize() >= 4; ++k) {
                msg->getString();
                msg->getString();
            }
        }
    }

    static int s_insp = 0;
    if (++s_insp <= 20 || (s_insp % 100) == 0)
        g_logger.error(stdext::format(
            "[INSPECT] #%d 0x76 nome='%s' detalhes=%d isPlayer=%d sobra=%d",
            s_insp, nome.c_str(), (int)detalhes.size(), (int)isPlayer,
            (int)msg->getUnreadSize()));

    g_lua.callGlobalField("g_game", "onInspection",
                          isPlayer > 0 ? 2 : 1, nome, 0, detalhes);
}

void ProtocolGame::parseHunting(const InputMessagePtr& msg)
{

}

void ProtocolGame::parseExtendedOpcode(const InputMessagePtr& msg)
{
    int opcode = msg->getU8();
    std::string buffer;

#ifdef __EMSCRIPTEN__
    {
        int unread = (int)msg->getUnreadSize();
        int peek0 = -1, peek1 = -1, peek2 = -1, peek3 = -1;
        const std::string& buf = msg->getBuffer();
        int off = (int)buf.size() - unread;
        if (unread > 0) peek0 = (int)(uint8_t)buf[off];
        if (unread > 1) peek1 = (int)(uint8_t)buf[off+1];
        if (unread > 2) peek2 = (int)(uint8_t)buf[off+2];
        if (unread > 3) peek3 = (int)(uint8_t)buf[off+3];
        EM_ASM({
            try {
                fetch('/__emac_log__/', {method:'POST',
                    headers:{'Content-Type':'application/json'},
                    body:JSON.stringify({tipo:'ext50',sub:$0,bytes:$1,p0:$2,p1:$3,p2:$4,p3:$5,ts:Date.now()})
                });
            } catch(e){}
        }, opcode, unread, peek0, peek1, peek2, peek3);
    }
#endif

    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        // O u32 do 0x32 NAO e tamanho em bytes: e CONTAGEM DE REGISTROS. O subop
        // 0x0c e o bestiario -- 828 registros de 53 bytes + tabela de nomes --
        // e ocupa a mensagem ate o fim. Lendo 828 *bytes* o parser parava no
        // offset 834, encontrava ali um 0x64 (o valor 100 de uma resistencia
        // dentro de um registro) e despachava parseMapDescription, renderizando
        // bestiario como mapa. Era a origem do "trace=[32@17 64@851 00@48504]".
        // O subop 0x0C e a tabela de racas do bestiario: [u32 count] seguido de
        // count registros de 53 bytes. Sao 43.890 bytes -- 99% de tudo que
        // costumava ser drenado aqui. Layout tirado de FUN_14054bb80 e fechado
        // byte a byte contra as capturas.
        if (opcode == 0x0C) {
            const uint32 races = msg->getU32();
            for (uint32 i = 0; i < races; ++i) {
                msg->getU16();                 // raceId
                if (msg->getU8() != 1) continue;
                msg->getU32();                 // experience
                msg->getU64();                 // health
                msg->getU32(); msg->getU32();
                msg->getU8(); msg->getU32();   // getDouble(): precisao + valor
                const int n = msg->getU8();    // sempre 8
                for (int e = 0; e < n; ++e) { msg->getU8(); msg->getU16(); }
            }
            return;
        }

        // ================= [ANGULO-C] subops do 0x32 decodificados ==============
        // CAUSA RAIZ DO MONSTRO FANTASMA. Todo subop sem case caia no
        // `while(!eof) getU8()` la embaixo, que drena o RESTO DO PACOTE INTEIRO --
        // e o 0x32 subop 0x09 chega EM COMBATE. Numa captura real (client_log,
        // sessao msnq5442) ele drenou 619 bytes; 3 linhas depois no log vinham
        // "no thing at pos" e "0x6D falhou: no creature found to move", porque o
        // 0x6A/0x6C/0x6D da criatura estava dentro do que foi descartado. No
        // mesmo lixo iam as mensagens de loot e de experiencia.
        //
        // Fonte: decompilacao de sub_14073C060 (handler do 0x32; switch do subop).
        // Primitivas confirmadas na propria decompilacao:
        //   getU8  = sub_1406FF4D0   getU16 = sub_140B758A0
        //   getU32 = sub_140B758E0   getString = sub_140B759B0
        //
        // Validacao byte-a-byte do 0x09 (a unica com captura ate agora): payload
        // "01 83 bb7d 5279 05 03 ..." -> a=1 (nao le o u32), sobra o 0x83
        // GameServerMagicEffect cuja posicao decodifica em (32187, 31058, 5) --
        // exatamente onde o Mammoth estava segundo o log. Fechamento perfeito.
        //
        // 0x08/0x0A/0x0B saem da mesma decompilacao e sao leituras unicas sem
        // ramo (nao tem como ler outro tamanho), mas AINDA NAO tem captura que
        // confirme o fechamento -- por isso o log de fechamento abaixo.
        // [EXT14-ENTRADA] CAUSA RAIZ de "bato no monstro e nao vejo dano nem a vida
        // dele cair" (16/10/2026). O 0x32 subop 0x14 com seletor 0x04 e a
        // ATUALIZACAO DE UMA TAREFA (Devastating Fury "Deal N/753.009 damage"), e o
        // servidor a manda colada a CADA golpe do jogador. Caia no dreno generico
        // abaixo, que descarta o resto da mensagem -- e o resto era justamente o
        // que mostra o golpe: 0x8C (vida do monstro), 0xCC+0xB4 (dano causado,
        // "A rotworm loses N hitpoints due to your attack") e o 0x83 do efeito.
        // Layout fechado byte a byte em 3 capturas (cur=38,296,443):
        //   04 | id u16 | ts u32 | nome(u16+str) | descricao(u16+str)
        //      | atual u32 | meta u32 | u32 (=100) | u16 (=0)
        // Mesma estrutura do registro da lista do login (subop 0x14 sem seletor 4),
        // que continua drenando. Guarda: se os tamanhos nao couberem, cai no dreno.
        if (opcode == 0x14 && msg->getUnreadSize() >= 20 && msg->peekU8() == 0x04) {
            const std::string eb = msg->getBuffer();
            const int total = (int)eb.size();
            const int off = total - (int)msg->getUnreadSize();
            auto rd16 = [&](int p) { return (int)((uint8_t)eb[p] | ((uint8_t)eb[p + 1] << 8)); };
            int p = off + 1 + 2 + 4;
            bool ok = p + 2 <= total;
            int n1 = 0, n2 = 0;
            if (ok) { n1 = rd16(p); ok = n1 < 300; p += 2 + n1; }
            if (ok) ok = p + 2 <= total;
            if (ok) { n2 = rd16(p); ok = n2 < 600; p += 2 + n2; }
            if (ok) ok = p + 8 + 6 <= total;
            if (ok) {
                const int cur = (uint8_t)eb[p] | ((uint8_t)eb[p + 1] << 8) |
                                ((uint8_t)eb[p + 2] << 16) | ((uint8_t)eb[p + 3] << 24);
                p += 8 + 6;
                const int nextOp = (p < total) ? (int)(uint8_t)eb[p] : -1;
                static int s_e14 = 0;
                if (++s_e14 <= 40)
                    g_logger.error(stdext::format(
                        "[EXT14-ENTRADA] #%d atual=%d consumido=%dB sobra=%d nextOp=0x%02x",
                        s_e14, cur, p - off, total - p, nextOp));
                msg->skipBytes(p - off);
                return;
            }
        }

        {
            bool handled = true;
            switch (opcode) {
            case 0x08:                       // onCharmActivated
                msg->getU8();
                break;
            case 0x09: {                     // onImbuementActivated
                const int a = msg->getU8();
                if (a > 1)
                    msg->getU32();
                break;
            }
            case 0x0A:                       // onSpecialSkillActivated
                msg->getU8();
                break;
            case 0x0B:                       // onChangeArea
                msg->getU32();
                msg->getU32();
                break;
            // 0x13: u8 (vira bool) + u64. Leitura incondicional, sem ramo.
            case 0x13:
                msg->getU8();
                msg->getU64();
                break;
            // 0x1A: u8 seletor e o payload depende dele. Sub-casos fora de
            // {1..5} NAO leem nada (o `default: return` da decompilacao), igual
            // ao binario -- por isso o default aqui tambem nao le.
            case 0x1A: {
                const int sub = msg->getU8();
                switch (sub) {
                case 1: msg->getU8(); break;      // flag global
                case 2: msg->getString(); break;  // onOpenBanWindow
                case 3: msg->getString(); break;  // onOpenWarningWindow
                case 4: msg->getU8(); break;      // onManageOrangeTalk
                case 5: msg->getString(); break;  // onOpenUrl
                default: break;                   // nao le nada
                }
                break;
            }
            // [EXT2D-PRELUDIO] 04/12/2026 -- CAUSA RAIZ de "o depot nao funciona".
            // Ao abrir o locker (3497..3500) o servidor manda UM pacote com
            //     32 2d | 01 00 00 00 00 00 | 6e <cid> a9 0d 00 00 ... "locker" ...
            // ou seja, um 0x32 subop 0x2D de PAYLOAD FIXO DE 6 BYTES colado na frente
            // do 0x6E (OpenContainer) do locker. Sem case, o subop caia no dreno
            // generico la embaixo, que descarta o RESTO DA MENSAGEM -- aqui os 67
            // bytes do 0x6E -- e a janela do container nunca era criada. No log:
            //   [ext-drain] subop=0x2d n=7 DRENANDO 73B hex:010000000000 6e00a90d...
            // 73 = 6 (payload) + 67 (0x6E: id 3497, "locker", 5 itens 3502, 28750,
            // 12902, 12903, 66155). Primeira ocorrencia 23/11/2026 14:29; mesmas 73 B
            // nos dias 23/29/11 e 03/04/12 (cid 0 ou 1). Em set/out o mesmo subop vinha
            // SOZINHO (6 B: 01 01 00 00 00 00, nada depois) e o dreno era inocuo.
            // O 2o byte varia (00/01), o resto e sempre zero: nao e usado; pular 6
            // fecha nos dois casos. O 0x6E segue como opcode normal.
            case 0x2D: {
                if (msg->getUnreadSize() < 6) { handled = false; break; }
                static int s_e2d = 0;
                if (++s_e2d <= 20) {
                    const std::string eb = msg->getBuffer();
                    const int eoff = (int)eb.size() - (int)msg->getUnreadSize();
                    const int nxt = (eoff + 6 < (int)eb.size()) ? (int)(uint8_t)eb[eoff + 6] : -1;
                    g_logger.error(stdext::format(
                        "[EXT2D-PRELUDIO] #%d pulou 6B (%02x %02x %02x %02x %02x %02x), proximo opcode=0x%02x, sobra=%d",
                        s_e2d, (uint8_t)eb[eoff], (uint8_t)eb[eoff + 1], (uint8_t)eb[eoff + 2],
                        (uint8_t)eb[eoff + 3], (uint8_t)eb[eoff + 4], (uint8_t)eb[eoff + 5],
                        nxt, (int)msg->getUnreadSize() - 6));
                }
                msg->skipBytes(6);
                break;
            }
            // [EXT2A-REGISTRO] 04/12/2026 -- subop 0x2A: u8 tipo + payload. No login
            // do BR e da EU aparece "32 2a 04 <29 bytes>" (30 B no total), colado
            // antes do 0x32 0x02 / 0x6E. Sem case caia no dreno generico e
            // descartava o resto da mensagem (nos logs: "[ext-drain] subop=0x2a" em
            // praticamente todo login). So o tipo 4 tem layout fechado (30 B, 5
            // capturas); outros tipos (ja vimos o 8) continuam no dreno.
            case 0x2A: {
                if (msg->getUnreadSize() < 30 || msg->peekU8() != 4) { handled = false; break; }
                msg->getU8();
                msg->skipBytes(29);
                break;
            }
            // [EXT3A-ENVELOPE] 04/12/2026 -- CAUSA RAIZ de "meus itens do inventario
            // pararam de aparecer" / vida -1/-1 / nivel -1 / containers e deposito
            // mudos. O servidor passou a mandar, DENTRO do pacote de login, logo
            // depois do 8o 0x4B e colado nos 0x78/0x79 do inventario, um 0x32 com
            // subop 0x3A. Sem case ele caia no dreno generico la embaixo, que
            // descarta o RESTO DA MENSAGEM -- 78 a 97 KB: inventario (0x78/0x79),
            // stats (0xA0), skills (0xA1), bencaos (0x9C), containers (0x6E) etc.
            // Medido: [ext-drain] subop=0x3a DRENANDO 97609B, e o subop so existe nos
            // logs de 03 e 04/12 (zero ocorrencias de 21 a 30/11).
            //
            // Layout (17 logins capturados, BR e EU, 3 contas; SEMPRE igual):
            //   3a | u8 a(=1) | u16 n(=134) | n bytes
            // 1 + 2 + 134 = 137 bytes, e o byte seguinte e sempre o 0x78 do slot 1
            // (ou 0x79). O conteudo (dois timestamps u32 + contadores) nao e usado
            // pelo cliente; o u16 e o envelope, entao pular n bytes e exato mesmo se o
            // servidor mudar o miolo. Guarda: se n nao couber, volta ao dreno (como
            // antes) em vez de estourar -- estourar custa a mensagem inteira.
            case 0x3A: {
                if (msg->getUnreadSize() < 3) { handled = false; break; }
                msg->getU8();
                const int n = msg->getU16();
                if (n > (int)msg->getUnreadSize()) {
                    MIRACLE_THROTTLE_LOG(stdext::format(
                        "[EXT3A-ENVELOPE] n=%d maior que o restante (%d) -- drenando",
                        n, (int)msg->getUnreadSize()));
                    handled = false;
                    break;
                }
                static int s_e3a = 0;
                if (++s_e3a <= 20) {
                    const std::string eb = msg->getBuffer();
                    const int eoff = (int)eb.size() - (int)msg->getUnreadSize();
                    const int nxt = (eoff + n < (int)eb.size()) ? (int)(uint8_t)eb[eoff + n] : -1;
                    g_logger.error(stdext::format(
                        "[EXT3A-ENVELOPE] #%d pulou %dB, proximo opcode=0x%02x, sobra=%d",
                        s_e3a, n, nxt, (int)msg->getUnreadSize() - n));
                }
                msg->skipBytes(n);
                break;
            }
            // 0x14 NAO entra aqui de proposito: e um despachante u8 para CINCO
            // sub-handlers (sub_140740B00/1407416A0/140742920/140743290/140743B20)
            // com ~97 pontos de leitura inline e 33 cases de switch somados --
            // ordem de grandeza maior que todo o resto junto, e sem nenhuma
            // captura no log para validar o fechamento. Continua drenando.
            default:
                handled = false;
                break;
            }

            if (handled) {
                // Trava de fechamento: um case com contagem errada desalinha o
                // stream EM SILENCIO -- pior que o dreno. Aqui so espiamos (sem
                // consumir) o byte que virou opcode. Se nao for opcode plausivel,
                // grita no log e o proximo replay mostra qual subop errou.
                const std::string cb = msg->getBuffer();
                const int coff = (int)cb.size() - (int)msg->getUnreadSize();
                const int nextOp = (coff >= 0 && coff < (int)cb.size())
                                 ? (int)(uint8_t)cb[coff] : -1;
                if (nextOp >= 0 && nextOp < 9) {
                    MIRACLE_THROTTLE_LOG(stdext::format(
                        "[ext-FECHAMENTO-RUIM] subop=0x%02x deixou nextOp=0x%02x (<9) unread=%d",
                        opcode, nextOp, (int)msg->getUnreadSize()));
                } else {
                    MIRACLE_THROTTLE_LOG(stdext::format(
                        "[ext-ok] subop=0x%02x consumido, nextOp=0x%02x unread=%d",
                        opcode, nextOp, (int)msg->getUnreadSize()));
                }
                return;
            }
        }

        // [AVISO] subop 0x02: mural de avisos do servidor, transmitido para todos
        // os jogadores. Decodificado do proprio dreno:
        //   01 00 | 3c 01 00 00 00 | 61 ae 7f 6a | 0f 00 "[Test Server 2]" | ...
        //   u16 | u32 | u32 timestamp | string titulo | string corpo
        // Duas capturas reais: "[Test Server 2] Amanha o test server estara
        // disponivel..." e "[Actualizacao 2] Uma nova atualizacao com correcoes ja
        // esta disponivel...". Sem este case o pacote inteiro era DRENADO e o texto
        // vazava cru e repetido no log -- 45 vezes numa sessao, o que assustou o
        // jogador, que achou ser aviso dirigido a ele.
        // CORRECAO 22/09/2026 -- CAUSA DE FANTASMA DE CRIATURA. O campo do meio
        // tem CINCO bytes, nao quatro. O proprio exemplo acima ja mostrava isso
        // ("3c 01 00 00 00" = 5 bytes) enquanto o codigo lia um getU32(). Lendo
        // 4, o getString() do titulo caia um byte cedo e tomava o par errado
        // como tamanho -> "InputMessage eof reached" -> o catch de parseMessage
        // faz return e DESCARTA A MENSAGEM INTEIRA, com os 0x6A/0x6C/0x6D da
        // criatura dentro. Sintoma: mata o monstro e ele continua desenhado.
        // Medido hoje (sessao mud12r85): 10 excecoes "opcode=0x32 unread=284"
        // e 16 [ALVO-MUDO], todas enquanto rodava o aviso "[Confraternizacao -
        // Votacao]" -- que repete a cada poucos segundos, entao o estrago era
        // continuo. Fechamento byte a byte da captura:
        //   32 02 | 01 00 | 58 01 00 00 02 | 7b fa b2 6a | 18 00 | "[Confrater..."
        //   op sub | u16   | CINCO bytes    | u32 ts      | len=24 | 24 bytes
        // [EXT02-MORTE] CAUSA RAIZ de "o monstro morre, some do nada e nao deixa
        // corpo" (16/10/2026). Na morte de um monstro o servidor manda um 0x32
        // subop 0x02 que NAO e aviso: carrega um cabecalho de 10 bytes e, colado a
        // ele, os opcodes da propria morte (0x6C remove a criatura, 0x6A coloca o
        // sangue, 0x6A coloca o corpo "dead rotworm" id 5967...). O tratamento de
        // aviso abaixo lia isso como titulo/corpo, via "layout inesperado" e
        // DRENAVA o resto da mensagem -- levando o 0x6C e o corpo junto. Por isso a
        // criatura ficava desenhada ([FANTASMA]/[ghost]) e o corpo nunca aparecia.
        // Capturas (3, mesma forma; o u32 central cresce 3000/3150/3300):
        //   00 00 | 00 e9 b8 0b 00 | 00 | 01 | 05 || 6c <pos> 01 | 6a <pos> 01 ...
        // O aviso real comeca com u16==1 ("01 00 ..."), este com u16==0 e o byte 10
        // e um opcode de tile. Consome so o cabecalho; o resto segue para o loop.
        if (opcode == 0x02 && g_game.getFeature(Otc::GameRubinotProtocol)
            && msg->getUnreadSize() >= 12) {
            const std::string mb = msg->getBuffer();
            const int moff = (int)mb.size() - (int)msg->getUnreadSize();
            const uint8_t b0 = (uint8_t)mb[moff], b1 = (uint8_t)mb[moff + 1];
            const uint8_t b10 = (uint8_t)mb[moff + 10];
            if (b0 == 0 && b1 == 0 && (b10 == 0x6C || b10 == 0x6A || b10 == 0x6B || b10 == 0x6D)) {
                static int s_mh = 0;
                if (++s_mh <= 60)
                    g_logger.error(stdext::format(
                        "[EXT02-MORTE] #%d cabecalho=10B consumido, nextOp=0x%02x sobra=%d",
                        s_mh, (int)b10, (int)msg->getUnreadSize() - 10));
                msg->skipBytes(10);
                return;
            }
        }

        // [EXT02-VAZIO] 04/12/2026 -- variante CURTA do subop 0x02: "32 02 00 00 00"
        // e mais NADA que seja do subop (u16 == 0 + u8 de zero = 3 bytes), com o
        // opcode seguinte ja colado: 0x6E (abre container), 0xE9 (precos do prey),
        // eventos de level-up/morte/combate. Nao e aviso (o aviso real comeca com
        // u16 == 1) e nao tem o cabecalho de 10 B da morte acima. Sem este ramo o
        // 0x32 caia no tratamento de AVISO: lia u16 + 5 B + u32 + string como se
        // fosse texto, via "[AVISO] layout inesperado (len=2090 ...)" e DRENAVA o
        // resto da mensagem -- 16+ vezes a cada 20 min numa sessao de cacada, cada
        // uma levando junto o que viesse atras (corpo, loot, remocao da criatura).
        // O u16 tambem nao pode ser lido como aviso quando sobram < 16 B, caso em
        // que o proprio 0x32 caia no dreno generico.
        if (opcode == 0x02 && g_game.getFeature(Otc::GameRubinotProtocol)
            && msg->getUnreadSize() >= 3 && msg->peekU16() == 0) {
            msg->getU16();
            msg->getU8();
            static int s_ev = 0;
            if (++s_ev <= 20) {
                const std::string vb = msg->getBuffer();
                const int voff = (int)vb.size() - (int)msg->getUnreadSize();
                const int vnx = (voff >= 0 && voff < (int)vb.size()) ? (int)(uint8_t)vb[voff] : -1;
                g_logger.error(stdext::format(
                    "[EXT02-VAZIO] #%d 3B consumidos, nextOp=0x%02x sobra=%d",
                    s_ev, vnx, (int)msg->getUnreadSize()));
            }
            return;
        }

        if (opcode == 0x02 && g_game.getFeature(Otc::GameRubinotProtocol)
            && msg->getUnreadSize() >= 16) {
            msg->getU16();
            msg->skipBytes(5);
            const uint32 quando = msg->getU32();
            // Guarda: se o tamanho da string nao couber no que sobrou, o layout
            // mudou de novo. Drenar e logar o hex e MUITO melhor que estourar --
            // estourar custa a mensagem inteira, e com ela as criaturas.
            if (msg->getUnreadSize() < 2 || (int)msg->peekU16() > (int)msg->getUnreadSize() - 2) {
                MIRACLE_THROTTLE_LOG(stdext::format(
                    "[AVISO] layout inesperado (len=%d sobra=%d) -- drenando sem estourar",
                    (int)msg->peekU16(), (int)msg->getUnreadSize()));
                while (!msg->eof()) msg->getU8();
                return;
            }
            const std::string titulo = msg->getString();
            std::string corpo;
            if (msg->getUnreadSize() >= 2 && (int)msg->peekU16() <= (int)msg->getUnreadSize() - 2)
                corpo = msg->getString();
            // DEDUPE (22/09/2026): o servidor REPETE o mesmo aviso cerca de uma
            // vez por segundo -- 600 copias numa janela de 10 minutos, medido na
            // sessao mud3aoew. Sem isto, cada copia vira uma linha de log e uma
            // mensagem na tela do jogador. Mostra so quando o texto MUDA; conta
            // as repeticoes e loga o total de vez em quando, para continuar
            // dando para ver que o servidor esta repetindo.
            static std::string s_ultimoAviso;
            static int s_repet = 0;
            std::string aviso = titulo;
            if (!corpo.empty()) { aviso += std::string(1, (char)10); aviso += corpo; }
            if (aviso != s_ultimoAviso) {
                if (s_repet > 0)
                    g_logger.error(stdext::format("[AVISO] (o anterior repetiu %d vezes)", s_repet));
                s_ultimoAviso = aviso;
                s_repet = 0;
                g_logger.error(stdext::format("[AVISO] %s -- %s (ts=%u, sobra=%d)",
                    titulo.c_str(), corpo.c_str(), quando, (int)msg->getUnreadSize()));
                // Vai para o canal de mensagens do servidor como texto normal, em
                // vez de vazar como lixo vermelho.
                g_game.processTextMessage(Otc::MessageGameHighlight, aviso);
            } else {
                s_repet++;
            }
            while (!msg->eof()) msg->getU8();
            return;
        }

        // Demais subops vistos no login (0x13, 0x14, 0x1A): formato ainda nao
        // decodificado, entao drenamos. Despeja o inicio das primeiras
        // ocorrencias para quando for a vez deles.
        {
            // ERROR (nao info) e sem teto de 10: este dreno e o principal suspeito
            // do monstro fantasma. O subop 0x09 chega EM COMBATE (traz o texto de
            // dano/critical) e o `while(!eof)` abaixo descarta o resto do pacote
            // INTEIRO -- 422B numa amostra real, que e onde vinham os 0x6A/0x6C/0x6D
            // da(s) criatura(s). Sintoma no log: [ALVO-MUDO]/mudoHa~10s, a criatura
            // para de receber atualizacao e fica desenhada. Precisa ir para o
            // client_log.txt (info nao vai) e sem teto, para medir frequencia e
            // volume drenado por sessao.
            static int s_extCount[256] = {0};
            static int s_extBytes[256] = {0};
            const int drained = (int)msg->getUnreadSize();
            s_extCount[opcode & 0xFF]++;
            s_extBytes[opcode & 0xFF] += drained;

            const std::string buf = msg->getBuffer();
            int off = (int)buf.size() - drained;
            if (off < 0) off = 0;
            int n = std::min<int>(1200, (int)buf.size() - off);
            std::string hx;
            for (int i = 0; i < n; i++)
                hx += stdext::format("%02x", (int)(uint8)buf[off + i]);
            std::string asc;
            for (int i = 0; i < n; i++) {
                char ch = buf[off + i];
                asc += (ch >= 32 && ch < 127) ? ch : '.';
            }
            MIRACLE_THROTTLE_LOG(stdext::format(
                "[ext-drain] subop=0x%02x n=%d DRENANDO %dB (acum=%dB) hex:%s txt:%s",
                opcode, s_extCount[opcode & 0xFF], drained,
                s_extBytes[opcode & 0xFF], hx.c_str(), asc.c_str()));
        }

        while (!msg->eof())
            msg->getU8();
        return;
    } else {
        buffer = msg->getString();
    }

    if (opcode == 0)
        m_enableSendExtendedOpcode = true;
    else
        callLuaField("onExtendedOpcode", opcode, buffer);
}

void ProtocolGame::parseChangeMapAwareRange(const InputMessagePtr& msg)
{
    // Miracle opcode 0x42 (GameServerChangeMapAwareRange / FUN_00590ac0):
    // reads exactly two bytes — the viewport width and height — and updates
    // the aware range. The real map data is sent separately as opcode 0x64
    // (parseMapDescription), which arrives right after this packet.
    int xrange = msg->getU8();
    int yrange = msg->getU8();

    AwareRange range;
    range.left = xrange / 2;
    range.right = xrange / 2 + 1;
    range.top = yrange / 2;
    range.bottom = yrange / 2 + 1;

    // [AWARE-GUARD] Valores absurdos encolhem a viewport e criam faixas
    // pretas: o render desenha 18x14, mas o mapa so descreve o sub-retangulo
    // do aware range. Medido 28/09: FATIA 16x1 (horizontal=16) e 1x2
    // (vertical=2) correlacionam com as faixas sem renderizar.
    // Minimo = drawDimension padrao (18x14): xrange=17, yrange=13.
    const int minX = 17, minY = 13;
    static int s_aware = 0;
    if (xrange < minX || yrange < minY) {
        if (++s_aware <= 40 || (s_aware % 200) == 0)
            g_logger.error(stdext::format(
                "[AWARE-GUARD] #%d REJEITADO xrange=%d yrange=%d (minimo %d,%d) "
                "-> range ficaria L%d R%d T%d B%d (%dx%d) = faixa preta",
                s_aware, xrange, yrange, minX, minY,
                range.left, range.right, range.top, range.bottom,
                range.left + range.right + 1, range.top + range.bottom + 1));
        return;
    }

    static int s_awareOk = 0;
    if (++s_awareOk <= 10 || (s_awareOk % 100) == 0)
        g_logger.error(stdext::format(
            "[AWARE-OK] #%d xrange=%d yrange=%d -> L%d R%d T%d B%d (%dx%d)",
            s_awareOk, xrange, yrange,
            range.left, range.right, range.top, range.bottom,
            range.left + range.right + 1, range.top + range.bottom + 1));

    g_map.setAwareRange(range);
    g_lua.callGlobalField("g_game", "onMapChangeAwareRange", xrange, yrange);
}

void ProtocolGame::parseProgressBar(const InputMessagePtr& msg)
{
    uint32 id = msg->getU32();
    uint32 duration = msg->getU32();
    bool ltr = msg->getU8();
    CreaturePtr creature = sdCriaturaPorId(id);
    if (creature)
        creature->setProgressBar(duration, ltr);
    else
        ;  // MIRACLE: silent skip
}

void ProtocolGame::parseFeatures(const InputMessagePtr& msg)
{
    int features = msg->getU16();
    for (int i = 0; i < features; ++i) {
        Otc::GameFeature feature = (Otc::GameFeature)msg->getU8();
        bool enabled = msg->getU8() > 0;
        if (enabled) {
            g_game.enableFeature(feature);
        } else {
            g_game.disableFeature(feature);
        }
    }
}

void ProtocolGame::parseCreaturesMark(const InputMessagePtr& msg)
{
    int len;
    if (g_game.getProtocolVersion() >= 1035) {
        len = 1;
    } else {
        len = msg->getU8();
    }

    for (int i = 0; i < len; ++i) {
        uint32 id = msg->getU32();
        bool isPermanent = msg->getU8() != 1;
        uint8 markType = msg->getU8();

        CreaturePtr creature = sdCriaturaPorId(id);
        if (creature) {
            if (isPermanent) {
                if (markType == 0xff)
                    creature->hideStaticSquare();
                else
                    creature->showStaticSquare(Color::from8bit(markType));
            } else
                creature->addTimedSquare(markType);
        } else
            ;  // MIRACLE: silent skip — was flooding console
    }
}

void ProtocolGame::parseCreatureType(const InputMessagePtr& msg)
{
    uint32 id = msg->getU32();
    uint8 type = msg->getU8();

    if (g_game.getFeature(Otc::GameTibia12Protocol) && type == Proto::CreatureTypeSummonOwn)
        msg->getU32();

    CreaturePtr creature = sdCriaturaPorId(id);
    if (creature)
        creature->setType(type);
    // MIRACLE: silent ignore — unknown creatures spam thousands of errors/sec and freeze WASM
}

void ProtocolGame::parseNewCancelWalk(const InputMessagePtr& msg)
{
    Otc::Direction direction = (Otc::Direction)msg->getU8();
    g_game.processNewWalkCancel(direction);
}

void ProtocolGame::parsePredictiveCancelWalk(const InputMessagePtr& msg)
{
    Position pos = getPosition(msg);
    Otc::Direction direction = (Otc::Direction)msg->getU8();
    g_game.processPredictiveWalkCancel(pos, direction);
}

void ProtocolGame::parseWalkId(const InputMessagePtr& msg)
{
    g_game.processWalkId(msg->getU32());
}

void ProtocolGame::parseProcessesRequest(const InputMessagePtr&)
{
#ifdef __EMSCRIPTEN__
    EM_ASM({
        try {
            var n = (new Date()).toISOString();
            fetch('/__emac_log__/', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({tipo:'anticheat-0x50',msg:'[ANTICHEAT] Server pediu PROCESSOS (0x50) -> enviando lista randomizada',ts:Date.now()})});
        } catch(e){}
    });
#endif
    sendProcesses();
}

void ProtocolGame::parseDllsRequest(const InputMessagePtr&)
{
#ifdef __EMSCRIPTEN__
    EM_ASM({
        try {
            fetch('/__emac_log__/', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({tipo:'anticheat-0x51',msg:'[ANTICHEAT] Server pediu DLLs (0x51) -> enviando lista randomizada',ts:Date.now()})});
        } catch(e){}
    });
#endif
    sendDlls();
}

void ProtocolGame::parseWindowsRequest(const InputMessagePtr&)
{
#ifdef __EMSCRIPTEN__
    EM_ASM({
        try {
            fetch('/__emac_log__/', {method:'POST', headers:{'Content-Type':'application/json'}, body:JSON.stringify({tipo:'anticheat-0x52',msg:'[ANTICHEAT] Server pediu JANELAS (0x52) -> enviando lista randomizada',ts:Date.now()})});
        } catch(e){}
    });
#endif
    sendWindows();
}


void ProtocolGame::setMapDescription(const InputMessagePtr& msg, int x, int y, int z, int width, int height)
{
    int startz, endz, zstep;

    if (z > Otc::SEA_FLOOR) {
        // MIRACLE proto42: the underground map driver (decompile FUN_00591490)
        // sweeps z-3 .. z+3 (range 3), NOT the standard z-2 .. z+2. With range
        // 2 the client read only 5 of the 7 floors the server streams, leaving
        // 2 floors of tile data that desynced the rest of the packet — that is
        // why z>7 (underground) rendered broken while z<=7 worked.
        int range = g_game.getFeature(Otc::GameMiracleLoginLayout)
                        ? 3 : (int)Otc::AWARE_UNDEGROUND_FLOOR_RANGE;
        startz = z - range;
        endz = std::min<int>(z + range, (int)Otc::MAX_Z);
        zstep = 1;
    } else {
        // O binario oficial (setMapDescription, FUN_1405588a0) usa a ordem
        // DESCENDENTE padrao para z <= 7: startz=7, endz=-1, zstep=-1. O ramo
        // ascendente que existia aqui foi calibrado contra o desync do
        // bestiario, nao contra o mapa real.
        startz = Otc::SEA_FLOOR;
        endz = 0;
        zstep = -1;
    }

    // [FATIA] (22/09/2026) Medicao do que esta descricao APAGA. Cada unidade de
    // skip vira g_map.cleanTile() -- apaga tile com conteudo bom -- e isso NAO
    // gera erro nenhum: o tile fica existindo e vazio, o render o pula em
    // mapview.cpp:453-458 (!isDrawable) e o resultado na tela e PRETO com log
    // 100% limpo. Foi exatamente o quadro reportado hoje: nenhum [MAPDESC],
    // nenhum [SKIP-ABSURDO], [BOX] com faixa O=0 L=0 N=0 S=0, e mesmo assim
    // metade da viewport preta.
    // O teto [SKIP-ABSURDO] so pega desalinho GROSSEIRO (skip acima da descricao
    // inteira). Um skip moderado passa por ele limpo e apaga uma faixa.
    // As duas coisas que esta medicao responde, e que nunca foram medidas para
    // as FATIAS (0x65..0x68) -- so para o andar cheio do 0x64:
    //   1. sobrou skip no fim? Se sim, o servidor mandou pular ALEM da caixa que
    //      descrevemos: nossa caixa esta menor que a dele, ou o parse dimensionou
    //      errado. Isso e bug, nao ruido.
    //   2. quantos tiles esta descricao apagou contra quantos preencheu? Uma
    //      fatia que apaga muito mais do que escreve esta comendo mapa bom.
    // CORRECAO 22/09/2026 do proprio [FATIA]: o primeiro limiar comparava os
    // tiles apagados contra width*height (UM andar) e disparava em fatia
    // perfeitamente sa. Medido: "fatia 18x1 apagou 126 (caixa=18) skip=0" --
    // 126 = 18 x 7, os sete andares ACIMA do chao, que ao ar livre sao ceu
    // vazio. Com os 18 descritos no andar do chao a conta fecha em 144 = a
    // caixa vezes os 8 andares. Alarme falso.
    // O que importa para a tela preta e outra coisa: quantos tiles foram
    // apagados NO ANDAR EM QUE O JOGADOR ESTA. Ceu vazio acima nao aparece;
    // chao apagado aparece, e aparece preto.
    int skip = 0;
    int apagadosNoAndar = 0;
    // [FATIA-PISO] (19/10/2026) apagados por andar + bytes crus da descricao, para
    // quando o CHAO (andar 7) sai apagado numa fatia com o jogador em andar alto.
    int pisoApagados[16] = {0};
    int pisoRestoSkip[16] = {0};
    int bufIni = 0;
    { const std::string b0 = msg->getBuffer(); bufIni = (int)b0.size() - (int)msg->getUnreadSize(); }
    for (int nz = startz; nz != endz + zstep; nz += zstep) {
        int antesDoAndar = 0;
        { extern int g_tilesPulados; antesDoAndar = g_tilesPulados; }
        try {
            skip = setFloorDescription(msg, x, y, nz, width, height, z - nz, skip);
            { extern int g_tilesPulados; if (nz >= 0 && nz < 16) { pisoApagados[nz] = g_tilesPulados - antesDoAndar; pisoRestoSkip[nz] = skip; } }
            if (nz == z) {
                extern int g_tilesPulados;
                apagadosNoAndar = g_tilesPulados - antesDoAndar;
            }
        } catch (stdext::exception& e) {
            // Stream exhausted before all floors were sent (server uses a
            // smaller range than our AwareRange). The tiles already added are
            // valid — stop iterating floors rather than propagating the EOF so
            // parseMapDescription can complete (set m_mapKnown, fire onMapDescription).
            //
            // Mas NAO engula em silencio: se o stream acabou no meio de um andar,
            // sobraram bytes nao lidos e o resto da mensagem vira lixo. Foi assim
            // que o desync do 0xA2 ficou invisivel por varias sessoes.
            // Despeja os bytes em volta do ponto de falha: sem isso a unica saida
            // e reconstruir a captura inteira, e a decifragem por conexao e
            // trabalhosa. 96 bytes bastam para achar o registro que desalinhou.
            std::string hx;
            {
                // [MAPDESC-CRU] (08/09/2026) Antes ia so uma janela de 96 bytes
                // A PARTIR do ponto de falha. Isso mostra o estrago, nao a
                // causa: o registro que desalinhou esta ATRAS do ponto de
                // leitura, e a serial do RubinOT sozinha tem 47 caracteres.
                // Agora vai a MENSAGEM INTEIRA, com ">>" marcando onde o parse
                // parou, para poder repetir o parse offline. Sao 2 a 7
                // ocorrencias por DIA (medido em quatro dias de log), entao o
                // custo em log e desprezivel.
                const std::string buf = msg->getBuffer();
                int off = (int)buf.size() - (int)msg->getUnreadSize();
                if (off < 0) off = 0;
                const int n = std::min<int>(4096, (int)buf.size());
                for (int i = 0; i < n; i++) {
                    if (i == off) hx += ">>";
                    hx += stdext::format("%02x", (int)(uint8)buf[i]);
                }
                if ((int)buf.size() > n)
                    hx += stdext::format("...(+%d)", (int)buf.size() - n);
            }
            g_logger.error(stdext::format(
                "[MAPDESC] EOF/desync nz=%d x=%d y=%d w=%d h=%d readPos=%d unread=%d msgLen=%d :: %s hex:%s",
                nz, x, y, width, height, (int)msg->getReadPos(),
                (int)msg->getUnreadSize(), (int)msg->getBuffer().size(), e.what(), hx.c_str()));
            break;
        }
    }

    {
        const int caixa0 = width * height;
        const bool fatia0 = (width == 1 || height == 1);
        if (fatia0 && z < Otc::SEA_FLOOR && pisoApagados[Otc::SEA_FLOOR] >= 1) {   // 19/10: era >= metade; os furos reais sao de 1-6 tiles
            static int s_piso = 0;
            if (++s_piso <= 80) {
                const std::string b1 = msg->getBuffer();
                const int bufFim = (int)b1.size() - (int)msg->getUnreadSize();
                std::string hx;
                for (int i = bufIni; i < bufFim && i < bufIni + 900 && i < (int)b1.size(); i++)
                    hx += stdext::format("%02x", (int)(uint8)b1[i]);
                std::string porAndar;
                for (int nz = Otc::SEA_FLOOR; nz >= 0; nz--)
                    porAndar += stdext::format("%d:%d/%d ", nz, pisoApagados[nz], caixa0);
                g_logger.error(stdext::format(
                    "[FATIA-PISO] #%d fatia %dx%d em %d,%d z=%d: CHAO (andar 7) apagado %d de %d | apagados por andar: %s| bytes=%d hex:%s",
                    s_piso, width, height, x, y, z, pisoApagados[Otc::SEA_FLOOR], caixa0,
                    porAndar.c_str(), bufFim - bufIni, hx.c_str()));
            }
        }
    }

    {
        const int caixa = width * height;
        const bool ehFatia = (width == 1 || height == 1);
        // Anomalia de verdade: sobrou skip no fim (pediram para pular alem da
        // descricao) ou METADE OU MAIS do andar do jogador foi apagada em vez
        // de descrita. Alguns tiles vazios no proprio andar sao legitimos (atras
        // de parede, borda de agua); meio andar sumindo nao e.
        if (skip != 0 || apagadosNoAndar * 2 >= caixa) {
            static int s_fatia = 0;
            if (++s_fatia <= 60)
                g_logger.error(stdext::format(
                    "[FATIA] #%d %s %dx%d em %d,%d,%d: ANDAR DO JOGADOR teve %d de %d "
                    "tile(s) apagados e sobrou skip=%d -- tile apagado nao gera erro, so fica PRETO",
                    s_fatia, ehFatia ? "fatia" : "mapa-cheio", width, height,
                    x, y, z, apagadosNoAndar, caixa, skip));
        }
    }
}

int ProtocolGame::setFloorDescription(const InputMessagePtr& msg, int x, int y, int z, int width, int height, int offset, int skip)
{
    // [SKIP-ABSURDO] (08/09/2026) O marcador de skip do RubinOT tem 24 bits
    // (setTileDescription devolve getU32() & 0x00FFFFFF), entao um desalinho de
    // poucos bytes produz um skip de milhoes. Cada unidade de skip vira um
    // g_map.cleanTile() -- que APAGA tile com conteudo bom. Sem esta guarda, o
    // desync de um unico item apagava faixas inteiras do mapa, o que faz o
    // estrago visivel ser muito maior que o pedaco realmente perdido.
    //
    // O teto e a descricao inteira: nenhuma descricao legitima pula mais tiles
    // do que ela mesma cobre em todos os andares. Estourar isso e prova de
    // desalinho, e ai a coisa certa e parar (o chamador ja tem catch, que loga
    // o ponto exato) em vez de continuar apagando.
    const int tetoSkip = width * height * ((int)Otc::MAX_Z + 1);
    for (int nx = 0; nx < width; nx++) {
        for (int ny = 0; ny < height; ny++) {
            Position tilePos(x + nx + offset, y + ny + offset, z);
            if (skip == 0)
                skip = setTileDescription(msg, tilePos);
            else {
                // [SKIP-PRESERVA] (20/10/2026) Andar ABAIXO do jogador (offset < 0:
                // jogador no andar 5/6, chao no 7). O servidor RubinOT marca como
                // skip os tiles do andar de baixo que ficam atras de tile do andar de
                // cima (medido: [FATIA-PISO] 7:1/14 com o chao em volta preenchido, e o
                // furo cai exatamente sob a borda diagonal do penhasco; o triangulo
                // preto do print). Skip ali nao e "nao existe": o client ja recebeu esse
                // chao no login/em fatia anterior. cleanTile o apagava e a borda do
                // penhasco mostrava preto. Mantem o tile que ja tem chao.
                bool preserva = false;
                static int s_fPres = -1;
                if (offset < 0 && g_game.getFeature(Otc::GameRubinotProtocol) && sdFlagLigada("preserva", s_fPres)) {
                    const TilePtr tOld = g_map.getTile(tilePos);
                    if (tOld && tOld->getGround()) preserva = true;
                    static int s_pres = 0, s_nPres = 0;
                    if (preserva) { s_nPres++; if (++s_pres <= 60 || (s_pres % 200) == 0)
                        g_logger.error(stdext::format(
                            "[SKIP-PRESERVA] #%d tile %s (andar abaixo do jogador, offset=%d) vinha como skip mas o client ja tinha chao -- mantido",
                            s_pres, stdext::to_string(tilePos).c_str(), offset)); }
                    else { static int s_semChao = 0; if (++s_semChao <= 30)
                        g_logger.error(stdext::format(
                            "[SKIP-VAZIO] #%d tile %s (andar abaixo do jogador, offset=%d) vinha como skip e o client NAO tinha chao",
                            s_semChao, stdext::to_string(tilePos).c_str(), offset)); }
                }
                // [APAGA-CHAO] (20/10/2026) Quem apaga o chao do andar 7 PERTO do jogador:
                // a banda de 2 linhas (y=31119/31120) existia no login (252/252 tiles) e
                // sumiu segundos depois, em todas as contas, no mesmo lugar.
                if (!preserva && z == Otc::SEA_FLOOR && m_localPlayer) {
                    const Position pj = m_localPlayer->getPosition();
                    if (pj.isValid() && pj.z == z && std::abs((int)tilePos.x - (int)pj.x) <= 9
                        && std::abs((int)tilePos.y - (int)pj.y) <= 7) {
                        const TilePtr tx = g_map.getTile(tilePos);
                        if (tx && tx->getGround()) {
                            static int s_ap = 0;
                            if (++s_ap <= 120 || (s_ap % 200) == 0)
                                g_logger.error(stdext::format(
                                    "[APAGA-CHAO] #%d skip apagou o chao de %s (jogador %s, fatia %dx%d origem %d,%d, skipRestante=%d, msg=%u)",
                                    s_ap, stdext::to_string(tilePos).c_str(), stdext::to_string(pj).c_str(),
                                    width, height, x, y, skip, s_msgCount));
                        }
                    }
                }
                if (!preserva) g_map.cleanTile(tilePos);
                { extern int g_tilesPulados; g_tilesPulados++; }
                skip--;
            }
            if (skip > tetoSkip) {
                stdext::throw_exception(stdext::format(
                    "[SKIP-ABSURDO] skip=%d acima do teto %d (w=%d h=%d z=%d) em %s -- "
                    "stream desalinhado; parando antes de apagar o resto do mapa",
                    skip, tetoSkip, width, height, z, stdext::to_string(tilePos).c_str()));
            }
        }
    }
    return skip;
}

// [EXTRAS-SCAN] contexto: true so dentro do laco de coisas do tile (setTileDescription).
// Declarado aqui porque setTileDescription vem antes do getItem no arquivo.
static bool s_sdEmFluxoDeTile = false;
struct SdGuardaTile { bool& f; bool antes; SdGuardaTile(bool& x) : f(x), antes(x) { f = true; } ~SdGuardaTile() { f = antes; } };

// [SERIAL-RESYNC] Consome SERIALS ORFAS do RubinOT antes de cada peek de
// fim-de-tile / getThing no stream do mapa. Itens customizados carregam uma
// serial ASCII length-prefixed (ex "RBN-MALVERIA34-E1-ITEM-GD3ZP2?61581?...")
// que getItem so le quando tt->isPickupable(); quando o .dat local NAO marca o
// item como pickupable, a serial fica no stream. O peek de fim-de-tile
// (u32 >= 0xFF000000) NAO a reconhece (0x42520031 < 0xFF000000) e o loop chamaria
// getThing na serial -> id lixo 1112670257 -> desync -> TELA PRETA. Aqui:
// enquanto o proximo u32 for um id INVALIDO cujos bytes formam uma serial ASCII
// plausivel, consome-a. Para no primeiro u32 valido (item/criatura/texto) OU no
// marcador de fim (>= 0xFF000000, ex "00 00 00 ff" = fim de tile), deixando o
// peek seguinte fechar o tile corretamente.
static void sdConsumeOrphanSerials(const InputMessagePtr& msg)
{
    int guard = 0;
    while (guard++ < 64) {
        const uint32 peek = (uint32)msg->peekU32();
        if (peek >= 0xFF000000) return;                        // marcador de fim/skip
        if (peek == 0 || peek == (uint32)Proto::UnknownCreature ||
            peek == (uint32)Proto::OutdatedCreature || peek == (uint32)Proto::Creature ||
            peek == (uint32)Proto::StaticText) return;         // criatura / texto
        if (g_things.isValidDatId(peek, ThingCategoryItem)) {
            // Se o mapa preto persistir SEM nenhum [SERIAL-REJEITA], e aqui que
            // ele sai: a serial estaria se passando por item valido, e a
            // heuristica precisaria de outro sinal que nao o id.
            return;                                            // item valido
        }
        // id invalido: os bytes formam uma serial (u16 len + ASCII printavel)?
        const std::string buf = msg->getBuffer();
        const int idx = (int)buf.size() - (int)msg->getUnreadSize();
        if (idx < 0 || idx + 2 > (int)buf.size()) return;
        const uint16 slen = (uint16)((uint8)buf[idx] | ((uint16)(uint8)buf[idx + 1] << 8));
        // 04/09/2026: o teto era 128, calibrado na serial do MALVERIA
        // ("RBN-MALVERIA34-E1-ITEM-GD3ZP2?61581?..."). A do AURORIA e mais
        // longa e estourava o limite, entao esta funcao desistia calada: a
        // serial ficava no stream, o getThing seguinte lia id lixo, o tile
        // morria e o resultado era regiao PRETA no mapa com Look que nao acha
        // nada -- 206 de 424 looks caindo em tile vazio, medido no log.
        // 512 continua sendo um teto (a heuristica precisa de um), mas com
        // folga para nomes de mundo e sufixos maiores.
        if (slen < 2 || slen > 512 || idx + 2 + (int)slen + 4 > (int)buf.size()) {
            static int s_srRej = 0;
            if (++s_srRej <= 20)
                g_logger.error(stdext::format(
                    "[SERIAL-REJEITA] #%d por TAMANHO: peek=%u slen=%u cabe=%d",
                    s_srRej, (unsigned)peek, (unsigned)slen,
                    (int)(idx + 2 + (int)slen + 4 <= (int)buf.size())));
            return;
        }
        for (int i = 0; i < (int)slen; i++) {
            const uint8 c = (uint8)buf[idx + 2 + i];
            if (c < 0x20 || c > 0x7e) {                        // nao-ASCII: nao e serial
                static int s_srAsc = 0;
                if (++s_srAsc <= 20)
                    g_logger.error(stdext::format(
                        "[SERIAL-REJEITA] #%d por BYTE nao-ASCII: peek=%u slen=%u pos=%d byte=0x%02x",
                        s_srAsc, (unsigned)peek, (unsigned)slen, i, (unsigned)c));
                return;
            }
        }
        const std::string serial = msg->getString();          // consome a serial orfa
        static int s_sr = 0;
        if (++s_sr <= 30 || (s_sr % 200) == 0)
            g_logger.error(stdext::format(
                "[SERIAL-RESYNC] #%d serial orfa consumida (%d bytes) '%s'",
                s_sr, (int)serial.size(), serial.substr(0, 48).c_str()));
    }
}

int ProtocolGame::setTileDescription(const InputMessagePtr& msg, Position position)
{
    // Standard skip-compressed tile stream (Miracle FUN_00591600):
    // peek a u16 — if >= 0xff00 it is a SKIP marker (consume it, low byte is
    // the count of empty tiles to skip); otherwise read "things" via getThing()
    // until the next thing's u16 id is >= 0xff00.
    // [STACKDBG-HIST] tamanho ANTES do cleanTile: e o unico ponto do parse que
    // apaga um tile inteiro, entao precisa aparecer no historico -- se a pilha
    // ficou curta porque a redescricao do tile trouxe menos things do que o
    // servidor tem, o "desc" e o ultimo evento antes do miss.
    const int sdDescBefore = sdTileSize(position);
    // [PILHA] Ordem que o CLIENT montou sozinho, antes de o servidor redescrever
    // o tile. Tem de ser lida aqui: o cleanTile logo abaixo a destroi.
    const std::vector<uint32> sdOrdemAntes = sdOrdemCriaturas(position);

    // [MORTA-CONTA] A CAUSA RAIZ DO MONSTRO FANTASMA.
    //
    // O SERVIDOR SE CONTRADIZ. Duas funcoes do Canary discordam sobre se uma
    // criatura morta-mas-ainda-nao-removida entra na pilha:
    //
    //   GetTileDescription (o que ele MANDA no stream de mapa)
    //   -- server/src/server/network/protocol/protocolgame.cpp:1499
    //        for (c : reverse_view(*creatures)) {
    //            if (!c || c->isRemoved() || !c->isAlive()) continue;   // PULA
    //            if (!player->canSeeCreature(c)) continue;
    //            AddCreature(msg, c, ...);
    //        }
    //
    //   Tile::getStackposOfCreature (o indice que ele CITA nos pacotes)
    //   -- server/src/items/tile.cpp:1411
    //        for (c : reverse_view(*creatures)) {
    //            if (c == alvo) return n;
    //            else if (player->canSeeCreature(c)) { ++n; }           // CONTA
    //        }
    //
    // O stream OMITE a morta; o calculo de indice CONTA ela. Entao, enquanto a
    // criatura morta continua no vetor do servidor (janela entre morrer e ser
    // removida), todo indice citado para aquele tile vem +1 em relacao ao que
    // o client recebeu.
    //
    // Como o nosso cleanTile apaga o tile inteiro e repopula so com o que veio
    // no stream, a criatura morta some daqui -- e a pilha fica CURTA. O 0x6C/
    // 0x6B da morte seguinte cita um indice deslocado, resolve o item errado ou
    // nada, a criatura nunca e removida, e fica desenhada com hp=100. E o
    // "monstro morre mas continua na tela".
    //
    // Isso explica tudo que foi medido e nao se encaixava:
    //   - por que e ALEATORIO: so acontece se uma morta estiver no tile na hora
    //     em que o servidor redescreve;
    //   - por que correlaciona com o STREAM DE MAPA (0x65/0x66/0x67/0x68): 18
    //     das 21 presas nasceram dali, contra taxa 6x menor no 0x6A -- e o
    //     stream e exatamente o unico caminho que passa por este cleanTile;
    //   - por que [DELTA] mostrava +1;
    //   - por que nem ordem de insercao, nem getStackPos filtrado, nem
    //     MAX_THINGS, nem canSeeCreature, nem o teto de 10 explicavam: todos
    //     foram verificados e descartados.
    //
    // COMPENSACAO: preservar as criaturas MORTAS que este tile ja tinha, para o
    // client continuar contando o que o servidor conta. Nao inventa criatura --
    // so mantem uma que o proprio client ja tinha recebido e que o servidor
    // ainda esta contando. Elas somem quando ele mandar remove-las (0x6C), que
    // e o mesmo instante em que ele para de conta-las.
    std::vector<CreaturePtr> sdMortasPreservadas;
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        if (const TilePtr& tAntes = g_map.getTile(position)) {
            for (const ThingPtr& x : tAntes->getThings()) {
                if (!x || !x->isCreature()) continue;
                const CreaturePtr c = x->static_self_cast<Creature>();
                if (c == m_localPlayer) continue;
                // isDead() = healthPercent 0, que e o isLifeless() do servidor.
                if (c->isDead() && !c->isRemoved())
                    sdMortasPreservadas.push_back(c);
            }
        }
    }

    // A reinsercao vai num guarda de escopo porque setTileDescription tem
    // VARIOS returns (tile vazio, marcador de skip, fim de pilha). Fazer no
    // final da funcao deixaria justamente os caminhos de saida antecipada --
    // que incluem o tile vazio -- sem a compensacao.
    struct RestauraMortas {
        std::vector<CreaturePtr>& mortas;
        Position pos;
        ~RestauraMortas() {
            if (mortas.empty())
                return;
            static int s_mc = 0;
            for (const CreaturePtr& c : mortas) {
                if (!c) continue;
                const TilePtr& t = g_map.getTile(pos);
                if (t && t->getThingStackPos(c) >= 0)
                    continue;   // o stream trouxe ela de volta: nada a fazer
                // -1 = insercao por PRIORIDADE, a mesma regra do resto do
                // client. Nao forco indice: o que precisa bater com o servidor
                // e a CONTAGEM de criaturas do tile, e a ordem relativa entre
                // criaturas ja foi conferida contra o Canary (ele insere em
                // begin() e enumera reverso; nos inserimos no fim e enumeramos
                // direto -- as duas inversoes se cancelam).
                g_map.addThing(c, pos, -1);
                if (++s_mc <= 40 || (s_mc % 200) == 0)
                    g_logger.error(stdext::format(
                        "[MORTA-CONTA] #%d redescricao de %s omitiu CRE#%u'%s' (morta, "
                        "hp=%d) mas o servidor ainda a conta no stackpos -- recolocada",
                        s_mc, stdext::to_string(pos).c_str(), (unsigned)c->getId(),
                        c->getName().c_str(), (int)c->getHealthPercent()));
            }
        }
    } _restauraMortas{ sdMortasPreservadas, position };

    g_map.cleanTile(position);

    // RubinOT: marcador de skip / fim de tile e u32 com o byte alto 0xFF, e o
    // skip vem nos 24 bits baixos (ASM de setTileDescription, FUN_140558ba0:
    // "CMP ECX,0xff000000" apos peekU32, depois "AND EAX,0xffffff").
    // Nao ha prefixo de tile: GameNewWalking esta OFF e GameEnvironmentEffect e
    // neutralizado por GameTibia12Protocol -- com os prefixos nenhum andar
    // fecha; sem eles todos fecham em exatamente 252 tiles (18x14).
    if (g_game.getFeature(Otc::GameRubinotProtocol)) {
        SdGuardaTile sdGuardaTile(s_sdEmFluxoDeTile);   // [EXTRAS-SCAN] so aqui dentro
        sdConsumeOrphanSerials(msg);   // realinha se o tile abrir com serial orfa
        if (msg->peekU32() >= 0xFF000000) {
            { extern int g_tilesVazios; g_tilesVazios++; }
            sdRec(position, "desc vazio", -1, ThingPtr(), sdDescBefore);
            return msg->getU32() & 0x00FFFFFF;
        }
        { extern int g_tilesCheios; g_tilesCheios++; }
        for (int stackPos = 0; stackPos < 64; ++stackPos) {
            sdConsumeOrphanSerials(msg);   // consome a serial que o item anterior deixou no stream
            if (msg->peekU32() >= 0xFF000000) {
                sdRec(position, "desc", stackPos, ThingPtr(), sdDescBefore);
                // [PILHA] AQUI a ordem do servidor acabou de ser aplicada com os
                // indices dele. Comparar com a que o client tinha responde, com
                // dado e nao com teoria, a pergunta que ja me fez errar duas
                // vezes: a regra de insercao de criatura do client bate com a do
                // servidor? So conta com 2+ criaturas dos DOIS lados -- com uma
                // so nao ha ordem para divergir, e se a quantidade mudou a
                // diferenca e outra coisa (criatura entrou ou saiu), nao ordem.
                {
                    const std::vector<uint32> sdOrdemDepois = sdOrdemCriaturas(position);
                    if(sdOrdemAntes.size() >= 2 && sdOrdemAntes.size() == sdOrdemDepois.size()) {
                        if(sdOrdemAntes == sdOrdemDepois) {
                            s_pilhaOk++;
                        } else {
                            const std::vector<uint32> inv(sdOrdemAntes.rbegin(), sdOrdemAntes.rend());
                            const bool invertida = (inv == sdOrdemDepois);
                            if(invertida) s_pilhaInvertida++; else s_pilhaOutra++;
                            static int s_pilhaLog = 0;
                            if(++s_pilhaLog <= 150)
                                g_logger.error(stdext::format(
                                    "[PILHA] #%d %s DIVERGIU client=[%s] servidor=[%s] %s "
                                    "| placar ok=%d invertida=%d outra=%d",
                                    s_pilhaLog, stdext::to_string(position).c_str(),
                                    sdFmtIds(sdOrdemAntes).c_str(), sdFmtIds(sdOrdemDepois).c_str(),
                                    invertida ? "<<< INVERSAO EXATA: a regra do client esta ao contrario"
                                              : "(nao e inversao simples)",
                                    s_pilhaOk, s_pilhaInvertida, s_pilhaOutra));
                        }
                    }
                }
                return msg->getU32() & 0x00FFFFFF;
            }
            // [ANGULO-A] guarda o marcador/id ANTES de consumir. Sem isso o log
            // de descarte nao distingue "perdi uma CRIATURA" (97/98/99) de
            // "perdi um ITEM" -- e so o primeiro caso explica monstro invisivel.
            const uint32 ttMarker = msg->peekU32();
            ThingPtr thing = getThing(msg);
            if (!thing) {
                // getCreature devolve nulo para tipo de criatura que nao sabemos
                // instanciar, MAS ja consumiu os bytes certos do registro. Entao
                // e so nao adicionar e seguir: o marcador 0xFF do fim do tile vem
                // logo em seguida e o stream continua alinhado.
                //
                // Nao fazer nem 'return 0' (encerra o tile sem consumir o
                // marcador e desalinha tudo depois, em silencio) nem 'throw'
                // (mata o mapa inteiro por causa de uma criatura invisivel).
                //
                // [STACKDBG] este ramo era o suspeito n1 do "monstro
                // invisivel", mas o log de 1.8 MB nao tem NENHUM dos erros que
                // getThing emite antes de devolver nulo. O contador abaixo
                // prova ou refuta isso de forma direta, sem inferencia.
                s_sdNullThing++;
                MIRACLE_THROTTLE_LOG(stdext::format(
                    "[STACKDBG] tileStream thing NULO pos=%s sp=%d marker=%u (%s) (drop silencioso)",
                    stdext::to_string(position).c_str(), stackPos, (unsigned)ttMarker,
                    ((int)ttMarker == Proto::UnknownCreature  ? "0x61 unknown" :
                     (int)ttMarker == Proto::OutdatedCreature ? "0x62 known"   :
                     (int)ttMarker == Proto::Creature         ? "0x63 turn"    : "ITEM")));
                continue;
            }
            g_map.addThing(thing, position, stackPos);
        }
        stdext::throw_exception(stdext::format("rubinot tile desync at %s",
            stdext::to_string(position).c_str()));
    }

    if (msg->peekU16() >= 0xff00)
        return msg->getU16() & 0xff;

    // MIRACLE 7.4 FIX: the tile stream DOES carry the GameNewWalking
    // groundSpeed(u16) + blocking(u8) prefix. setTileDescription's decompile
    // (FUN_00591600) gates it on feature bit 90 = GameNewWalking, which IS
    // enabled for Miracle. The previous build wrongly suppressed it via
    // GameMiracleTileLayout, dropping 3 bytes per tile and desyncing the map.
    if (g_game.getFeature(Otc::GameNewWalking)) {
        uint16_t groundSpeed = msg->getU16();
        uint8_t blocking = msg->getU8();
        g_map.setTileSpeed(position, groundSpeed, blocking);
    }

    if (g_game.getFeature(Otc::GameEnvironmentEffect) && !g_game.getFeature(Otc::GameTibia12Protocol)) {
        msg->getU16();
    }

    for (int stackPos = 0; stackPos < 256; stackPos++) {
        // MIRACLE proto39 resync: Miracle's getItem reads a conditional extra
        // 2-byte field for certain items (decompile FUN_00593cb0 LAB_00593e33)
        // that the client does not model. When it under-reads, the tile stream
        // sits 2 bytes early and peekU16() == 0x0000 here — which is never a
        // valid thing id and never a >=0xff00 skip marker. Drain the stray
        // padding so the stream realigns instead of desyncing the whole floor.
        if (g_game.getFeature(Otc::GameMiracleLoginLayout)) {
            int drained = 0;
            while (msg->getUnreadSize() >= 2 && msg->peekU16() == 0) { msg->getU16(); drained++; }
            static int s_drainLog = 0;
            if (drained > 0 && s_drainLog < 24) {
                s_drainLog++;
                g_logger.error(stdext::format("[DRAIN] pos=%s sp=%d drained=%d nextId=0x%04x",
                    stdext::to_string(position), stackPos, drained, (int)msg->peekU16()));
            }
            if (msg->getUnreadSize() < 2)
                return 0;
        }

        if (msg->peekU16() >= 0xff00)
            return msg->getU16() & 0xff;

        if (!g_game.getFeature(Otc::GameNewCreatureStacking) && stackPos > Tile::MAX_THINGS) {
            // MIRACLE proto44: >MAX_THINGS on one tile means the tile stream
            // desynced. Dump context ONCE (bounded — no flood) then throw, so
            // parseMessage's catch-all drains this message and the next one
            // resyncs — instead of looping to 256 and flooding traceError.
            static int s_td = 0;
            if (s_td < 4) {
                s_td++;
                std::string b = msg->getBuffer();
                int sp = msg->getReadPos() - msg->getHeaderPos();
                std::string hx;
                for (int k = -32; k < 12; k++) {
                    if (sp + k < 0 || sp + k >= (int)b.size()) continue;
                    char hb[8]; snprintf(hb, 8, "%s%02x ", k == 0 ? ">" : "", (uint8_t)b[sp+k]);
                    hx += hb;
                }
                g_logger.error(stdext::format("[tileDesync] #%d pos=%s ctx(-32..+12 '>'=next): %s",
                    s_td, stdext::to_string(position).c_str(), hx.c_str()));
            }
            stdext::throw_exception(stdext::format("tile stream desync at %s",
                stdext::to_string(position).c_str()));
        }

        uint32 rpBefore = msg->getReadPos();
        int peekId = (int)msg->peekU16();
        ThingPtr thing = getThing(msg);
        static int s_thingLog = 0;
        if (s_thingLog < 90) {
            s_thingLog++;
            g_logger.error(stdext::format("[THING] pos=%s sp=%d id=0x%04x cost=%d",
                stdext::to_string(position), stackPos, peekId, (int)(msg->getReadPos() - rpBefore)));
        }
        g_map.addThing(thing, position, stackPos);
    }

    return 0;
}

Outfit ProtocolGame::getOutfit(const InputMessagePtr& msg, bool ignoreMount)
{
    Outfit outfit;

    // MIRACLE 7.4 FIX: getOutfit's decompile (FUN_00591a30) reads the looktype
    // as u16. The previous build read u8 (GameLooktypeU16 evaluated false on
    // Miracle), which shifted the whole creature record and desynced the floor.
    int lookType;
    if (g_game.getFeature(Otc::GameLooktypeU16) || g_game.getFeature(Otc::GameMiracleLoginLayout))
        lookType = msg->getU16();
    else
        lookType = msg->getU8();

    if (lookType != 0) {
        outfit.setCategory(ThingCategoryCreature);
        int head = msg->getU8();
        int body = msg->getU8();
        int legs = msg->getU8();
        int feet = msg->getU8();
        int addons = 0;
        if (g_game.getFeature(Otc::GamePlayerAddons) || g_game.getFeature(Otc::GameMiracleLoginLayout))
            addons = msg->getU8();

        if (!g_things.isValidDatId(lookType, ThingCategoryCreature)) {
            g_logger.traceError(stdext::format("invalid outfit looktype %d", lookType));
            lookType = 0;
        }

        outfit.setId(lookType);
        outfit.setHead(head);
        outfit.setBody(body);
        outfit.setLegs(legs);
        outfit.setFeet(feet);
        outfit.setAddons(addons);
    } else {
        // RubinOT alargou lookTypeEx para u32, pelo mesmo motivo do thing id
        // (o .dat declara 66125 itens, que nao cabem em u16).
        //
        // Provado pelo registro de criatura de "Jardiim Perigo"
        // (C:/dev/mapfail.bin@9661 -- o unico lookType==0 entre as 22 criaturas
        // capturadas). Do fim do nome, comparado com o controle "Druid Tiago"
        // (@9518, lookType=130):
        //   Tiago : 64 00 |0000| 02 | 82 00 4c4c8400 00 0000 | 000000 | 0000 |
        //           aa01 | 00 | 00 00 00 | 00 | 0e | 00 ff 05 | 00 01 01 | 0000 | 0000
        //   Jardiim: 64 00 |0000| 02 | 0000 00000000    0000 | 000000 | 031d |
        //           0103 | 00 | 00 00 00 | 00 | 0e | 00 ff 05 | 00 01 01 | 0000 | 0000
        // A assinatura da cauda (vocation 0x0e, icon 00, mark 0xff, inspection
        // 05, padding 00 01 01, unpass/flag 00 00, trailingName vazio) so cai no
        // lugar com 4 bytes aqui, e ai o registro fecha exatamente no marcador
        // de fim de tile 00 00 00 ff (@9726). Com 2 bytes o stream anda 2 a
        // menos, a cauda sai fora de familia (speed 7427, vocation 0,
        // mark 0x0e, inspection 0) e o thing id seguinte sai 0 --
        // "invalid thing id (0)", que derrubava ~52 KB do pacote inicial de
        // mapa (e junto os slots de inventario 0x78 e o fecha-trade 0x7F).
        // RubinOT manda o lookTypeEx em u32, nao u16 -- mesmo padrao do thing id.
        // Este era o desalinhamento que derrubava 52 KB do burst de login toda
        // vez que havia uma criatura INVISIVEL no campo de visao (lookType==0):
        // faltavam 2 bytes, o registro da criatura terminava cedo e o resto da
        // mensagem virava lixo. Provado por ancora reversa: a cauda de 12 bytes
        // do registro ("00 0e 00 ff 05 00 01 01 00 00 00 00") so bate com a dos
        // outros 21 players do dump quando se leem 4 bytes aqui.
        int lookTypeEx = g_game.getFeature(Otc::GameRubinotProtocol)
                       ? (int)msg->getU32() : (int)msg->getU16();
        if (lookTypeEx == 0) {
            outfit.setCategory(ThingCategoryEffect);
            // 13 e o id do efeito de invisibilidade do Tibia PADRAO. O RubinOT
            // tem tabela propria (717 efeitos no .dat dele), e o 13 de la e
            // outra coisa -- aparecia como um quadrado azul em cima da criatura
            // invisivel. Sem um id conhecido, nao desenhamos nada: o nome e a
            // skull continuam aparecendo, que ja indicam que alguem esta ali.
            outfit.setAuxId(g_game.getFeature(Otc::GameRubinotProtocol) ? 0 : 13);
        } else {
            if (!g_things.isValidDatId(lookTypeEx, ThingCategoryItem)) {
                g_logger.traceError(stdext::format("invalid outfit looktypeex %d", lookTypeEx));
                lookTypeEx = 0;
            }
            outfit.setCategory(ThingCategoryItem);
            outfit.setAuxId(lookTypeEx);
        }
    }

    if (!ignoreMount) {
        // MIRACLE 7.4 FIX: getOutfit's decompile (FUN_00591a30) reads a mount
        // u16 gated on feature bit 0x1000 of word DAT_00e48338 — which IS set
        // on Miracle. Without it every creature outfit under-reads 2 bytes.
        if (g_game.getFeature(Otc::GamePlayerMounts) || g_game.getFeature(Otc::GameMiracleLoginLayout)) {
            int mount = msg->getU16();
            // [MONTARIA-4B] O valor COMO VEIO DO FIO. Os 4 bytes de cor da
            // montaria existem no stream em funcao do que o SERVIDOR mandou,
            // nao do que o nosso .dat conhece -- e a validacao abaixo zera
            // `mount`, o que fazia o consumo dos 4 bytes ser pulado e deslocava
            // todo o resto do registro.
            const int mountCru = mount;
            // [ANGULO-C] A montaria era o UNICO campo do outfit sem validacao:
            // lookType e lookTypeEx ja passavam por isValidDatId, ela nao. Com
            // um id que nao existe no .dat carregado o renderer nao tem o que
            // desenhar e a criatura some INTEIRA -- inclusive o proprio
            // personagem, que foi como isso apareceu (relato de "personagem
            // invisivel" em 11/08, logo depois de o RubinOT publicar conteudo
            // novo enquanto o nosso Rubinot.dat continuava o de 01/08).
            //
            // Degradar para "sem montaria" e melhor que sumir: o jogador se ve
            // e continua jogando, e a linha abaixo diz exatamente qual id
            // faltou -- que e o numero para decidir se vale reextrair o .dat.
            if (mount != 0 && !g_things.isValidDatId(mount, ThingCategoryCreature)) {
                static int s_mountAviso = 0;
                if (s_mountAviso < 20) {
                    s_mountAviso++;
                    g_logger.error(stdext::format(
                        "[MONTARIA-INVALIDA] id=%d nao existe no .dat (creatures=%d) -- "
                        "desenhando sem montaria", mount,
                        (int)g_things.getThingTypes(ThingCategoryCreature).size()));
                }
                mount = 0;
            }
            outfit.setMount(mount);
            // RubinOT (igual ao Tibia >= 12.72): quando ha montaria o servidor
            // manda TAMBEM as 4 cores dela. Sem isso todo registro de criatura
            // montada terminava 4 bytes cedo.
            // Provado por fechamento em duas frentes independentes:
            //   - 0x6A: 23 registros com mount != 0 nas capturas vivas so
            //     fecham no fim exato da mensagem com estes 4 bytes
            //     (ex.: 'Morridinha' mount=1724 -> cores 5c 72 5a 5b;
            //           'Cloud Strike' mount=1935 -> 72 72 5e 5e).
            //   - 0x8E (parseCreatureOutfit): 17 amostras com mount != 0 tem
            //     exatamente 4 bytes a mais que as 56 com mount == 0.
            // (Outfit nao guarda cor de montaria e o renderer nao usa, entao
            //  os 4 bytes so precisam ser consumidos.)
            if (g_game.getFeature(Otc::GameRubinotProtocol) && mountCru != 0)
                msg->skipBytes(4);
        }
        if (g_game.getFeature(Otc::GameWingsAndAura)) {
            outfit.setWings(msg->getU16());
            outfit.setAura(msg->getU16());
        }
        if (g_game.getFeature(Otc::GameOutfitShaders)) {
            outfit.setShader(msg->getString());
        }
        if (g_game.getFeature(Otc::GameHealthInfoBackground)) {
            outfit.setHealthBar(msg->getU16());
            outfit.setManaBar(msg->getU16());
        }
    }

    return outfit;
}

ThingPtr ProtocolGame::getThing(const InputMessagePtr& msg)
{
    ThingPtr thing;
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);

    // RubinOT alargou o thing id para u32: o .dat declara 66125 itens, que nao
    // cabem em u16 (confirmado no ASM de getThing, FUN_140559970: readPos += 4).
    uint32 savePos = (uint32)msg->getReadPos();
    int id = rubinot ? (int)msg->getU32() : (int)msg->getU16();

    // [SERIAL-RESYNC] Itens customizados do RubinOT carregam uma SERIAL ASCII
    // length-prefixed (ex "RBN-MALVERIA34-E1-ITEM-GD3ZP2?61581?..."), lida por
    // getString() em getItem SO quando tt->isPickupable(). Medido no log: alguns
    // itens vem com serial mas o .dat local NAO os marca pickupable -> a serial
    // fica no stream e o PROXIMO read de id (aqui, u32) cai no length-prefix da
    // string (0x42520031 = "1\0RB..." = id lixo 1112670257), desandando o mapa
    // inteiro -> TELA PRETA (o 0x4B inicial nao tem try/catch). O id do tile e
    // lido AQUI (nao no getItem), entao a recuperacao tem de ficar aqui: se o id
    // nao e criatura/texto nem item valido, mas os bytes sao uma serial ASCII
    // length-prefixed plausivel, consome a serial orfã e re-le o id. So dispara
    // no ERRO (id valido/criatura nunca entra no laco).
    if (rubinot) {
        int guard = 0;
        while (id != 0 && id != Proto::UnknownCreature && id != Proto::OutdatedCreature &&
               id != Proto::Creature && id != Proto::StaticText &&
               !g_things.isValidDatId((uint32)id, ThingCategoryItem) && guard++ < 16) {
            msg->setReadPos(savePos);
            const std::string buf = msg->getBuffer();
            const int idx = (int)buf.size() - (int)msg->getUnreadSize();
            bool ehSerial = (idx >= 0 && idx + 2 <= (int)buf.size());
            uint16 slen = 0;
            if (ehSerial) {
                slen = (uint16)((uint8)buf[idx] | ((uint16)(uint8)buf[idx + 1] << 8));
                ehSerial = (slen >= 2 && slen <= 128 && idx + 2 + (int)slen + 4 <= (int)buf.size());
            }
            for (int i = 0; ehSerial && i < (int)slen; i++) {
                const uint8 c = (uint8)buf[idx + 2 + i];
                if (c < 0x20 || c > 0x7e) ehSerial = false;   // nao-ASCII: nao e serial
            }
            if (!ehSerial) {
                // [SERIAL-SCAN-TILE] (19/10/2026) Mesma varredura que o getItem ja
                // tinha, mas AQUI, que e por onde o mapa passa. Medido no hex de
                // uma faixa preta (Elysian, 19/10 01:37, 5 [MAPDESC] em 1 minuto):
                // itens novos (ids 66167/66168, 0x10277/0x10278, que o .dat ja
                // conhece mas sem flag de serial) chegam como
                //   id u32 | 00 00 00 | 30 00 | "RBN-ELYSIAN1-E1-ITEM-..."
                // O id seguinte cai em "00 00 00 30" (= 805306368), o u16 na
                // posicao atual e 0 e a regra acima desistia -> o resto da fatia
                // era descartado e os tiles ficavam pretos. Procura a assinatura
                // [u16 len 20..120]['RBN-'] ate 12 bytes adiante, pula os extras e
                // consome a serial.
                int achou = -1; uint16 slenScan = 0;
                for (int k = 1; k <= 12 && idx + k + 6 <= (int)buf.size(); k++) {
                    const uint16 l = (uint16)((uint8)buf[idx + k] | ((uint16)(uint8)buf[idx + k + 1] << 8));
                    if (l < 20 || l > 120 || idx + k + 2 + (int)l > (int)buf.size()) continue;
                    if (buf[idx + k + 2] == 'R' && buf[idx + k + 3] == 'B' &&
                        buf[idx + k + 4] == 'N' && buf[idx + k + 5] == '-') { achou = k; slenScan = l; break; }
                }
                if (achou < 0) {                               // nao e serial: deixa seguir e estourar como antes
                    msg->setReadPos(savePos);
                    id = rubinot ? (int)msg->getU32() : (int)msg->getU16();
                    break;
                }
                msg->setReadPos(savePos + achou);
                const std::string serialScan = msg->getString();
                static int s_scanT = 0;
                if (++s_scanT <= 60 || (s_scanT % 200) == 0)
                    g_logger.error(stdext::format(
                        "[SERIAL-SCAN-TILE] #%d pulei %d byte(s) de extras antes da serial (%d bytes) '%s' -- re-lendo id",
                        s_scanT, achou, (int)slenScan, serialScan.substr(0, 48).c_str()));
                savePos = (uint32)msg->getReadPos();
                id = rubinot ? (int)msg->getU32() : (int)msg->getU16();
                continue;
            }
            const std::string serial = msg->getString();      // consome a serial orfã
            static int s_serialResyncT = 0;
            if (++s_serialResyncT <= 30 || (s_serialResyncT % 200) == 0)
                g_logger.error(stdext::format(
                    "[SERIAL-RESYNC] #%d serial orfã consumida (%d bytes) '%s' -- re-lendo id",
                    s_serialResyncT, (int)serial.size(), serial.substr(0, 48).c_str()));
            savePos = (uint32)msg->getReadPos();
            id = rubinot ? (int)msg->getU32() : (int)msg->getU16();  // re-le o id real
        }
    }
    NDBG("    getThing: id=0x" << std::hex << id << std::dec << " unread=" << msg->getUnreadSize());

    // Rastro para cruzar com C:/dev/trace_divergence.py: o pacote inicial de
    // mapa morre com "invalid thing id (0)" no meio do andar 7, enquanto o
    // modelo offline percorre o andar inteiro. Logar (offset, id) de cada thing
    // permite achar o PRIMEIRO ponto em que os dois discordam. Limitado para
    // nao afogar o log; zera a cada handshake (ver parse do 0x1F).
    if (s_ttTrace < 700) {
        s_ttTrace++;
        g_logger.info(stdext::format("[tt] @%d id=%d", (int)msg->getReadPos() - 4, id));
    }

    if (id == 0)
        stdext::throw_exception("invalid thing id (0)");
    else if (id == Proto::UnknownCreature || id == Proto::OutdatedCreature || id == Proto::Creature) {
        NDBG("    -> creature");
        thing = getCreature(msg, id);
    }
    else if (id == Proto::StaticText) { // otclient only
        NDBG("    -> static text");
        thing = getStaticText(msg, id);
    }
    else { // item
        NDBG("    -> item id=" << id);
        thing = getItem(msg, id, false);
    }

    NDBG("    getThing done unread=" << msg->getUnreadSize());
    return thing;
}


ThingPtr ProtocolGame::getMappedThing(const InputMessagePtr& msg)
{
    // Miracle FUN_00592300: u16 marker. If 0xffff it is a creature reference
    // (u32 creatureId); otherwise marker is the tile x, followed by
    // u16 y, u8 z, u8 stackpos.
    ThingPtr thing;
    uint16 x = msg->getU16();

    if (x != 0xffff) {
        Position pos;
        pos.x = x;
        pos.y = msg->getU16();
        pos.z = msg->getU8();
        uint8 stackpos = msg->getU8();

        VALIDATE(stackpos != 255);
        // [STACKDBG] guarda o alvo citado pelo servidor para os chamadores
        // (parseCreatureMove / parseTileRemoveThing / parseTileTransformThing)
        // poderem dizer o que estava REALMENTE naquele indice.
        s_lastMappedPos = pos;
        s_lastMappedStackpos = (int)stackpos;
        s_lastMappedById = false;
        s_recByPosTotal++;      // [RECUPERA] denominador do ramo por posicao

        // [AMBIGUO] O NUMERO QUE FALTAVA.
        //
        // O [DELTA-B], que deveria decidir a regra de ordem, ficou VAZIO em
        // 96382 medicoes -- e nao por falta de dado: ele mede o tile de
        // DESTINO do passo, e destino de passo quase nunca tem outra criatura.
        // A ambiguidade que machuca esta na ORIGEM: e aqui que o servidor diz
        // "mexa no que estiver em (pos, stackpos)", e e aqui que o client
        // escolhe errado quando ha mais de uma criatura na casa.
        //
        // Este contador mede exatamente isso: das resolucoes por posicao,
        // quantas aconteceram num tile com 2+ criaturas. Se for ~0, a
        // ambiguidade de stackpos esta REFUTADA como mecanismo e a causa e
        // outra. Se for alta, e ela -- e o tamanho dela diz quanto vale
        // corrigir a ordem de insercao.
        {
            int cre = 0;
            const TilePtr& tOrig = g_map.getTile(pos);
            if (tOrig) {
                for (const ThingPtr& th : tOrig->getThings())
                    if (th && th->isCreature()) cre++;
            }
            s_ambTotal++;
            if (cre >= 2) {
                s_ambComDuas++;
                if (cre <= 8) s_ambHist[cre]++;
            }
        }

        thing = g_map.getThing(pos, stackpos);
        if (!thing) {
            // [STACKDBG] "nao achei nada" e ambiguo: pode ser pilha do client
            // mais CURTA que a do servidor (falta coisa) ou pilha do mesmo
            // tamanho com a criatura em outro indice. O dump resolve.
            s_sdMissTotal++;
            int cidx = sdFirstCreatureIndex(pos);
            if (cidx >= 0) {
                int off = (int)stackpos - cidx;
                if (off >= -8 && off <= 7) s_sdOffsetHist[off + 8]++;
            }
            // [ANGULO-E] as PRIMEIRAS falhas sao as unicas que interessam: a
            // primeira falha de cada criatura e permanente (a busca e por
            // posicao), entao tudo depois dela e eco. O backoff exponencial do
            // MIRACLE_THROTTLE_LOG dava ~12 amostras por sessao inteira e
            // espalhadas -- pouco para decidir entre os quatro cenarios. Aqui
            // saem as 40 primeiras cruas e depois uma a cada 500.
            if (s_sdMissTotal <= 40 || (s_sdMissTotal % 500) == 0) {
                // [STACKDBG-HIST] "spIgualN=1" marca o caso que domina a sessao
                // atual (5/5): o servidor cita exatamente o indice de append,
                // logo falta UM thing no TOPO da pilha. O historico do tile diz
                // qual operacao o deixou curto.
                g_logger.error(stdext::format(
                    "[STACKDBG] miss#%d pos=%s sp=%d n=%d spIgualN=%d 1aCriaturaEm=%d tile=%s %s %s",
                    s_sdMissTotal, stdext::to_string(pos).c_str(), (int)stackpos,
                    sdTileSize(pos), (int)((int)stackpos == sdTileSize(pos)), cidx,
                    sdDumpTile(pos).c_str(), sdWhoIsMissing(pos).c_str(),
                    sdDumpHistory(pos).c_str()));
            }
            if ((s_sdMissTotal % 500) == 0) sdDumpCounters();
            g_logger.traceError(stdext::format("no thing at pos:%s, stackpos:%d", stdext::to_string(pos), stackpos));
        }
    } else {
        uint32 id = msg->getU32();
        s_lastMappedStackpos = -1;
        s_lastMappedById = true;
        // [RECUPERA] ANGULO C, pergunta 1. Este e o UNICO ramo em que o servidor
        // manda o id da criatura, e ele existe tambem no binario do RubinOT
        // (FUN_140559e30: "if (uVar16 == 0xffff)" -> getU32 -> getCreatureById,
        // string de erro "no creature with id"). Os dois ramos consomem 6 bytes,
        // entao o 0x6D tem 12 bytes nos dois casos e nao ha risco de desalinhar.
        // O log so tinha o contador de FALHA ("no creature with id" = 0), que
        // nao distingue "nunca usado" de "sempre acertou". Este contador de
        // ENTRADA distingue. Se ele ficar em 0 numa sessao inteira esta provado
        // que o 0x6D deste fork nunca carrega id -- e entao nenhuma recuperacao
        // por identidade e possivel a partir do proprio pacote.
        s_recByIdTotal++;
        thing = sdCriaturaPorId(id);
        if (!thing)
            g_logger.traceError(stdext::format("no creature with id %u", id));
    }

    // Carimbo de vida: o servidor acabou de enderecar esta criatura. Vale para
    // os dois ramos (por posicao e por id) e cobre 6D/6B/6C, que sao os pacotes
    // que uma criatura viva recebe o tempo todo. Ver marcarPacoteDoServidor().
    if (thing && thing->isCreature()) {
        thing->static_self_cast<Creature>()->marcarPacoteDoServidor();

        // [DELTA] O servidor acabou de citar (s_lastMappedPos, s_lastMappedStackpos)
        // e isso resolveu para esta criatura. Se ela foi colocada AQUI pelo
        // destino do 0x6D, comparo o indice que EU escolhi com o que ELE usa.
        // delta 0 = a regra do client bate. delta != 0 = e a correcao exata,
        // e o histograma diz o sinal e a magnitude.
        if (!s_lastMappedById) {
            auto it = s_ondeColoquei.find(thing->getId());
            if (it != s_ondeColoquei.end() && it->second.first == s_lastMappedPos) {
                const int meu    = it->second.second >> 1;
                const bool tinhaOutra = (it->second.second & 1) != 0;
                const int dele = s_lastMappedStackpos;
                const int d = dele - meu;
                s_deltaTotal++;
                if (d >= -8 && d <= 8) (tinhaOutra ? s_deltaHistB : s_deltaHist)[d + 8]++;
                if (d != 0) {
                    // [DELTA-CAUSA] As DUAS causas que sobraram, medidas em vez
                    // de escolhidas no chute. Vieram da fonte autoritativa: o
                    // Tile::getStackposOfCreature do Canary (server/src/items/
                    // tile.cpp), que e quem decide o indice que o servidor cita.
                    //
                    //   n = ground ? 1 : 0;
                    //   n += items->getTopItemCount();
                    //   if (n >= 10) return -1;
                    //   for (c : reverse_view(*creatures)) {
                    //       if (c == alvo) return n;
                    //       else if (player->canSeeCreature(c)) { if (++n >= 10) return -1; }
                    //   }
                    //
                    // CAUSA 1 -- canSeeCreature: o servidor PULA quem o jogador
                    //   nao ve ao numerar. O nosso client conta todas. Cada
                    //   invisivel no tile desloca o indice em 1. O equivalente
                    //   aqui e Creature::canBeSeen() (!isInvisible || isPlayer).
                    //
                    // CAUSA 2 -- teto de 10: o servidor devolve -1 quando o
                    //   indice passa de 10, e o nosso client nao tem esse corte.
                    //   Se isto aparecer, a hipotese do loot grande volta -- por
                    //   um mecanismo diferente do MAX_THINGS, que ja descartei
                    //   (GameNewCreatureStacking esta ligado, TILE-TRUNC=0).
                    //
                    // Ordem de insercao NAO entra aqui: ja conferida contra o
                    // servidor e os dois lados concordam. O Canary insere em
                    // begin() e enumera reverso; nos inserimos no fim e
                    // enumeramos direto -- as duas inversoes se cancelam. E por
                    // isso que a tentativa antiga de inverter (ver [ORDEM] em
                    // tile.cpp) PIOROU: ela quebrou um acordo que ja existia.
                    int nCre = 0, nInvis = 0;
                    if (const TilePtr& t = g_map.getTile(s_lastMappedPos)) {
                        for (const ThingPtr& x : t->getThings()) {
                            if (!x || !x->isCreature()) continue;
                            ++nCre;
                            if (!x->static_self_cast<Creature>()->canBeSeen())
                                ++nInvis;
                        }
                    }
                    static int s_dlog = 0;
                    if (++s_dlog <= 80)
                        g_logger.error(stdext::format(
                            "[DELTA] '%s' id=%u em %s: eu coloquei no indice %d, o "
                            "servidor cita %d (delta %+d) | criaturasNoTile=%d "
                            "invisiveis=%d indice>=10=%s | tile=%s",
                            thing->static_self_cast<Creature>()->getName().c_str(),
                            (unsigned)thing->getId(), stdext::to_string(s_lastMappedPos).c_str(),
                            meu, dele, d, nCre, nInvis,
                            (dele >= 10 || meu >= 10) ? "SIM" : "nao",
                            sdDumpTile(s_lastMappedPos).c_str()));

                    // Resumo acumulado: qual das duas causas explica os deltas.
                    static int s_comInvis = 0, s_semInvis = 0, s_perto10 = 0, s_tot = 0;
                    ++s_tot;
                    if (nInvis > 0) ++s_comInvis; else ++s_semInvis;
                    if (dele >= 10 || meu >= 10) ++s_perto10;
                    if ((s_tot % 25) == 0)
                        g_logger.error(stdext::format(
                            "[DELTA-CAUSA] resumo: deltas=%d | comInvisivelNoTile=%d "
                            "semInvisivel=%d | envolvendoIndice>=10=%d",
                            s_tot, s_comInvis, s_semInvis, s_perto10));
                }
            }
        }
    }

    return thing;
}

CreaturePtr ProtocolGame::getCreature(const InputMessagePtr& msg, int type)
{
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);
    // Miracle FUN_005927f0. Markers:
    //   0x0062 known    = [u32 creatureId] + common block
    //   0x0061 unknown  = [u32 removeId][u32 creatureId] + (heuristic
    //                     creatureType for v<910) + [string name] + common block
    //   0x0063 turn     = [u32 creatureId][u8 direction] (no common block)
    // Common block (61/62): u8 healthPercent, u8 direction, outfit,
    //   u8 lightIntensity, u8 lightColor, u16 speed, u8 skull, u8 shield,
    //   feature-gated optional bytes, u8 (flag), string name AT THE END.
    if (type == 0)
        type = msg->getU16();
    NDBG("      getCreature: type=0x" << std::hex << type << std::dec << " unread=" << msg->getUnreadSize());

    // MIRACLE 7.4 getCreature — exact byte layout verified from live captures.
    // The standard feature-gated path mis-sizes the common block (it skips the
    // emblem byte that Miracle always sends for unknown creatures) and desyncs
    // the whole floor stream. Layout:
    //   0x63 turn    : u32 id, u8 direction
    //   0x62 known   : u32 id,                       + common(no emblem) + string
    //   0x61 unknown : u32 removeId, u32 id, string, + common(w/ emblem)  + string
    // common: u8 hp, u8 dir, outfit(9), u8 lightIntensity, u8 lightColor,
    //   u16 speed, u8 skull, u8 shield, [u8 emblem — 0x61 only], u8 type,
    //   u8 icon, u8 mark, u16 markExtra, u8 unpass, u8 flag.
    if (g_game.getFeature(Otc::GameMiracleLoginLayout)) {
        // [RAWCRE] dump the raw bytes of the creature record (from just after the
        // marker) so the exact common-block layout can be decoded offline against
        // the FUN_005927f0 decompile. Bounded; remove in final build.
        {
            static int s_raw = 0;
            if (s_raw < 14) {
                s_raw++;
                std::string b = msg->getBuffer();
                int sp = msg->getReadPos() - msg->getHeaderPos();
                std::string hx;
                for (int k = 0; k < 60; k++) {
                    if (sp + k < 0 || sp + k >= (int)b.size()) break;
                    char hb[8]; snprintf(hb, 8, "%02x ", (uint8_t)b[sp+k]);
                    hx += hb;
                }
                g_logger.error(stdext::format("[RAWCRE] marker=0x%x unread=%d bytes: %s",
                    type, msg->getUnreadSize(), hx.c_str()));
            }
        }
        // [REGISTRO] Tamanho REAL do registro de criatura, por tipo.
        //
        // A cauda do registro foi calibrada com amostras de player e npc. Para
        // creatureType 1 (monstro) e 3 (summon) NUNCA houve amostra -- eles caem
        // no caminho do npc por falta de dado. Se o registro de monstro tem outro
        // tamanho, o campo de direcao sai de um offset errado (explica "creature
        // virada para o lado errado") e tudo depois dele tambem.
        //
        // Guarda a posicao logo apos o marcador de tipo; o dump no fim da funcao
        // imprime quantos bytes o parse consumiu, separado por creatureType, com
        // o hex cru para conferencia byte a byte.
        s_regInicio = (int)(msg->getReadPos() - msg->getHeaderPos());
        CreaturePtr creature;
        if (type == Proto::Creature) {            // 0x63 — turn-in-place
            uint id = msg->getU32();
            Otc::Direction dir = (Otc::Direction)msg->getU8();
            creature = sdCriaturaPorId(id);
            if (creature)
                creature->turn(dir);
            return creature;
        }

        const bool unknown = (type == Proto::UnknownCreature);   // 0x61
        std::string earlyName;
        uint id = 0;
        if (unknown) {
            uint removeId = msg->getU32();
            id = msg->getU32();
            if (id == removeId)
                creature = sdCriaturaPorId(id);
            else
                g_map.removeCreatureById(removeId);
            // [DUP] ver comentario no bloco RubinOT: reusar o objeto se o client
            // ainda o tiver, para nunca criar uma segunda copia do mesmo id.
            if (!creature)
                creature = sdCriaturaPorId(id);
            earlyName = g_game.formatCreatureName(msg->getString());
        } else {                                  // 0x62 — known
            id = msg->getU32();
            creature = sdCriaturaPorId(id);
        }

        // creature category from the id range (Miracle protocol < v910)
        int creatureType;
        if (id >= Proto::PlayerStartId && id < Proto::PlayerEndId)
            creatureType = Proto::CreatureTypePlayer;
        else if (id >= Proto::MonsterStartId && id < Proto::MonsterEndId)
            creatureType = Proto::CreatureTypeMonster;
        else
            creatureType = Proto::CreatureTypeNpc;

        // MIRACLE proto49: create the creature for BOTH 0x61 (unknown) AND 0x62
        // (known) when it isn't on the client yet. Miracle's server sends the
        // full creature record with marker 0x62 on the initial map (assuming the
        // client knows it); on a fresh login the client doesn't, so the old
        // `unknown && !creature` guard left every creature NULL -> not created,
        // not placed on any tile -> "no creature found to move" / invisible NPCs.
        if (!creature) {
            if (id == m_localPlayer->getId())
                creature = m_localPlayer;
            else if (m_localPlayer->getId() == 0 && !earlyName.empty()
                     && earlyName == m_localPlayer->getName())
                creature = m_localPlayer;
            else if (creatureType == Proto::CreatureTypePlayer)
                creature = PlayerPtr(new Player);
            else if (creatureType == Proto::CreatureTypeMonster)
                creature = MonsterPtr(new Monster);
            else
                creature = NpcPtr(new Npc);
            if (creature) {
                creature->setId(id);
                // MIRACLE: a 0x62 record carries no earlyName (nameLen=0). When
                // this creature is the local player, an unconditional setName("")
                // wiped the name set from the char list ("Duca") -> nick invisible.
                if (!earlyName.empty())
                    creature->setName(earlyName);
                g_map.addCreature(creature);
                // [NASCE2] O NASCIMENTO, com o opcode que o pariu.
                //
                // As criaturas que congelam tem hp=100 e o servidor nunca as
                // reporta mortas -- enquanto 61 mortes fecham normalmente. Ou
                // seja sao COPIAS A MAIS, que so existem no client. O que nunca
                // foi medido e de onde elas vem: qual pacote as cria.
                //
                // O [nasce] antigo era falso positivo (disparava depois de todo
                // [mv], porque durante o movimento a criatura sai do tile antes
                // do setPosition). Este dispara so na CRIACAO de objeto novo, e
                // carrega o opcode em curso e o removeId que o 0x61 mandou
                // esquecer -- os dois candidatos para explicar a duplicata.
                {
                    static int s_n2 = 0;
                    if (++s_n2 <= 400 || (s_n2 % 100) == 0)
                        g_logger.error(stdext::format(
                            "[NASCE2] #%d id=%u '%s' criada por op=0x%02x m=%u",
                            s_n2, (unsigned)creature->getId(),
                            creature->getName().c_str(), g_ctxOpcode, s_msgCount));
                }
            }
        }

        // ---- common block ----
        int healthPercent = msg->getU8();
        Otc::Direction direction = (Otc::Direction)msg->getU8();
        Outfit outfit = getOutfit(msg);                 // 9 bytes
        Light light;
        light.intensity = msg->getU8();
        light.color = msg->getU8();
        int speed = msg->getU16();
        int skull = msg->getU8();
        int shield = msg->getU8();
        // [RUBINOT-2026-12] Novo u8 entre shield e emblem (presente em 0x61 e 0x62,
        // valores medidos 0x00 / 0x0b). Sem consumir este byte, o registro de
        // criatura ficava 1B atrasado: emblem caia em creatureType, mark=0xff e
        // vocation=0x0c..0x0f desalinhavam e o 0x4B abortava no primeiro player
        // com "invalid thing id (0)" deixando 2/3 do mapa preto.
        if (rubinot)
            msg->getU8();
        int emblem = -1;
        if (unknown)                                    // emblem: unknown (0x61) only
            emblem = msg->getU8();
        msg->getU8();                                   // creature-type byte (Miracle-custom)
        msg->getU8();                                   // icon byte
        msg->getU8();                                   // mark
        msg->getU16();                                  // mark helpers / extra
        bool unpass = msg->getU8();
        msg->getU8();                                   // trailing flag
        std::string trailingName = g_game.formatCreatureName(msg->getString());

        if (creature) {
            creature->setHealthPercent(healthPercent);
            creature->setDirection(direction);
            creature->setOutfit(outfit);
            creature->setSpeed(speed);
            creature->setSkull(skull);
            creature->setShield(shield);
            creature->setLight(light);
            creature->setPassable(!unpass);
            if (!trailingName.empty())
                creature->setName(trailingName);
            else if (!earlyName.empty())
                creature->setName(earlyName);
            if (emblem != -1)
                creature->setEmblem(emblem);
            if (creature == m_localPlayer && !m_localPlayer->isKnown())
                m_localPlayer->setKnown(true);
        }
        return creature;
    }

    CreaturePtr creature;
    // ANGULO D (diagnostico): o creatureType e lido DUAS vezes no registro deste
    // fork -- uma ANTES do nome (decide a CLASSE C++: Player/Monster/Npc, e a
    // classe e o que isNpc() responde) e outra DEPOIS do emblem (vai para
    // setType()/m_type). Se as duas discordarem, um monstro pode virar objeto
    // Npc; com GameHideNpcNames ligado (v>=1036, aqui 1520) o
    // Creature::drawInformation NAO desenha a barra de vida dele
    // (creature.cpp:251), que e exatamente o sintoma "criatura sem barra de hp".
    // Guardado aqui porque o primeiro creatureType morre de escopo no bloco else.
    int ct1Dbg = -1;
    uint idDbg = 0;
    bool known = (type != Proto::UnknownCreature);
    // [ANGULO-A] marca d'agua para a rede final la embaixo: se sairmos com
    // creature == nullptr sem que nenhum dos tres motivos conhecidos tenha
    // logado, existe um quarto caminho.
    const int nullLoggedBefore = s_sdCreNullKnown + s_sdCreNullBadType + s_sdCreNullTurn;
    if (type == Proto::OutdatedCreature || type == Proto::UnknownCreature) {
        if (known) {
            uint id = msg->getU32();
            NDBG("      Outdated: id=" << id << " unread=" << msg->getUnreadSize());
            creature = sdCriaturaPorId(id);
            if (!creature) {
                // [ANGULO-A] motivo 1 de retorno NULO: marcador 0x62 (known) e a
                // criatura nao esta em m_knownCreatures. Os bytes do registro SAO
                // consumidos abaixo (o bloco comum roda de qualquer jeito), entao
                // o stream NAO desalinha -- a criatura simplesmente some do tile.
                s_sdCreNullKnown++;
                g_logger.traceError("server said that a creature is known, but it's not");
                MIRACLE_THROTTLE_LOG(stdext::format(
                    "[CRE-NULL] motivo=known0x62 id=%u (bytes consumidos: SIM)", (unsigned)id));

                // [KNOWN-FIX] A CAUSA DO MONSTRO INVISIVEL.
                //
                // Deixar `creature` nulo aqui faz setTileDescription DESCARTAR a
                // entrada ("if (!thing) continue"), e a pilha do tile fica CURTA.
                // Como o 0x6D/0x6C/0x6B enderecam por (posicao, stackpos), todo
                // indice citado depois vem deslocado -- medido nesta sessao:
                // known0x62=853 dropadas e offset(servidor-client)={1:626 2:130
                // 3:60}, com miss=10603 e wrongKind=2216. O efeito na tela e
                // exatamente o relatado: monstro que bate sem aparecer, corpo que
                // nao cai e criatura fantasma.
                //
                // Criar um substituto mantem a CONTAGEM certa, que e o que o
                // servidor conta. E nao fica em branco: os bytes seguintes deste
                // mesmo registro (direcao, outfit, luz, velocidade...) sao lidos
                // pelo bloco comum abaixo e aplicados NELE -- o 0x62 so nao traz
                // o nome. Ou seja, a criatura passa a aparecer com o visual certo.
                // [KNOWN-FIX] CLASSE CERTA, nao so o campo de tipo.
                //
                // Antes eu criava `new Creature` e chamava setType(). Nao bastava:
                // em creature.h o isMonster()/isNpc() sao virtuais que devolvem
                // true na SUBCLASSE (Monster/Npc), sem olhar m_type. Uma Creature
                // base responde isMonster()=false por construcao -- e o bot, que
                // mira por isso, ignorava a criatura recuperada (o "lobo que o
                // player nao ataca", confirmado no log: KNOWN-FIX + NOME-POR-LOOK
                // acertavam nome e visual, e mesmo assim ela nao entrava no alvo).
                //
                // O 0x62 nao manda creatureType (o servidor supoe que o client ja
                // sabe), entao escolho a subclasse pela faixa do id -- a mesma
                // regra que o proprio parser usa como fallback para protocolo <910.
                if (id >= Proto::PlayerStartId && id < Proto::PlayerEndId)
                    creature = PlayerPtr(new Player);
                else if (id >= Proto::MonsterStartId && id < Proto::MonsterEndId)
                    creature = MonsterPtr(new Monster);
                else
                    creature = NpcPtr(new Npc);
                creature->setId(id);
                creature->setName("");
                g_map.addCreature(creature);
                static int s_kfix = 0;
                if (++s_kfix <= 30 || (s_kfix % 200) == 0)
                    g_logger.error(stdext::format(
                        "[KNOWN-FIX] #%d id=%u era desconhecida no 0x62 -- criada para "
                        "manter a pilha alinhada", s_kfix, (unsigned)id));
            }
        } else {
            uint removeId = msg->getU32();
            uint id = msg->getU32();
            NDBG("      Unknown: removeId=" << removeId << " id=" << id << " unread=" << msg->getUnreadSize());
            if (id == removeId) {
                creature = sdCriaturaPorId(id);
            } else {
                g_map.removeCreatureById(removeId);

                // [DUP] A LOGICA QUE FALTAVA -- a origem do monstro congelado.
                //
                // O 0x61 significa "criatura que voce NAO conhece". Mas isso e o
                // que o SERVIDOR acha: quando a lista de conhecidas dele enche
                // (spawn denso -- exatamente as areas das screenshots), ele
                // despeja uma criatura AINDA VISIVEL para abrir vaga, e depois a
                // REINTRODUZ por 0x61. Neste ponto o client muitas vezes ainda
                // tem o objeto dela.
                //
                // O codigo criava um objeto NOVO para o mesmo id. O antigo
                // continuava ancorado no tile dele: vivo, hp=100 (nunca mais
                // recebe 0x8C), posicao valida, alvejavel -- e mudo para sempre,
                // porque m_knownCreatures[id] passou a apontar para o novo. E a
                // assinatura EXATA medida nos [QUADRADO]: congelada a 1 tile do
                // jogador, hp=100, sem nenhum pacote, sem loot, e o rastro dela
                // comecando "ja congelada" (o rastro e do objeto novo; o velho
                // nasceu em outra mensagem).
                //
                // Reusar o objeto elimina a duplicata na origem: o addThing
                // re-ancora e o guarda [B-DETACH] do Tile::addThing ja tira o
                // objeto do tile antigo. E o mesmo caminho do 0x62, so que
                // chegando por 0x61.
                creature = sdCriaturaPorId(id);
                if (creature) {
                    static int s_dup = 0;
                    if (++s_dup <= 40 || (s_dup % 100) == 0)
                        g_logger.error(stdext::format(
                            "[DUP] #%d 0x61 para id %u ('%s') que o client AINDA conhece "
                            "-> reusando o objeto (antes criava uma copia e a antiga "
                            "congelava no tile)",
                            s_dup, id, creature->getName().c_str()));
                }
            }

            // RubinOT nao manda esse byte; com ele o creatureType e comido.
            if (!rubinot && g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1252)
                msg->getU8();

            int creatureType;
            if (g_game.getProtocolVersion() >= 910)
                creatureType = msg->getU8();
            else {
                if (id >= Proto::PlayerStartId && id < Proto::PlayerEndId)
                    creatureType = Proto::CreatureTypePlayer;
                else if (id >= Proto::MonsterStartId && id < Proto::MonsterEndId)
                    creatureType = Proto::CreatureTypeMonster;
                else
                    creatureType = Proto::CreatureTypeNpc;
            }
            ct1Dbg = creatureType;   // ANGULO D
            idDbg = id;              // ANGULO D

            // O master do summon (ct=3) era lido DUAS VEZES no mesmo registro:
            // aqui e de novo depois do segundo byte de creatureType. No maximo
            // uma pode estar certa; com as duas, o primeiro summon no campo de
            // visao come 4 bytes a mais e desanda o stream inteiro. Mantida a
            // segunda (espelha o segundo creatureType, que este servidor
            // comprovadamente duplica). Nao ha summon em nenhuma captura ainda,
            // entao fica o aviso para conferir quando aparecer um.
            if (creatureType == Proto::CreatureTypeSummonOwn)
                g_logger.warning(stdext::format(
                    "[CRE] summon (ct=3) recebido -- leitura do master nao validada contra captura, "
                    "conferir alinhamento aqui se o mapa desandar (readPos=%d)", (int)msg->getReadPos()));

            std::string name = g_game.formatCreatureName(msg->getString());

            if (creature) {
                creature->setName(name);
            } else {
                if (id == m_localPlayer->getId())
                    creature = m_localPlayer;
                else if (creatureType == Proto::CreatureTypePlayer) {
                    // fixes a bug server side bug where GameInit is not sent and local player id is unknown
                    if (m_localPlayer->getId() == 0 && name == m_localPlayer->getName())
                        creature = m_localPlayer;
                    else
                        creature = PlayerPtr(new Player);
                } else if (creatureType == Proto::CreatureTypeMonster)
                    creature = MonsterPtr(new Monster);
                else if (creatureType == Proto::CreatureTypeNpc)
                    creature = NpcPtr(new Npc);
                else if (creatureType == Proto::CreatureTypeSummonOwn ||
                         creatureType == Proto::CreatureTypeSummonOther) {
                    // SummonOther (4) caia no else e ficava com creature nula:
                    // os 33 bytes eram consumidos (nao desincronizava), mas a
                    // criatura nunca entrava no mapa -- summon dos outros ficava
                    // invisivel. Tratado como monstro, igual ao summon proprio.
                    creature = MonsterPtr(new Monster);
                } else {
                    // [ANGULO-A] motivo 2 de retorno NULO: marcador 0x61 (unknown)
                    // com creatureType fora de 0..4. Os bytes do registro SAO
                    // consumidos (o bloco comum roda abaixo), entao o stream nao
                    // desalinha -- mas a criatura nunca entra em m_knownCreatures
                    // NEM em nenhum tile: e exatamente "monstro invisivel".
                    s_sdCreNullBadType++;
                    g_logger.traceError(stdext::format("creature type is invalid: %d", (int)creatureType));
                    MIRACLE_THROTTLE_LOG(stdext::format(
                        "[CRE-NULL] motivo=tipoInvalido0x61 id=%u ct=%d nome='%s' (bytes consumidos: SIM)",
                        (unsigned)id, (int)creatureType, name.c_str()));
                }

                if (creature) {
                    creature->setId(id);
                    creature->setName(name);

                    g_map.addCreature(creature);
                // [NASCE2] O NASCIMENTO, com o opcode que o pariu.
                //
                // As criaturas que congelam tem hp=100 e o servidor nunca as
                // reporta mortas -- enquanto 61 mortes fecham normalmente. Ou
                // seja sao COPIAS A MAIS, que so existem no client. O que nunca
                // foi medido e de onde elas vem: qual pacote as cria.
                //
                // O [nasce] antigo era falso positivo (disparava depois de todo
                // [mv], porque durante o movimento a criatura sai do tile antes
                // do setPosition). Este dispara so na CRIACAO de objeto novo, e
                // carrega o opcode em curso e o removeId que o 0x61 mandou
                // esquecer -- os dois candidatos para explicar a duplicata.
                {
                    static int s_n2 = 0;
                    if (++s_n2 <= 400 || (s_n2 % 100) == 0)
                        g_logger.error(stdext::format(
                            "[NASCE2] #%d id=%u '%s' criada por op=0x%02x m=%u",
                            s_n2, (unsigned)creature->getId(),
                            creature->getName().c_str(), g_ctxOpcode, s_msgCount));
                }
                }
            }
        }

        int healthPercent = msg->getU8();
        NDBG("      after id: hp%=" << healthPercent << " unread=" << msg->getUnreadSize());
        int8 manaPercent = -1;
        if (g_game.getFeature(Otc::GameCreaturesMana)) {
            if (msg->getU8() == 0x01) {
                manaPercent = msg->getU8();
            }
        }
        Otc::Direction direction = (Otc::Direction)msg->getU8();
        // [DIR-DBG] O usuario relata que ao entrar numa area/logar TODA criatura
        // aparece virada para o norte, e so acerta depois que ela anda. Registro
        // o valor cru lido aqui e os 4 bytes seguintes: se vier sempre 0 (Norte),
        // o byte esta sendo lido na posicao errada (o bloco de mana acima consome
        // 1-2 bytes condicionalmente e pode estar deslocando tudo).
        {
            static int s_dir = 0;
            if (++s_dir <= 40) {
                const std::string b = msg->getBuffer();
                const int cur = (int)b.size() - (int)msg->getUnreadSize();
                std::string hx;
                for (int k = cur; k < (int)b.size() && k < cur + 4; k++)
                    hx += stdext::format("%02x ", (int)(uint8)b[k]);
                g_logger.error(stdext::format("[DIR-DBG] #%d dir=%d mana=%d seguintes: %s",
                    s_dir, (int)direction, (int)g_game.getFeature(Otc::GameCreaturesMana), hx.c_str()));
            }
        }
        // [FORK-FIX 20/08] Este campo NAO e "string vazia + u8" para todos: a
        // getString() so existe para PLAYER (nome de guild -- vazio p/ quem nao
        // tem). Monstro/NPC nao mandam a string, so o u8. O codigo antigo lia
        // getString() sempre, e nos monstros os 2 bytes que vem ali (ff XX) eram
        // interpretados como tamanho 255 -> engolia 255 bytes de lixo, o
        // getThing seguinte lia id=0 e o pacote 0x4B do mapa inteiro morria
        // ("invalid thing id (0)"), deixando 90% dos tiles pretos.
        // Provado por 2 amostras (Winter Wolf, Penguin): registro de monstro
        // fecha em 29 bytes; o de player (Tiago) em 35 -- diferenca de 6 =
        // string+u8(-2) + vocation(-1) + player-skip3(-3), os dois ultimos ja
        // gateados em creatureType==Player. Falta gatear a string tambem.
        // [FORK-FIX 20/08] Campo fixo de 2 bytes (ff XX) logo apos a direction,
        // para TODAS as criaturas -- player, monstro e NPC. Nao e string de
        // guild (a ref antiga "Tiago" me enganou): medido em 4 registros reais
        // que fecham TODOS no marcador de fim de tile (00 00 00 ff):
        //   Penguin  (monstro): ff 01 -> lookType fa00=250, speed 56
        //   Winter Wolf        : ff 01 -> lookType 3400=52
        //   Polar Bear         : ff 00 -> lookType 2a00=42
        //   Rubiniku (player)  : ff 03 -> lookType 8300=131, cores 5f265e73,
        //                        vocation 11, player-skip3 000101
        // Ler getString aqui (o que eu tentei antes p/ player) lia ff 03 = 1023
        // e comia 7 KB de lixo. O que separa player de monstro e SO a cauda
        // (player-skip3, gateado por isPlayer mais abaixo), nao este campo.
        if (rubinot) {
            // [DIR-FIX] A DIRECAO REAL ESTA AQUI, nao no byte lido acima.
            //
            // Medido com [DIR-DBG] em 161 registros: o byte que o parser tratava
            // como direction veio 0 em TODOS (por isso toda criatura aparecia
            // virada para o norte ao chegar numa area ou logar), enquanto o
            // segundo byte deste par "ff XX" variava entre 0,1,2,3 -- exatamente
            // a faixa de Otc::Direction. Amostras: "ff 02", "ff 03", "ff 00",
            // "ff 01". O primeiro byte do par e o marcador fixo 0xff.
            const uint8 marcador = msg->getU8();
            const uint8 dirReal = msg->getU8();
            if (marcador == 0xff && dirReal <= Otc::West)
                direction = (Otc::Direction)dirReal;
        }
        NDBG("      before outfit: dir=" << (int)direction << " unread=" << msg->getUnreadSize());
        Outfit outfit = getOutfit(msg);
        if (rubinot) msg->skipBytes(3);                    // sempre 00 00 00
        NDBG("      after outfit unread=" << msg->getUnreadSize());

        Light light;
        light.intensity = msg->getU8();
        light.color = msg->getU8();

        int speed = msg->getU16();
        NDBG("      after light/speed: speed=" << speed << " unread=" << msg->getUnreadSize());
        // RubinOT: o byte logo depois do speed NAO e um u8 fixo -- e a CONTAGEM
        // de creature icons (Tibia 12.81+), seguida de N registros de 4 bytes
        //   [u8 icon][u8 category][u16 count]
        // Medido por fechamento em 438 registros de criatura de 0x6A das
        // capturas vivas (C:/dev/wire_s2c.bin redecifrado): 427 vem com
        // count=0 (1 byte, identico ao comportamento antigo) e 11 com count=1
        // (5 bytes). Nesses 11 o parser antigo terminava 4 bytes cedo, lia o
        // trailingName no lugar errado e derrubava a mensagem inteira.
        // Amostra: 'Legan' (sess_live/1.2.3.19_7192_46/msg_00065.bin) tem
        // count=1 + [02 01 00 00]; 'Slim Shady Sensei' tem [02 01 08 00].
        if (rubinot) {
            const int iconCount = msg->getU8();
            msg->skipBytes(4 * iconCount);
        } else if (g_game.getFeature(Otc::GameTibia12Protocol) && g_game.getProtocolVersion() >= 1240) {
            msg->getU8();
        }
        int skull = msg->getU8();
        int shield = msg->getU8();
        // [RUBINOT-2026-12] Novo u8 entre shield e emblem (presente em 0x61 e 0x62,
        // valores medidos 0x00 / 0x0b). Sem consumir este byte, o registro de
        // criatura ficava 1B atrasado: emblem caia em creatureType, mark=0xff e
        // vocation=0x0c..0x0f desalinhavam e o 0x4B abortava no primeiro player
        // com "invalid thing id (0)" deixando 2/3 do mapa preto.
        if (rubinot)
            msg->getU8();

        // emblem is sent only when the creature is not known
        int8 emblem = -1;
        int8 creatureType = -1;
        int8 icon = -1;
        bool unpass = true;
        uint8 mark;

        if (g_game.getFeature(Otc::GameCreatureEmblems) && !known)
            emblem = msg->getU8();

        // (Nao ha byte extra aqui: o registro ja fecha em 37 bytes para player e
        //  33 para npc, contando o u8 que o ramo GameTibia12Protocol/>=1240 le
        //  logo apos o speed. Medido por fechamento dos 8 andares em 252 tiles.)

        if (g_game.getFeature(Otc::GameThingMarks)) {
            creatureType = msg->getU8();
            if (g_game.getFeature(Otc::GameTibia12Protocol)) {
                if (creatureType == Proto::CreatureTypeSummonOwn)
                    msg->getU32(); // master
                if (g_game.getProtocolVersion() >= 1215 && creatureType == Proto::CreatureTypePlayer)
                    msg->getU8(); // vocation id
            }
        }

        // MIRACLE 7.4 FIX: getCreature's decompile (FUN_005927f0) reads a
        // creature-icon u8 gated on bit 0x400000 of word DAT_00e4833c — set on
        // Miracle. Without it every creature record under-reads 1 byte.
        if (g_game.getFeature(Otc::GameCreatureIcons) || g_game.getFeature(Otc::GameMiracleLoginLayout)) {
            icon = msg->getU8();

            // [FORGE] REVERTIDO EM 06/08 14:1x -- o "+u8 categoria +u16 contagem" era
            // ERRADO para este servidor. Prova no log da sessao 13:57:
            //   [FORGE] #2 icone=1 categoria=255 contagem=261   <- lixo
            //   [REGISTRO] npc 'Iskan' bytes=238                <- 0x62 tem ~54
            //   [MAPDESC] EOF/desync ... invalid id 1711103     <- mensagem desalinhada
            // O boosted deste servidor manda o icone como UM u8, sem cauda.
            // Ler 3 bytes a mais desalinhava a fileira de mapa inteira em que o
            // boosted chegava -- FABRICANDO criaturas congeladas. Fica so o log.
            if (icon != 0 && g_game.getFeature(Otc::GameRubinotProtocol)) {
                static int s_forge = 0;
                if (++s_forge <= 40 || (s_forge % 100) == 0)
                    g_logger.error(stdext::format(
                        "[FORGE] #%d criatura com icone=%d (sem bytes extras)", s_forge, icon));
            }

            // [SUMMON-MESTRE] (06/09/2026) A CAUSA DA FAIXA PRETA, provada byte a
            // byte no pacote 0x4B de 19:49:24 (log da VPS, linha 49148) contra o
            // .dat que esta em producao.
            //
            // Este byte -- que o codigo chama de "icon" -- e o TIPO REAL da
            // criatura. O u8 lido logo acima como creatureType vem 0 em TODO
            // registro medido (o [REGISTRO] do log diz "creatureType=0 (player)"
            // ate para 'Polar Bear' e 'Winter Wolf'); o tipo de verdade e este
            // aqui: 1 monstro (84x no log), 2 npc (3x), 0 jogador, e 3 = SUMMON.
            // Quando ele e 3, o servidor manda em seguida o u32 com o id do DONO
            // -- exatamente como o Canary faz em AddCreature:
            //     msg.addByte(creatureType);
            //     if (creatureType == CREATURETYPE_SUMMON_PLAYER)
            //         msg.add<uint32_t>(master->getID());
            //
            // Esses 4 bytes nunca eram consumidos aqui: a leitura existe no
            // ramo padrao (logo acima, junto do creatureType), mas gateada em
            // GameTibia12Protocol, que esta DESLIGADA neste servidor. Enquanto
            // ninguem tinha summon, nao aparecia. Bastou o Sorcerer Familiar
            // entrar no campo de visao para o mapa morrer.
            //
            // O estrago medido, no registro do 'Sorcerer Familiar' (dono
            // 'Mulf On Rubinot', id 0x100c9105, que estava no mesmo tile):
            //   - o stream fica 4 bytes atrasado;
            //   - o u16 do nome final e lido em cima de "ff 00" = 255;
            //   - 255 bytes de mapa sao engolidos como se fossem o nome;
            //   - o proximo id de item cai em 0x00612f00 (6369024, invalido) --
            //     que e EXATAMENTE o id que o log de producao reportou.
            // Reproduzido fora do jogo: sem estes 4 bytes o parse morre no
            // offset 3009 (o mesmo da producao); com eles, o andar segue limpo,
            // tile a tile, ate o fim do trecho capturado.
            if (icon == Proto::CreatureTypeSummonOwn &&
                g_game.getFeature(Otc::GameRubinotProtocol)) {
                const uint32 mestre = msg->getU32();
                static int s_sm = 0;
                if (++s_sm <= 20 || (s_sm % 100) == 0)
                    g_logger.error(stdext::format(
                        "[SUMMON-MESTRE] #%d summon de %u -- 4 bytes do dono consumidos",
                        s_sm, (unsigned)mestre));
            }
        }

        if (g_game.getFeature(Otc::GameThingMarks)) {
            mark = msg->getU8(); // mark
            if (g_game.getFeature(Otc::GameTibia12Protocol))
                msg->getU8(); // inspection?
            else
                msg->getU16(); // helpers?

            if (creature) {
                if (mark == 0xff)
                    creature->hideStaticSquare();
                else
                    creature->showStaticSquare(Color::from8bit(mark));
            }
        }

        // RubinOT: tres bytes so para player, antes do unpass (tamanho provado
        // por fechamento; semantica nao identificada).
        // [FORK-FIX 20/08] Gatear pelo OBJETO (creature->isPlayer()), NAO pelo
        // creatureType do GameThingMarks: esse ultimo vem 0 (=Player) tambem em
        // MONSTRO (medido no Penguin), o que disparava estes 3 bytes num monstro
        // e o desalinhava por 3. O vocation logo acima fica no ct do stream de
        // proposito -- la o byte existe para os dois (sao 1 byte, mantem o
        // alinhamento); aqui os 3 bytes sao mesmo so de player.
        if (rubinot && creature && creature->isPlayer())
            msg->skipBytes(3);

        // MIRACLE 7.4 FIX: getCreature's decompile (FUN_005927f0) reads the
        // unpass/walkthrough u8 when `clientVersion >= 800` — NOT >= 854.
        // The previous gate (>=854) skipped it on Miracle (v800), under-reading
        // every creature record by 1 byte and desyncing the whole floor.
        if (g_game.getProtocolVersion() >= 854 || g_game.getFeature(Otc::GameCreatureWalkthrough)
            || g_game.getFeature(Otc::GameMiracleLoginLayout))
            unpass = msg->getU8();

        // Miracle 7.4 delta (FUN_005927f0 common block tail): one extra flag
        // byte, then the creature name as a string at the very END. The name
        // is the only string in the record — there is no advertisement field.
        msg->getU8(); // walkThrough / unused flag
        std::string trailingName = g_game.formatCreatureName(msg->getString());

        // ---------------- ANGULO D: diagnostico de tipo/vida/outfit ------------
        // Tres perguntas, uma linha de log cada, todas com teto para nao afogar
        // o WASM. Sao SO medicao -- nenhuma decisao de parse depende disto.
        //  [D-tipo]  ct1 (que escolheu a classe) != ct2 (que vai para m_type),
        //            ou a classe C++ nao bate com a faixa de id do servidor.
        //            Monstro instanciado como Npc => sem barra de vida.
        //  [D-hp0]   registro de criatura chegando com vida 0 (o
        //            drawInformation devolve cedo e some com barra E nome).
        //  [D-inv]   outfit invisivel (lookType==0 e lookTypeEx==0): setOutfit
        //            descarta (isValidDatId(0) e falso) e m_outfit fica com o
        //            DEFAULT do construtor -- Outfit() usa categoria Creature e
        //            id 128 (outfit.cpp:36-42). Ou seja o efeito NAO e "sem
        //            sprite": a criatura e desenhada como um cidadao. Isto e o
        //            CONTRARIO do sintoma relatado, entao serve so para medir
        //            quantas criaturas invisiveis o servidor manda.
        {
            static int s_dtipo = 0, s_dhp0 = 0, s_dinv = 0;
            const uint cid = idDbg ? idDbg : (creature ? creature->getId() : 0);
            const char* cls = !creature ? "null"
                            : creature->isLocalPlayer() ? "LocalPlayer"
                            : creature->isPlayer() ? "Player"
                            : creature->isMonster() ? "Monster"
                            : creature->isNpc() ? "Npc" : "Creature";
            const bool idFaixaMonstro = (cid >= Proto::MonsterStartId && cid < Proto::MonsterEndId);
            const bool classeNpc = (creature && creature->isNpc());
            if (s_dtipo < 60 && ((ct1Dbg != -1 && creatureType != -1 && ct1Dbg != (int)creatureType)
                                 || (classeNpc && idFaixaMonstro))) {
                s_dtipo++;
                g_logger.info(stdext::format(
                    "[D-tipo] '%s' id=%u marcador=0x%02x ct1=%d ct2=%d classe=%s idFaixaMonstro=%d"
                    " -> Npc esconde a barra de vida (GameHideNpcNames)",
                    (trailingName.empty() ? (creature ? creature->getName() : std::string("?")) : trailingName),
                    (unsigned)cid, type, ct1Dbg, (int)creatureType, cls, (int)idFaixaMonstro));
            }
            if (s_dhp0 < 60 && healthPercent == 0) {
                s_dhp0++;
                g_logger.info(stdext::format(
                    "[D-hp0] registro com vida 0: '%s' id=%u marcador=0x%02x classe=%s lookType=%d",
                    (trailingName.empty() ? (creature ? creature->getName() : std::string("?")) : trailingName),
                    (unsigned)cid, type, cls, (int)outfit.getId()));
            }
            if (s_dinv < 60 && outfit.getCategory() != ThingCategoryCreature && outfit.getAuxId() == 0) {
                s_dinv++;
                g_logger.info(stdext::format(
                    "[D-inv] outfit invisivel (lookType=0/lookTypeEx=0 -> desenha o outfit 128): '%s' id=%u classe=%s hp=%d",
                    (trailingName.empty() ? (creature ? creature->getName() : std::string("?")) : trailingName),
                    (unsigned)cid, cls, healthPercent));
            }
        }
        // ----------------------------------------------------------------------

        if (g_game.getFeature(Otc::GameRubinotProtocol)) {
            static int s_regN[8] = {0};
            const int t = (creatureType >= 0 && creatureType < 8) ? creatureType : 7;
            if (++s_regN[t] <= 6) {
                const int fim = (int)(msg->getReadPos() - msg->getHeaderPos());
                const std::string buf = msg->getBuffer();
                std::string hx;
                const int ini = std::max(0, s_regInicio - 4);
                for (int i = ini; i < fim && i < (int)buf.size() && hx.size() < 300; ++i)
                    hx += stdext::format("%02x ", (uint8)(unsigned char)buf[i]);
                g_logger.error(stdext::format(
                    "[REGISTRO] #%d creatureType=%d (%s) marcador=0x%02x bytes=%d dir=%d hp=%d nome='%s' | %s",
                    s_regN[t], creatureType,
                    creatureType == 0 ? "player" : creatureType == 1 ? "MONSTRO" :
                    creatureType == 2 ? "npc" : creatureType == 3 ? "SUMMON" : "outro",
                    (int)type, fim - s_regInicio, (int)direction, healthPercent,
                    (trailingName.empty() ? (creature ? creature->getName() : std::string("?")) : trailingName).c_str(),
                    hx.c_str()));
            }
        }

        if (creature) {
            creature->setHealthPercent(healthPercent);
            if (g_game.getFeature(Otc::GameCreaturesMana)) {
                creature->setManaPercent(manaPercent);
            }
            creature->setDirection(direction);
            creature->setOutfit(outfit);
            creature->setSpeed(speed);
            creature->setSkull(skull);
            creature->setShield(shield);
            creature->setPassable(!unpass);
            creature->setLight(light);
            if (!trailingName.empty())
                creature->setName(trailingName);

            if (emblem != -1)
                creature->setEmblem(emblem);

            if (creatureType != -1)
                creature->setType(creatureType);

            if (icon != -1)
                creature->setIcon(icon);

            if (creature == m_localPlayer && !m_localPlayer->isKnown())
                m_localPlayer->setKnown(true);
        }
    } else if (type == Proto::Creature) {
        uint id = msg->getU32();
        creature = sdCriaturaPorId(id);

        if (!creature) {
            // [ANGULO-A] motivo 3 de retorno NULO: marcador 0x63 (turn) dentro do
            // tile stream referenciando uma criatura que o client nao conhece.
            // Os bytes SAO consumidos (id u32 + dir u8 + unpass u8), entao nao
            // desalinha -- mas o tile fica sem a criatura. E o unico dos tres
            // motivos que PODE ocorrer no tile stream deste fork: o log de 1.8 MB
            // mostra o marcador 99 (0x63) 35 vezes no rastro [tt] das descricoes
            // de tile (contra 81 do 0x61 e 1 do 0x62).
            s_sdCreNullTurn++;
            g_logger.traceError("invalid creature");
            MIRACLE_THROTTLE_LOG(stdext::format(
                "[CRE-NULL] motivo=turn0x63 id=%u (bytes consumidos: SIM)", (unsigned)id));
        }

        Otc::Direction direction = (Otc::Direction)msg->getU8();
        if (creature) {
            if (creature != g_game.getLocalPlayer() || !g_game.isIgnoringServerDirection() || !g_game.getFeature(Otc::GameNewWalking)) {
                creature->turn(direction);
            }
        }

        if (g_game.getProtocolVersion() >= 953 || g_game.getFeature(Otc::GameCreatureDirectionPassable)) {
            bool unpass = msg->getU8();

            if (creature)
                creature->setPassable(!unpass);
        }

    } else {
        stdext::throw_exception("invalid creature opcode");
    }

    // [NOME-POR-LOOK] O 0x62 ("voce ja conhece esta criatura") manda id + outfit,
    // mas NAO manda o nome. Quando o KNOWN-FIX cria a criatura ali, ela nasce sem
    // nome -- e o bot, que mira por nome, nao a reconhece (foi o que o usuario
    // viu: monstro visivel, sem nome, ignorado pelo alvo).
    //
    // Nao ha base de monstros local neste port (getCreatureByLook nao tem o que
    // consultar), entao aprendo em runtime: toda criatura que chega COM nome
    // registra o par (lookType -> nome). Como num hunt o mesmo tipo aparece
    // varias vezes, a proxima que vier sem nome herda o certo. Nao inventa nada:
    // so reusa o nome que o proprio servidor ja mandou para aquele visual.
    if (creature) {
        static std::map<int, std::string> s_nomePorLook;
        const int look = (int)creature->getOutfit().getId();
        const std::string nome = creature->getName();
        if (look > 0) {
            if (!nome.empty()) {
                s_nomePorLook[look] = nome;
                g_things.setLookName(look, nome);   // cache por OUTFIT (nao e raceId)
            } else {
                const auto it = s_nomePorLook.find(look);
                if (it != s_nomePorLook.end()) {
                    creature->setName(it->second);
                    static int s_nl = 0;
                    if (++s_nl <= 30 || (s_nl % 200) == 0)
                        g_logger.error(stdext::format(
                            "[NOME-POR-LOOK] #%d id=%u sem nome no 0x62 -> '%s' (look=%d)",
                            s_nl, (unsigned)creature->getId(), it->second.c_str(), look));
                }
            }
        }
    }

    // [ANGULO-A] rede final: qualquer outro caminho que devolva NULO daqui cai
    // no 'if (!thing) continue' de setTileDescription e a criatura some sem
    // rastro. Se este contador subir e nenhum dos tres motivos acima subir,
    // existe um quarto caminho que ninguem mapeou.
    if (!creature &&
        (s_sdCreNullKnown + s_sdCreNullBadType + s_sdCreNullTurn) == nullLoggedBefore) {
        s_sdCreNullOther++;
        MIRACLE_THROTTLE_LOG(stdext::format(
            "[CRE-NULL] motivo=DESCONHECIDO marker=0x%x (known=%d ct1=%d id=%u)",
            type, (int)known, ct1Dbg, (unsigned)idDbg));
    }

    return creature;
}

// [EXTRAS-SCAN] (05/09/2026) ---------------------------------------------------
// O .dat local (01/08/2026) tem 19692 ids SEM NENHUM atributo (ex. 53751/53759,
// moveis de house). Para eles o layout do .dat manda consumir 0 bytes extras,
// mas o servidor (que roda o .dat de 29/08) mandou 3 (`01 00 00` = contagem/
// tier + serial vazia). Medido no log de 06/09 01:21 (Vidal Marx, house de
// Auroria): o client leu 0, viu `01 00 00 ff` e tomou como marcador de fim de
// tile (skip 1); o "tile" seguinte comecou em `d1 00 00 01` -> id 16777425 ->
// excecao no 0x4B -> faixa preta a direita do jogador (o andar morre ali).
//
// Ideia: o fluxo do tile tem assinatura forte -- cada coisa comeca com um u32
// que e marcador (>= 0xFF000000), criatura (0x61/0x62/0x63) ou id valido do
// .dat. Entao, para item em branco (ou quando o layout do .dat deixa o fluxo
// inconsistente), procura-se o k de bytes extras que deixa o fluxo consistente
// por SD_PROF coisas adiante. So altera o caminho normal quando ele ja esta
// quebrado ou o item nao tem atributo nenhum; o resto fica intacto.
//
// Limites: apos um marcador, lixo NAO refuta (pode ser o fim do andar: o
// proximo byte e opcode) -- vira "fraco". Varios k podem ser fortes quando
// convergem no mesmo marcador (no hex medido: k=3, k=6 e k=10); escolhe-se o
// menor k, e candidatos que SALTAM por cima de um marcador visto num k menor
// nem sao avaliados (no ultimo tile do andar o que vem apos o marcador e o
// opcode 0x4B seguinte; um k grande cairia dentro do andar seguinte). O bloco
// so roda DENTRO do laco de coisas do tile (s_sdEmFluxoDeTile): fora dele
// (0x6A/0x6B/0x6E/0x78...) o u32 seguinte e opcode e a premissa nao vale --
// a verificacao adversarial de 05/09 mostrou o scan engolindo um 0x6D e o 0x4B
// do login quando rodava em todo getItem. O fix REAL e atualizar o .dat/.spr
// do pacote com os do build atual do RubinOT (ver deploy/wasm/README.md).
static const int SD_EXTRAS_MAXK     = 24;  // candidatos no nivel do item
static const int SD_EXTRAS_MAXK_REC = 12;  // dentro da recursao (custo)
static const int SD_PROF            = 3;   // coisas adiante que precisam fechar
static const int SD_SCAN_LOG_MAX    = 400; // linhas de log de TROCA por sessao
static const int SD_SCAN_LOG_MANT   = 100; // linhas de log 'mantido'/'ok' por sessao

static bool sdSemAtributos(const ThingTypePtr& tt)
{
    // ThingType nao expoe a contagem; hasAttr e O(1) e a faixa e pequena.
    for (int a = 0; a < 256; ++a)
        if (tt->hasAttr((ThingAttr)a)) return false;
    return true;
}

// Quantos bytes o layout do .dat manda consumir para `tt` a partir de `pos`
// (posicao logo apos o id). Espelha o bloco rubinot do getItem. -1 = nao da
// para medir (eof no meio). Nao altera a posicao de leitura.
int ProtocolGame::sdExtrasPeloDat(const InputMessagePtr& msg, const ThingTypePtr& tt, int pos)
{
    const int save = msg->getReadPos();
    int n = -1;
    try {
        msg->setReadPos(pos);
        if (tt->hasAttr((ThingAttr)51)) msg->getU32();
        if (tt->isStackable() || tt->isFluidContainer() || tt->isSplash()) {
            msg->getU8();
        } else if (tt->isContainer()) {
            uint8 a = msg->getU8();
            if (a == 1 || a == 2) msg->getU32();
            else if (a == 9) { msg->getU32(); msg->getU32(); }
            uint8 b = msg->getU8(); if (b == 1) msg->getU8();
            uint8 c = msg->getU8(); if (c == 1) msg->getU32();
        } else if (tt->hasAttr((ThingAttr)46)) {
            msg->getU8();
        }
        if (tt->hasAttr((ThingAttr)47) || tt->hasAttr((ThingAttr)48) ||
            tt->hasAttr((ThingAttr)49) || tt->hasAttr((ThingAttr)50)) {
            msg->getU32(); msg->getU8();
        }
        if (tt->hasAttr((ThingAttr)44)) {
            // espelho SILENCIOSO do getOutfit (a sondagem cai em bytes arbitrarios;
            // getOutfit loga e consome a cota do [MONTARIA-INVALIDA])
            const int lookType = (g_game.getFeature(Otc::GameLooktypeU16) || g_game.getFeature(Otc::GameMiracleLoginLayout))
                ? (int)msg->getU16() : (int)msg->getU8();
            if (lookType != 0) {
                msg->getU8(); msg->getU8(); msg->getU8(); msg->getU8();
                if (g_game.getFeature(Otc::GamePlayerAddons) || g_game.getFeature(Otc::GameMiracleLoginLayout)) msg->getU8();
            } else {
                if (g_game.getFeature(Otc::GameRubinotProtocol)) msg->getU32(); else msg->getU16();
            }
            if (g_game.getFeature(Otc::GamePlayerMounts) || g_game.getFeature(Otc::GameMiracleLoginLayout)) {
                const int mount = msg->getU16();
                if (g_game.getFeature(Otc::GameRubinotProtocol) && mount != 0 && g_things.isValidDatId(mount, ThingCategoryCreature))
                    msg->skipBytes(4);
            }
            if (g_game.getFeature(Otc::GameWingsAndAura)) { msg->getU16(); msg->getU16(); }
            if (g_game.getFeature(Otc::GameOutfitShaders)) msg->getString();
            if (g_game.getFeature(Otc::GameHealthInfoBackground)) { msg->getU16(); msg->getU16(); }
            msg->skipBytes(3); msg->getU8(); msg->getU8();
        }
        if (tt->isPickupable()) msg->getString();
        if (tt->isGround()) { msg->getU32(); msg->getU16(); }
        n = msg->getReadPos() - pos;
    } catch (...) { n = -1; }
    msg->setReadPos(save);
    return n;
}

// 2 = forte (cada passo cai em marcador / id valido / criatura e o seguinte
// tambem fecha), 1 = fraco (nao da para refutar: marcador seguido de lixo,
// ou eof), 0 = invalido. Nao altera a posicao de leitura.
int ProtocolGame::sdForcaFluxo(const InputMessagePtr& msg, int pos, int prof)
{
    const int save = msg->getReadPos();
    const int fim = save + msg->getUnreadSize();
    const int inicio = save - msg->getReadSize();   // m_headerPos: peek e seguro em [inicio, fim-4]
    if (pos < inicio || pos + 4 > fim) return 1;
    msg->setReadPos(pos);
    const uint32 v = msg->peekU32();
    msg->setReadPos(save);
    if (v >= 0xFF000000) {
        if (prof <= 0) return 2;
        const int r = sdForcaFluxo(msg, pos + 4, prof - 1);
        return r == 0 ? 1 : 2;
    }
    if (v == Proto::UnknownCreature || v == Proto::OutdatedCreature || v == Proto::Creature)
        return 2;                 // registro de criatura e variavel: nao da para seguir
    if (v < 100 || !g_things.isValidDatId(v, ThingCategoryItem)) return 0;
    const ThingTypePtr& tt = g_things.getThingType(v, ThingCategoryItem);
    if (!tt || tt->isNull()) return 0;
    if (prof <= 0) return 2;
    if (sdSemAtributos(tt)) {
        int best = 0;
        for (int k = 0; k <= SD_EXTRAS_MAXK_REC && best < 2; ++k)
            best = std::max(best, sdForcaFluxo(msg, pos + 4 + k, prof - 1));
        return best;
    }
    const int n = sdExtrasPeloDat(msg, tt, pos + 4);
    if (n < 0) return 1;
    return sdForcaFluxo(msg, pos + 4 + n, prof - 1);
}

ItemPtr ProtocolGame::getItem(const InputMessagePtr& msg, int id, bool hasDescription)
{
    // Miracle FUN_00593cb0. Layout:
    //   u16 id, u8 flag22, u8 flag23,
    //   [u8 count        if stackable/chargeable],
    //   [u8, u8          if fluid container/splash],
    //   [u8, u32         if flag23 == 1  (animation)],
    //   u8 miscFlag,
    //   [u32, Position   if id in 0x26A9..0x26AE].
    const bool rubinot = g_game.getFeature(Otc::GameRubinotProtocol);
    if (id == 0) {
        if (rubinot) {
            // [SERIAL-RESYNC] Itens customizados do RubinOT carregam uma SERIAL
            // ASCII length-prefixed (ex "RBN-MALVERIA34-E1-ITEM-GD3ZP2?61581?..."),
            // lida por getString() so quando tt->isPickupable(). Medido no log: em
            // alguns itens o servidor MANDA a serial mas o .dat local nao marca o
            // item como pickupable -> a serial fica no stream e o proximo read de
            // id (u32) cai no length-prefix da string (0x42520031 = "1\0RB..." =
            // id lixo 1112670257), desandando o mapa inteiro -> TELA PRETA (o 0x4B
            // inicial nao tem try/catch). Recuperacao: se o id vier invalido E no
            // ponto atual houver uma string ASCII length-prefixed plausivel,
            // consome-a como serial orfã e re-le o id. So dispara no ERRO -- id
            // valido nunca entra no laco --, entao o caminho normal fica intacto.
            uint32 savePos = (uint32)msg->getReadPos();
            id = (int)msg->getU32();
            int guard = 0;
            while (Item::create(id)->getId() == 0 && guard++ < 16) {
                msg->setReadPos(savePos);
                // getReadBuffer e protected; uso getBuffer()+indice como o dump de
                // erro abaixo. idx = posicao de leitura atual no buffer (= savePos).
                const std::string buf = msg->getBuffer();
                const int idx = (int)buf.size() - (int)msg->getUnreadSize();
                bool ehSerial = (idx >= 0 && idx + 2 <= (int)buf.size());
                uint16 slen = 0;
                if (ehSerial) {
                    slen = (uint16)((uint8)buf[idx] | ((uint16)(uint8)buf[idx + 1] << 8));
                    ehSerial = (slen >= 2 && slen <= 128 &&
                                idx + 2 + (int)slen + 4 <= (int)buf.size());
                }
                for (int i = 0; ehSerial && i < (int)slen; i++) {
                    const uint8 c = (uint8)buf[idx + 2 + i];
                    if (c < 0x20 || c > 0x7e) ehSerial = false;    // nao-ASCII: nao e serial
                }
                if (!ehSerial) {
                    // [SERIAL-SCAN] (05/09/2026) O caso direto acima so pega serial
                    // EXATAMENTE na posicao atual. Medido no hex de uma faixa preta
                    // parcial (segmento de UMA linha): entre o id do item e o u16 do
                    // tamanho da serial ha bytes que VARIAM por tipo de item -- `00 00
                    // 00` nos ids 2469/2473, zero em outros -- sao campos que o .dat
                    // local nao previu. O u16 na posicao atual virava `00 00`, slen=0,
                    // e o codigo desistia; o id lixo 1778384897 = 0x6A000001 era a
                    // cauda do item + o proximo opcode 0x6A ja engolido.
                    // A serial tem assinatura FIXA: [u16 len 47..49][R][B][N][-]. Entao
                    // varre poucos bytes adiante por ela em vez de exigir adjacencia.
                    // Achou: pula os extras, consome a serial e re-le o id. E LOGA
                    // quantos bytes pulou por id -- e isso que vai ensinar o layout
                    // real de cada tipo para um fix exato depois. Nao achou: estoura
                    // como antes (nada muda no caminho ja existente).
                    int achou = -1; uint16 slenScan = 0;
                    for (int k = 1; k <= 12 && idx + k + 6 <= (int)buf.size(); k++) {
                        const uint16 l = (uint16)((uint8)buf[idx + k] | ((uint16)(uint8)buf[idx + k + 1] << 8));
                        if (l < 20 || l > 120 || idx + k + 2 + (int)l > (int)buf.size()) continue;
                        if (buf[idx + k + 2] == 'R' && buf[idx + k + 3] == 'B' &&
                            buf[idx + k + 4] == 'N' && buf[idx + k + 5] == '-') { achou = k; slenScan = l; break; }
                    }
                    if (achou < 0) { id = (int)msg->getU32(); break; } // deixa estourar como antes
                    msg->setReadPos(savePos + achou);
                    const std::string serialScan = msg->getString();
                    static int s_scan = 0;
                    if (++s_scan <= 60 || (s_scan % 200) == 0)
                        g_logger.error(stdext::format(
                            "[SERIAL-SCAN] #%d pulei %d byte(s) desalinhado(s) antes da serial (%d bytes) '%s' -- re-lendo id",
                            s_scan, achou, (int)slenScan, serialScan.substr(0, 48).c_str()));
                    savePos = (uint32)msg->getReadPos();
                    id = (int)msg->getU32();
                    continue;
                }
                const std::string serial = msg->getString();      // consome a serial orfã
                static int s_serialResync = 0;
                if (++s_serialResync <= 20 || (s_serialResync % 200) == 0)
                    g_logger.error(stdext::format(
                        "[SERIAL-RESYNC] #%d serial orfã consumida (%d bytes) '%s' -- re-lendo id",
                        s_serialResync, (int)serial.size(),
                        serial.substr(0, 48).c_str()));
                savePos = (uint32)msg->getReadPos();
                id = (int)msg->getU32();                           // re-le o id real
            }
        } else {
            id = (int)msg->getU16();
        }
    }
    NDBG("      getItem: id=" << id << " unread=" << msg->getUnreadSize());

    ItemPtr item = Item::create(id);
    if (item->getId() == 0) {
        // [CONT-ITEM-NOVO] -- ver o comentario longo antes de parseOpenContainer.
        // So dentro da lista de itens de um 0x6E: em qualquer outro getItem o u32
        // seguinte e opcode, nao id, e o lookahead nao teria significado.
        if (rubinot && s_contItensDepois >= 0) {
            const int k = sdExtrasDeItemDesconhecido(msg, s_contItensDepois);
            if (k >= 0) {
                msg->skipBytes(k);
                static std::set<int> s_jaLogado;
                if (s_jaLogado.insert(id).second)
                    g_logger.error(stdext::format(
                        "[CONT-ITEM-NOVO] id %d nao existe no .dat local (itens=%d): "
                        "pulei %d byte(s) de extras, o slot fica vazio e o container abre. "
                        "Fix real: re-extrair dat+spr do client nativo.",
                        id, (int)g_things.getThingTypes(ThingCategoryItem).size(), k));
                return nullptr;
            }
        }
        if (rubinot && s_sdEmFluxoDeTile) {
            const int pos0 = (int)msg->getReadPos();
            int melhorK = -1, melhorF = 0;
            for (int k = 0; k <= 16; ++k) {
                const int f = sdForcaFluxo(msg, pos0 + k, 3);
                if (f > melhorF) { melhorF = f; melhorK = k; }
                if (f == 2) break;
            }
            if (melhorF >= 2 && melhorK >= 0) {
                msg->setReadPos(pos0 + melhorK);
                static std::set<int> s_tileNovoLogado;
                if (s_tileNovoLogado.insert(id).second)
                    g_logger.error(stdext::format(
                        "[TILE-ITEM-NOVO] id %d nao existe no .dat local (itens=%d): "
                        "pulei %d byte(s) de extras, item invisivel no mapa. "
                        "Fix real: re-extrair dat+spr do client nativo.",
                        id, (int)g_things.getThingTypes(ThingCategoryItem).size(), melhorK));
                return nullptr;
            }
        }
        // Despeja os bytes ANTES e DEPOIS do id: um id lixo aqui significa que
        // o desalinhamento comecou algumas dezenas de bytes atras, entao o
        // contexto anterior e o que importa. O caminho do 0x4B (mapa inicial)
        // nao tem try/catch, entao sem isto nao ha como ver os bytes.
        std::string hx;
        {
            const std::string buf = msg->getBuffer();
            int cur = (int)buf.size() - (int)msg->getUnreadSize();
            // Janela larga: quando um item desconhecido desalinha, a divergencia
            // costuma comecar bem antes do ponto onde o id sai invalido.
            int from = std::max<int>(0, cur - 220);
            int to = std::min<int>((int)buf.size(), cur + 40);
            for (int i = from; i < to; i++) {
                if (i == cur - 4) hx += "|ID>";
                hx += stdext::format("%02x", (int)(uint8)buf[i]);
            }
        }
        stdext::throw_exception(stdext::format(
            "unable to create item with invalid id %d (isValidDatId=%d thingtypes=%d clientId=%u) hex:%s",
            id, (int)g_things.isValidDatId((uint32)id, ThingCategoryItem),
            (int)g_things.getThingTypes(ThingCategoryItem).size(),
            (unsigned)item->getClientId(), hx.c_str()));
    }

    // RubinOT: campos extras por item, na ordem exata de FUN_14055c350 do
    // rubinot_dx.exe. Validado contra 1764 tiles reais (442 grounds) -- todos os
    // andares fecham em exatamente 252 tiles, sem sobra de bytes.
    if (rubinot) {
        const ThingTypePtr& tt = g_things.getThingType(id, ThingCategoryItem);
        const uint32 dbgStart = msg->getReadPos();
        // atributo 51: u32 (clientVersion > 1320; o nosso e 1520)
        if (tt->hasAttr((ThingAttr)51))
            msg->getU32();
        // os tres primeiros ramos sao mutuamente exclusivos
        if (tt->isStackable() || tt->isFluidContainer() || tt->isSplash()) {
            item->setCountOrSubType(msg->getU8());   // GameCountU16 esta OFF
        } else if (tt->isContainer()) {              // bloco de quickloot
            uint8 a = msg->getU8();
            if (a == 1 || a == 2) msg->getU32();
            else if (a == 9) { msg->getU32(); msg->getU32(); }
            uint8 b = msg->getU8(); if (b == 1) msg->getU8();
            uint8 c = msg->getU8(); if (c == 1) msg->getU32();
        } else if (tt->hasAttr((ThingAttr)46)) {
            msg->getU8();                            // tier / upgrade classification
        }
        // Atributos 47/48/49/50 = tier / upgrade classification: u32 + u8.
        // Indice do atributo no binario = (offset - 0x38)/0x40; o bloco fica em
        // FUN_14055c350 (0xbf8/0xc38/0xc78/0xcb8), gated em clientVersion >= 1290.
        // Sem isso o item 9019 (attr 50) comia 5 bytes a menos e derrubava o
        // andar inteiro -- so aparece no subterraneo, por isso passou batido.
        if (tt->hasAttr((ThingAttr)47) || tt->hasAttr((ThingAttr)48) ||
            tt->hasAttr((ThingAttr)49) || tt->hasAttr((ThingAttr)50)) {
            msg->getU32();
            msg->getU8();
        }
        // Atributo 44 = podium (exibidor de outfit). Antes so logava e NAO
        // consumia os bytes -- o stream desandava no primeiro podium no chao,
        // e como so 5 ids do .dat tem esse atributo (35973, 35974, 38707,
        // 42367, 42368) isso so aparecia em lugares especificos.
        //
        // Formato medido no unico exemplar capturado (item 38707, que nao tem
        // nenhum outro atributo que consuma bytes, entao a amostra isola o
        // bloco): 14 bytes entre o id e o marcador de fim de tile --
        //   30 04 | 15 69 01 00 00 | 00 00 00 | 00 00 | 02 | 00
        //   outfit(9: lookType u16 + 5 cores + mount u16) + 3 + dir + visivel
        // O padding de 3 e o mesmo que o RubinOT poe depois do outfit em
        // getCreature. Nenhum podium COM mount foi observado ainda; se aparecer
        // e o mapa desandar, e aqui que se olha.
        //
        // ATENCAO: o bloco NAO tem tamanho fixo -- o outfit e 9 bytes quando
        // lookType != 0 e 8 quando lookType == 0 (lookType u16 + lookTypeEx u32
        // + mount u16, ver getOutfit). O unico podium capturado (id 38707) tem
        // lookType 0x0430, entao esse caminho ainda nao foi exercitado com
        // podium vazio; getOutfit ja trata os dois casos.
        if (tt->hasAttr((ThingAttr)44)) {
            getOutfit(msg);
            msg->skipBytes(3);
            msg->getU8();   // direcao
            msg->getU8();   // visivel
        }

        if (tt->isPickupable())
            msg->getString();                        // serial do item (quase sempre vazio)
        if (tt->isGround()) {
            msg->getU32();   // NAO e groundSpeed (0 em 1148/1148 amostras)
            msg->getU16();   // sub-item id (0 em todas as amostras)
        }
        // [EXTRAS-SCAN] -- ver o comentario antes do getItem. dbgStart = logo apos o id.
        // So dentro do laco de coisas do tile (SdGuardaTile em setTileDescription).
        if (s_sdEmFluxoDeTile) {
            const int posAposId = (int)dbgStart;
            const int nDat = msg->getReadPos() - posAposId;
            const int fim = msg->getReadPos() + msg->getUnreadSize();
            const bool emBranco = sdSemAtributos(tt);
            const int forcaDat = sdForcaFluxo(msg, posAposId + nDat, SD_PROF);
            static int s_scanTrocas = 0, s_scanMantidos = 0;
            static std::set<int> s_brancoVisto;
            if (emBranco && forcaDat == 2 && s_brancoVisto.insert(id).second && s_scanMantidos < SD_SCAN_LOG_MANT) {
                s_scanMantidos++;
                g_logger.error(stdext::format("[EXTRAS-SCAN] id=%d em branco no .dat: 0 bytes fecha o fluxo (ok)", id));
            }
            if ((emBranco && forcaDat < 2) || (!emBranco && forcaDat == 0)) {
                const std::string buf = msg->getBuffer();
                const int base = posAposId - (msg->getReadPos() - msg->getReadSize()); // indice em buf
                std::vector<int> cands;
                for (int k = 0; k <= SD_EXTRAS_MAXK; ++k) cands.push_back(k);
                for (int j = 0; j <= 8; ++j) {   // serial 'RBN-' proxima: candidato que salta sobre ela
                    const int i = base + j;
                    if (i < 0 || i + 6 > (int)buf.size()) break;
                    const int slen = (uint8)buf[i] | ((uint8)buf[i + 1] << 8);
                    if (slen >= 20 && slen <= 120 && i + 2 + slen <= (int)buf.size() &&
                        buf[i + 2] == 'R' && buf[i + 3] == 'B' && buf[i + 4] == 'N' && buf[i + 5] == '-')
                        cands.push_back(j + 2 + slen);
                }
                std::sort(cands.begin(), cands.end());
                int melhorK = -1, melhorForca = 0, nFortes = 0, limiteMarcador = INT_MAX;
                for (size_t ci = 0; ci < cands.size(); ++ci) {
                    const int k = cands[ci];
                    if (k >= limiteMarcador) break;            // saltaria por cima de um marcador
                    if (posAposId + k + 4 > fim) break;         // eof nao e prova de nada
                    const uint32 v = (uint32)(uint8)buf[base + k] | ((uint32)(uint8)buf[base + k + 1] << 8) |
                                     ((uint32)(uint8)buf[base + k + 2] << 16) | ((uint32)(uint8)buf[base + k + 3] << 24);
                    if (v >= 0xFF000000 && limiteMarcador == INT_MAX) limiteMarcador = k + 4;
                    const int f = sdForcaFluxo(msg, posAposId + k, SD_PROF);
                    if (f == 2) nFortes++;
                    if (f > melhorForca) { melhorForca = f; melhorK = k; }
                }
                // Forte sempre vale. Fraco (marcador + lixo = fim do andar) so para item em
                // branco cujo layout do .dat da fluxo INVALIDO -- ai nao ha nada melhor.
                const bool troca = melhorK >= 0 && melhorK != nDat &&
                    (melhorForca == 2 || (emBranco && melhorForca == 1 && forcaDat == 0));
                if (troca) {
                    std::string hx;
                    for (int i = 0; i < std::min(melhorK, 16) && base + i < (int)buf.size(); ++i)
                        hx += stdext::format("%02x ", (int)(uint8)buf[base + i]);
                    msg->setReadPos(posAposId + melhorK);
                    if (s_scanTrocas < SD_SCAN_LOG_MAX) {
                        s_scanTrocas++;
                        g_logger.error(stdext::format(
                            "[EXTRAS-SCAN] id=%d %s: .dat=%d bytes (forca %d) -> %d bytes (forca %d, %d fortes) extras=[%s]",
                            id, emBranco ? "EM BRANCO" : "com atributos", nDat, forcaDat, melhorK, melhorForca, nFortes, hx.c_str()));
                    }
                } else if (s_scanMantidos < SD_SCAN_LOG_MANT) {
                    s_scanMantidos++;
                    g_logger.error(stdext::format(
                        "[EXTRAS-SCAN] id=%d %s: .dat=%d bytes (forca %d) mantido; melhor alternativa k=%d forca %d",
                        id, emBranco ? "EM BRANCO" : "com atributos", nDat, forcaDat, melhorK, melhorForca));
                }
            }
        }
        return item;
    }

    uint8_t flag22 = msg->getU8();
    uint8_t flag23 = msg->getU8();
    NDBG("      item flags: " << (int)flag22 << "," << (int)flag23 << " unread=" << msg->getUnreadSize());

    // MIRACLE getItem count/subtype + extra-field — rewritten 1:1 from decompile
    // FUN_00593cb0 (and helpers FUN_0049adc0 / FUN_0049ae00). The count byte is
    // NOT gated on isStackable; it gates on the ThingType sprite-index array
    // (m_spritesIndex): its element count and whether slots 5/10/11/43 hold a
    // non-zero sprite. The old isStackable/fluid heuristic mis-sized items and
    // desynced the tile stream ("too many things" → 256-thing loop).
    (void)hasDescription;
    const ThingTypePtr& tt = g_things.getThingType(id, ThingCategoryItem);

    // MIRACLE proto48: count/subtype gate — 1:1 from the V2.07 decompile
    // (FUN_0057c890, lines 85-108). The gate reads the ThingType ATTRIBUTE
    // vector, not the sprite array:
    //   if (!stackable && flag22 != 1) { if (fluid||splash) getU8(); }   // always u8
    //   else                          { GameCountU16 ? getU16() : getU8(); }
    // i.e. stackable OR flag22==1 -> u16/u8 count; fluid/splash -> u8; else none.
    // (The old sprite-index heuristic mis-sized ~1525 walls/decorations and
    //  desynced the floor stream.)
    const bool stackable = tt && tt->isStackable();
    if (!stackable && flag22 != 1) {
        if (tt && (tt->isFluidContainer() || tt->isSplash()))
            item->setCountOrSubType(msg->getU8());
    } else {
        item->setCountOrSubType(g_game.getFeature(Otc::GameCountU16) ? msg->getU16() : msg->getU8());
    }

    // NOTE: the 2-byte "extra" field (decompile LAB_0057ca13) is gated on
    // ThingType ATTRIBUTE #43 (a Miracle-custom PKP1 attribute), NOT the sprite
    // array. No item in the 7.4 dat carries attribute 43, so it NEVER fires on
    // this content — the old `spriteCount>43 && sprAt(43)` check was wrong (it
    // fired for large animated items). Removed.

    if (flag23 == 1) {
        msg->getU8();  // animation phase flag
        msg->getU32(); // animation data
    }

    msg->getU8(); // misc flag

    if (id >= 0x26A9 && id <= 0x26AE) {
        msg->getU32();
        getPosition(msg);
    }

    return item;
}

StaticTextPtr ProtocolGame::getStaticText(const InputMessagePtr& msg, int id)
{
    int colorByte = msg->getU8();
    Color color = Color::from8bit(colorByte);
    std::string fontName = msg->getString();
    std::string text = msg->getString();
    StaticTextPtr staticText = StaticTextPtr(new StaticText);
    staticText->setText(text);
    staticText->setFont(fontName);
    staticText->setColor(color);
    return staticText;
}

Position ProtocolGame::getPosition(const InputMessagePtr& msg)
{
    uint16 x = msg->getU16();
    uint16 y = msg->getU16();
    uint8 z = msg->getU8();

    return Position(x, y, z);
}
