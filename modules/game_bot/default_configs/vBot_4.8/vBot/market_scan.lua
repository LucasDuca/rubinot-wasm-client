-- Varredura do market: le o preco de TODOS os itens marketaveis e manda para o
-- proxy, que guarda em disco e serve a pagina de consulta (/__market__).
--
-- SO LEITURA. O unico pacote que sai daqui e o browse (0xF5 action 3), que e o
-- mesmo que a janela do market manda quando o jogador clica num item. Nada de
-- 0xF6/0xF7/0xF8 (criar/cancelar/aceitar oferta) -- isto e um coletor de
-- precos, nao um negociador.
--
-- Pre-condicao: a sessao de market tem de estar ABERTA no servidor. Nao existe
-- opcode de cliente que abra o market; quem abre e o jogador, usando o depot
-- (o servidor empurra o 0xF6 MarketEnter). Se o personagem se afastar do depot
-- o servidor fecha a sessao (0xF7) e a varredura aborta sozinha.
setDefaultTab("Tools")

-- ---------------------------------------------------------------------------
-- Acesso ao modulo do market
-- ---------------------------------------------------------------------------
-- O sandbox do bot e uma tabela CRUA (executor.lua:21), sem __index para _G:
-- MarketAction, ThingAttrMarket, GamePlayerMarket etc. sao nil aqui dentro. O
-- env do game_market, por outro lado, tem metatable caindo no ambiente global,
-- entao ler as constantes por ele resolve tudo de uma vez.
local GM = modules.game_market
local Market = GM and GM.Market

-- Valores fixos como rede de seguranca: se um dia o game_market nao estiver
-- carregado, o script ainda descreve o wire correto em vez de mandar nil.
local ACAO_COMPRA = (GM and GM.MarketAction and GM.MarketAction.Buy) or 0
local ATTR_MARKET = (GM and GM.ThingAttrMarket) or 33         -- gamelib/thing.lua:41
local FEAT_MARKET = (GM and GM.GamePlayerMarket) or 17        -- gamelib/const.lua:101
local FEAT_RUBINOT = (GM and GM.GameRubinotProtocol) or 131   -- gamelib/const.lua:216
local OP_BROWSE = 245                                         -- 0xF5, gamelib/protocol.lua:196
-- Indice do campo "Imbuement Slots" nas 25 strings do 0xF8 deste fork. O 16 e
-- "Augments", nao "Imbuements" como diz a tabela do OTCv8 -- ver a tabela
-- MarketDetailNamesRubinot em modules/gamelib/market.lua.
local DESC_IMBUEMENT = 17

-- ---------------------------------------------------------------------------
-- Restauracao de grampo orfao
-- ---------------------------------------------------------------------------
-- Se o bot for recarregado (reload, troca de config, F5) no meio de uma
-- varredura, os handlers do market ficam apontando para closures de um sandbox
-- MORTO e a janela do market do jogador para de listar oferta ate o client
-- reiniciar. O backup mora numa chave do PROPRIO Market, entao a proxima carga
-- deste arquivo -- ja noutro sandbox -- consegue desfazer o estrago.
if Market and type(Market.__scanBackup) == "table" then
  local b = Market.__scanBackup
  Market.onMarketBrowse = b.browse
  Market.onMarketDetail = b.detail
  Market.onMarketLeave = b.leave
  Market.displayMessage = b.message
  Market.__scanBackup = nil
  warn("[market scan] handlers do market restaurados (varredura anterior morreu no meio)")
end

-- ---------------------------------------------------------------------------
-- Configuracao
-- ---------------------------------------------------------------------------
-- Intervalo conservador de proposito. Nao existe throttle de browse no client e
-- nao ha UMA SO recusa de market em 332 MB de log deste projeto: ninguem nunca
-- chegou perto do limite do servidor, ou seja o limite e DESCONHECIDO. 700 ms x
-- ~5430 itens da uns 63 min. Quem quiser baixar, baixa -- por conta e risco, e
-- observando se o servidor comeca a nao responder (o backoff avisa).
local PISO_INTERVALO = 200   -- abaixo disto e flood declarado, nao "agressivo"
local TETO_INTERVALO = 8000  -- teto do backoff automatico

if type(storage.marketScan) ~= "table" then
  storage.marketScan = {}
end
local cfg = storage.marketScan
-- CLAMP NA CARGA, nao so no campo da UI.
--
-- O piso do TextEdit nao protege: storage vem de storage/profile_N.json e o
-- config_transfer importa o arquivo inteiro, entao um config compartilhado
-- traz o valor de outra pessoa. E intervalo 0 nao e "rapido", e travamento:
-- schedule(0,...) insere com execution = agora, o executor satisfaz
-- "execution <= agora" na MESMA iteracao e o while nunca sai -- o client
-- congela mandando browse na velocidade da CPU.
cfg.intervalo = math.max(PISO_INTERVALO, tonumber(cfg.intervalo) or 700)
cfg.timeout   = math.max(1000, tonumber(cfg.timeout) or 4000)
cfg.lote      = math.max(1, math.floor(tonumber(cfg.lote) or 40))
if type(cfg.reaproveitarHoras) ~= "number" then cfg.reaproveitarHoras = 24 end
if type(cfg.limite) ~= "number" then cfg.limite = 0 end
if type(cfg.rotaIngest) ~= "string" then cfg.rotaIngest = "/__market__/ingest" end
if type(cfg.rotaEstado) ~= "string" then cfg.rotaEstado = "/__market__/estado" end



-- ---------------------------------------------------------------------------
-- Estado
-- ---------------------------------------------------------------------------
-- TOKEN DE GERACAO -- impede cadeias de schedule empilhadas.
--
-- Sem ele, parar e comecar de novo deixa o schedule antigo enfileirado: ele
-- dispara, ve escaneando==true e reagenda, criando uma SEGUNDA cadeia. O
-- ritmo dobra a cada ciclo parar/comecar (700 ms viram 350, depois 175...),
-- que anula justamente o controle de intervalo. Cada passo carrega a geracao
-- em que nasceu e desiste se ela nao for mais a corrente.
--
-- O mesmo token resolve o callback atrasado do POST /estado: em WASM o
-- Http::post ignora o timeout (fetch sem abort), entao a resposta pode chegar
-- depois de o usuario ja ter recomecado -- e comecar() rodando por cima de uma
-- varredura em andamento zera registros e orfana o pendente.
local geracao = 0
local intervaloAtual = cfg.intervalo   -- copia de sessao: o backoff mexe aqui, nao no storage
local escaneando = false
local iniciando = false     -- entre o clique e a resposta do /estado (POST assincrono)
local fila, pos = {}, 0
local pendente = nil        -- { id, nome, cat, enviadoEm, reg }
local registros = {}        -- itemId -> registro (fechados ainda nao enviados + o pendente)
local nFechados = 0
local faltantes = {}        -- ids que nao responderam, para o relatorio
local resumo = {}
local semRespostaSeguidas = 0
local recusas, ultimaRecusa = 0, nil
local sessao = ""
local origBrowse, origDetail, origLeave, origMessage = nil, nil, nil, nil

local lblStatus, btn, parar, destravarInicio  -- declarados antes: os callbacks se referenciam

local function zerarResumo()
  resumo = { itens = 0, semOferta = 0, timeouts = 0, comImbu = 0, semDetalhe = 0, enviados = 0 }
end
zerarResumo()

-- ---------------------------------------------------------------------------
-- Grampo dos handlers do market
-- ---------------------------------------------------------------------------
-- Por que grampear o SINAL e nao registrar um parser proprio do opcode:
-- ProtocolGame.registerOpcode aceita UM callback por opcode e da error() em
-- duplicata -- o game_market ja registrou o 249. Sobrescrever o campo funciona
-- porque marketprotocol.lua faz signalcall(Market.onMarketBrowse, ...), que le o
-- campo na hora da chamada.
--
-- Nota de runtime: modules.game_market.MarketProtocol NAO serve para enviar.
-- market.lua:22 faz runinsandbox('marketprotocol') e e ESSA segunda copia que
-- recebe updateProtocol() (market.lua:1034 chama protocol.initProtocol()). A
-- copia visivel em modules.game_market ficou com o upvalue `protocol` nil, e o
-- send() dela e um no-op silencioso. Por isso montamos o pacote na mao.

-- O discriminador tem de ser o PEDIDO CORRENTE, nao a existencia do registro.
--
-- registros[id] sobrevive ao fechamento ate o despejo do lote (padrao 40 itens).
-- Se o jogador clicar, durante a varredura, num item ja varrido e ainda nao
-- despejado, o handler achava o registro e retornava sem chamar o original --
-- entao updateOffers nunca rodava e a janela seguia mostrando as ofertas do item
-- ANTERIOR. Nao e "nao atualiza": e dado errado na tela.
local function aoBrowse(offers, offersType)
  local reg = escaneando and registros[offersType] or nil
  if reg then
    local cMin, cMax, cQtd, cN = nil, nil, 0, 0
    local vMin, vMax, vQtd, vN = nil, nil, 0, 0
    for _, o in ipairs(offers or {}) do
      local p = o.price or 0
      local q = o.amount or 0
      if o.type == ACAO_COMPRA then
        cN = cN + 1; cQtd = cQtd + q
        cMin = (cMin and math.min(cMin, p)) or p
        cMax = (cMax and math.max(cMax, p)) or p
      else
        vN = vN + 1; vQtd = vQtd + q
        vMin = (vMin and math.min(vMin, p)) or p
        vMax = (vMax and math.max(vMax, p)) or p
      end
    end

    -- O servidor tambem EMPURRA 0xF9 kind=3 com UMA oferta so, como atualizacao
    -- incremental de uma oferta do item selecionado -- nao e a lista completa.
    -- Ficar com a primeira resposta gravaria "1 oferta" no lugar do livro
    -- inteiro e o min/max sairia errado em silencio, que e o pior tipo de erro.
    -- Dentro da janela do item, fica valendo a resposta com MAIS ofertas.
    local total = cN + vN
    if reg.nOfertas == nil or total > reg.nOfertas then
      reg.nOfertas = total
      reg.compra = { n = cN, min = cMin, max = cMax, qtd = cQtd }
      reg.venda = { n = vN, min = vMin, max = vMax, qtd = vQtd }
    end
    reg.temBrowse = true
    -- So engole se for a resposta do pedido CORRENTE. Um registro ja fechado e
    -- ainda nao despejado nao pode fazer o handler engolir o clique do jogador:
    -- sem o original, updateOffers nao roda e a janela fica exibindo as ofertas
    -- do item anterior -- dado errado na tela, nao apenas desatualizado.
    if pendente ~= nil and pendente.id == offersType then return end
  end
  -- Qualquer resposta que NAO e do nosso pedido corrente (o jogador clicou num
  -- item, minhas ofertas, historico) segue para o handler original: a janela do
  -- market continua funcionando normalmente durante a varredura.
  if origBrowse then return origBrowse(offers, offersType) end
end

local function aoDetail(itemId, descriptions, purchaseStats, saleStats)
  local reg = escaneando and registros[itemId] or nil
  if reg then
    -- O detalhe vem DE GRACA junto do browse (o servidor manda 0xF8 e 0xF9 em
    -- resposta ao mesmo 0xF5 action 3), e e dele que sai a flag de imbuimento.
    -- Nao existe request separado de detalhe neste protocolo.
    local crus = {}
    for _, d in ipairs(descriptions or {}) do
      if type(d) == "table" and d[1] and d[2] then
        table.insert(crus, { d[1], tostring(d[2]) })
        if d[1] == DESC_IMBUEMENT then
          -- match("%d+") e nao tonumber direto porque o conteudo exato da string
          -- nao foi conferido no wire: pode vir "2", "2 slots" ou uma lista.
          local n = tonumber(string.match(tostring(d[2]), "%d+"))
          reg.imbuTxt = tostring(d[2])
          reg.imbu = (n or 0) > 0
        end
      end
    end
    -- Guardamos as 25 strings cruas: se o indice 17 estiver errado, da para
    -- remapear em cima do que ja foi coletado. Sem elas, seria preciso REVARRER
    -- os 5430 itens. O proxy guarda mas nao devolve isso na pagina.
    reg.det = crus
    -- Detalhe que chegou = ja sabemos responder "aceita imbuimento?". Sem
    -- detalhe o campo fica NIL de proposito (tri-estado: sim / nao / nao sei).
    if reg.imbu == nil then reg.imbu = false end
    reg.temDetalhe = true
    -- Mesma regra do aoBrowse: so engole o detalhe do pedido corrente, senao o
    -- updateDetails do jogador nunca roda (market.lua so testa selectedItem ~=
    -- nil, nunca o id -- entao ele preencheria com o detalhe do item errado).
    if pendente ~= nil and pendente.id == itemId then return end
  end
  if origDetail then return origDetail(itemId, descriptions, purchaseStats, saleStats) end
end

local function aoLeave()
  -- Capturado ANTES do parar(), que restaura os handlers e zera origLeave.
  local orig = origLeave
  if escaneando then
    parar("o market fechou (o servidor encerrou a sessao)")
  end
  if orig then return orig() end
end

local function aoMessage(message)
  local orig = origMessage
  if escaneando then
    -- Market.displayMessage abre um infoBox e chama :lock(). Numa rajada de
    -- recusa isso empilha modais TRAVADOS na tela e o usuario nao consegue nem
    -- clicar em Parar. Aqui o texto vira log e criterio de parada.
    recusas = recusas + 1
    ultimaRecusa = tostring(message)
    warn("[market scan] servidor recusou: " .. ultimaRecusa)
    if recusas >= 5 then
      parar("servidor recusando (" .. ultimaRecusa .. ")")
    end
    return
  end
  if orig then return orig(message) end
end

local function grampear()
  if origBrowse or not Market then return end
  origBrowse = Market.onMarketBrowse
  origDetail = Market.onMarketDetail
  origLeave = Market.onMarketLeave
  origMessage = Market.displayMessage
  -- Nunca sobrescrever um backup que ja exista: seria enterrar o handler de
  -- verdade debaixo de um grampo.
  if type(Market.__scanBackup) ~= "table" then
    Market.__scanBackup = { browse = origBrowse, detail = origDetail,
                            leave = origLeave, message = origMessage }
  end
  Market.onMarketBrowse = aoBrowse
  Market.onMarketDetail = aoDetail
  Market.onMarketLeave = aoLeave
  Market.displayMessage = aoMessage
end

local function desgrampear()
  if not Market or not origBrowse then return end
  Market.onMarketBrowse = origBrowse
  Market.onMarketDetail = origDetail
  Market.onMarketLeave = origLeave
  Market.displayMessage = origMessage
  Market.__scanBackup = nil
  origBrowse, origDetail, origLeave, origMessage = nil, nil, nil, nil
end

-- ---------------------------------------------------------------------------
-- Fila de itens
-- ---------------------------------------------------------------------------
-- A lista NAO vem do servidor: no fork o MarketEnter nao manda itens
-- (parseRubinotMarketEnter passa items = nil), ela sai do .dat. Usar
-- findThingTypeByAttr e nao o marketItems da UI porque marketItems so existe
-- depois que o market abriu E descarta categorias fora de 1..31.
local function montarFila()
  local lista = {}
  local vistos = {}
  local tipos = g_things.findThingTypeByAttr(ATTR_MARKET, 0) or {}
  for i = 1, #tipos do
    local tt = tipos[i]
    local id = tt:getId()
    local md = tt:getMarketData()
    -- 0xFFFE e 0xFFFF sao os sentinelas MarketRequest.MyOffers/MyHistory que o
    -- port poe em `var`. Hoje nenhum dos dois e marketavel neste .dat (conferido
    -- no dump), mas se um dia forem, a resposta deles seria indistinguivel de
    -- "minhas ofertas" e os precos entrariam no item errado.
    if md and md.name and #md.name > 0 and not vistos[id] and id ~= 65534 and id ~= 65535 then
      vistos[id] = true
      table.insert(lista, {
        id = id,
        nome = md.name,
        cat = md.category or 0,
        -- O byte de tier so vai no fio quando classification > 0 (989 itens).
        temTier = (tt.getClassification and tt:getClassification() or 0) > 0
      })
    end
  end
  -- Ordem por id deixa a varredura reproduzivel e faz o "retomar" ser previsivel.
  table.sort(lista, function(a, b) return a.id < b.id end)
  return lista
end

-- ---------------------------------------------------------------------------
-- Envio do pacote de browse
-- ---------------------------------------------------------------------------
-- Montado a mao: u8 245, u8 3 (action = browse de item), u32 itemId e o byte de
-- tier so quando o item tem classification. O id e o do .dat (thingType:getId()),
-- NUNCA marketData.tradeAs -- tradeAs e lido como u32 do .dat mas guardado em
-- uint16 no struct, entao os 48 ids acima de 65535 sairiam truncados.
local function enviarBrowse(item)
  local proto = g_game.getProtocolGame()
  if not proto then return false end
  local msg = OutputMessage.create()
  msg:addU8(OP_BROWSE)
  msg:addU8(3)
  msg:addU32(item.id)
  if item.temTier then
    msg:addU8(0)   -- so tier 0: nada no wire diz quais tiers existem por item
  end
  proto:send(msg)
  return true
end

-- ---------------------------------------------------------------------------
-- Envio ao proxy
-- ---------------------------------------------------------------------------
-- Em LOTES, nao no fim: uma varredura leva uma hora, e perder tudo porque a aba
-- morreu no minuto 55 seria caro demais. Cada lote e independente -- o proxy
-- funde por itemId.
-- Nota: no WASM so o POST funciona (Http::get nao tem ramo de emscripten e a
-- operacao nunca completa), por isso ate a consulta de estado e POST.
local function despejarLote(fim)
  local itens = {}
  for id, reg in pairs(registros) do
    if reg.fechado then
      table.insert(itens, {
        id = reg.id, tier = 0, nome = reg.nome, cat = reg.cat,
        imbu = reg.imbu, imbuTxt = reg.imbuTxt,
        compra = reg.compra, venda = reg.venda,
        det = reg.det
      })
      registros[id] = nil
    end
  end
  nFechados = 0
  if #itens == 0 and not fim then return end

  local corpo = {
    sessao = sessao,
    mundo = g_game.getWorldName(),
    personagem = g_game.getCharacterName(),
    feitos = resumo.itens + resumo.timeouts,
    total = #fila,
    fim = fim and true or false,
    itens = itens
  }
  resumo.enviados = resumo.enviados + #itens
  local ok = pcall(function()
    HTTP.postJSON(cfg.rotaIngest, corpo, function(res, err)
      if err then
        return warn("[market scan] proxy nao recebeu o lote: " .. tostring(err))
      end
      -- O proxy responde 200 mesmo em erro (no WASM um 400 chegaria aqui como
      -- sucesso), entao o erro vem no CORPO e e aqui que ele aparece.
      if type(res) == "table" and res.erro then
        warn("[market scan] proxy recusou o lote: " .. tostring(res.erro))
      end
    end)
  end)
  if not ok then
    warn("[market scan] HTTP.postJSON indisponivel neste build")
  end
end

-- ---------------------------------------------------------------------------
-- Laco da varredura
-- ---------------------------------------------------------------------------
local passo
local function agendar(g)
  schedule(intervaloAtual, function() passo(g) end)
end

local function fecharPendente()
  local reg = pendente.reg
  reg.fechado = true
  reg.compra = reg.compra or { n = 0 }
  reg.venda = reg.venda or { n = 0 }
  resumo.itens = resumo.itens + 1
  if (reg.compra.n or 0) == 0 and (reg.venda.n or 0) == 0 then
    resumo.semOferta = resumo.semOferta + 1
  end
  if reg.imbu == true then resumo.comImbu = resumo.comImbu + 1 end
  if not reg.temDetalhe then resumo.semDetalhe = resumo.semDetalhe + 1 end
  nFechados = nFechados + 1
  semRespostaSeguidas = 0
  pendente = nil
end

passo = function(g)
  -- Um passo de geracao antiga e de uma varredura que ja morreu: ignorar. Sem
  -- isto, parar/comecar deixa duas cadeias de schedule vivas e o intervalo cai
  -- pela metade a cada ciclo.
  if g ~= geracao or not escaneando then return end
  if not g_game.isOnline() then return parar("desconectado") end

  if pendente then
    -- Fecha assim que o BROWSE chega. O detalhe (0xF8) vem antes dele na mesma
    -- mensagem de rede, entao a essa altura ja foi registrado; esperar por ele
    -- separadamente so gastaria o timeout inteiro nos itens que nao tem detalhe.
    -- Se um dia a ordem inverter, o detalhe atrasado ainda alcanca o registro
    -- enquanto ele nao for despejado no lote.
    if pendente.reg.temBrowse then
      fecharPendente()
    elseif (now - pendente.enviadoEm) >= cfg.timeout and pendente.reg.temDetalhe then
      -- O 0xF8 (detalhe) chegou e o 0xF9 (livro de ofertas) nao. Isso e item que
      -- EXISTE e simplesmente nao tem oferta nenhuma -- nao e servidor mudo.
      -- Fechar em vez de descartar preserva a flag de imbuimento que ja chegou e,
      -- principalmente, nao incrementa semRespostaSeguidas: a fila e ordenada por
      -- id, entao itens sem oferta vem em blocos contiguos e o contador de abortos
      -- estouraria em poucos itens, parecendo que o servidor parou de responder.
      fecharPendente()
    elseif (now - pendente.enviadoEm) >= cfg.timeout then
      resumo.timeouts = resumo.timeouts + 1
      table.insert(faltantes, pendente.id)
      registros[pendente.id] = nil
      pendente = nil
      semRespostaSeguidas = semRespostaSeguidas + 1
      -- Backoff: o limite do servidor e desconhecido, entao a unica evidencia de
      -- que passamos dele e o silencio. Desacelerar, nunca acelerar sozinho.
      -- 25, nao 8: a fila e ordenada por id e qualquer faixa que o servidor nao
      -- reconheca como marketavel e contigua. Com 8 a varredura abortaria no
      -- primeiro bloco desses, parecendo defeito.
      if semRespostaSeguidas >= 25 then
        return parar("25 itens seguidos sem resposta")
      end
      -- Backoff so na SESSAO. Escrever em cfg gravaria no storage e o usuario
      -- voltaria na sessao seguinte com 8000 ms sem entender por que -- e o campo
      -- da UI mostraria o valor inflado como se fosse escolha dele.
      if semRespostaSeguidas % 3 == 0 and intervaloAtual < TETO_INTERVALO then
        intervaloAtual = math.min(intervaloAtual * 2, TETO_INTERVALO)
        warn("[market scan] sem resposta; intervalo subiu para " .. intervaloAtual .. "ms nesta sessao")
      end
    else
      return agendar(g)  -- ainda dentro da janela: espera, nao manda outro
    end
  end

  if nFechados >= cfg.lote then
    despejarLote(false)
  end

  pos = pos + 1
  if pos > #fila then return parar("concluido") end

  local item = fila[pos]
  local reg = {
    id = item.id, nome = item.nome, cat = item.cat,
    imbu = nil,          -- nil = o detalhe nunca chegou (tri-estado)
    nOfertas = nil, temBrowse = false, temDetalhe = false, fechado = false
  }
  registros[item.id] = reg
  pendente = { id = item.id, enviadoEm = now, reg = reg }

  if not enviarBrowse(item) then
    return parar("sem conexao com o servidor")
  end

  if lblStatus then
    lblStatus:setText(string.format("%d/%d  %s", pos, #fila, item.nome))
  end
  agendar(g)
end

-- ---------------------------------------------------------------------------
-- Parada (todos os caminhos passam por aqui)
-- ---------------------------------------------------------------------------
parar = function(motivo)
  if not escaneando then return end
  -- Invalida os schedules ja enfileirados: eles vao disparar mesmo assim, mas
  -- com geracao velha, e desistem sozinhos.
  geracao = geracao + 1
  escaneando = false
  pendente = nil
  -- Ordem importa: desgrampear primeiro, para que um erro no despejo do lote
  -- nao deixe os handlers do market presos.
  desgrampear()
  despejarLote(true)
  registros = {}
  if btn then btn:setText("Varrer market") end
  local txt = string.format("%s: %d itens, %d sem oferta, %d sem resposta",
                            motivo, resumo.itens, resumo.semOferta, resumo.timeouts)
  if lblStatus then lblStatus:setText(txt) end
  info("[market scan] " .. txt)
  if #faltantes > 0 then
    info("[market scan] " .. #faltantes .. " itens sem resposta; rode de novo para tentar so eles")
  end
end

-- ---------------------------------------------------------------------------
-- Inicio
-- ---------------------------------------------------------------------------
local function comecar(pular, pedido)
  iniciando = false
  -- Duas guardas contra o callback atrasado do POST /estado (em WASM o
  -- Http::post ignora o timeout, entao a resposta pode chegar depois de o
  -- usuario ja ter recomecado a varredura):
  --   1. se ja esta escaneando, este callback e de uma tentativa vencida;
  --   2. se a geracao mudou desde o pedido, a sessao que o originou morreu.
  -- Sem isso, comecar() rodava por cima de uma varredura em andamento: zerava
  -- registros, orfanava o pendente e abria uma segunda cadeia de schedule.
  if escaneando then return end
  if pedido ~= nil and pedido ~= geracao then return end
  local pulados = 0
  if pular then
    local nova = {}
    for _, item in ipairs(fila) do
      if pular[item.id .. ":0"] then
        pulados = pulados + 1
      else
        table.insert(nova, item)
      end
    end
    fila = nova
  end
  if #fila == 0 then
    if lblStatus then lblStatus:setText("nada a varrer (tudo ja coletado)") end
    return info("[market scan] nada a varrer: a coleta anterior ainda esta dentro da validade")
  end

  -- Corte de fila para o primeiro teste. O limite do servidor e DESCONHECIDO
  -- (nao ha throttle no client nem uma unica recusa de market no log historico),
  -- entao soltar 5430 pedidos de cara e apostar. Com 30 itens da para ver se
  -- responde e em quanto tempo, e o pior caso e um minuto perdido.
  if cfg.limite > 0 and #fila > cfg.limite then
    local corte = {}
    for i = 1, cfg.limite do corte[i] = fila[i] end
    fila = corte
  end

  pos = 0
  registros = {}
  nFechados = 0
  faltantes = {}
  semRespostaSeguidas = 0
  recusas, ultimaRecusa = 0, nil
  zerarResumo()
  sessao = tostring(os.time()) .. "-" .. tostring(math.random(1000, 9999))
  -- Nova geracao: qualquer schedule sobrevivente de uma varredura anterior
  -- morre sozinho ao disparar, em vez de virar uma segunda cadeia.
  geracao = geracao + 1
  intervaloAtual = cfg.intervalo   -- backoff da sessao passada nao contamina esta
  escaneando = true
  grampear()
  if btn then btn:setText("PARAR varredura") end
  info(string.format("[market scan] %d itens (%d ja coletados, pulados), ~%d min a %dms",
                     #fila, pulados, math.ceil(#fila * intervaloAtual / 60000), intervaloAtual))
  agendar(geracao)
end

local function iniciar()
  -- Entre o clique e a resposta do /estado o botao ainda diz "Varrer market":
  -- sem esta trava um duplo clique dispararia DUAS cadeias de schedule sobre a
  -- mesma fila, dobrando o ritmo de pacote sem ninguem pedir.
  if iniciando then return end
  if not Market then return warn("[market scan] modulo game_market nao carregado") end
  if not g_game.isOnline() then return warn("[market scan] offline") end
  if not g_game.getFeature(FEAT_MARKET) then
    return warn("[market scan] este servidor nao tem market")
  end
  if not g_game.getFeature(FEAT_RUBINOT) then
    -- O layout do pacote montado aqui e o do fork. Noutro protocolo o u32 de
    -- itemId sairia errado e o servidor desconectaria por pacote invalido.
    return warn("[market scan] so funciona no protocolo RubinOT")
  end
  -- Sem sessao de market aberta o servidor ignora todo browse e a varredura
  -- viraria uma hora de timeout. A janela aberta e o sinal mais barato de que a
  -- sessao existe (quem a abre e o depot, nunca o client).
  if not GM.marketWindow or GM.marketWindow:isHidden() then
    return warn("[market scan] abra o market no depot antes de varrer")
  end

  fila = montarFila()
  if #fila == 0 then
    return warn("[market scan] nenhum item com market data no .dat")
  end

  local horas = cfg.reaproveitarHoras or 0
  -- Carimbo da geracao no momento do pedido: se o usuario mexer (parar/comecar)
  -- antes de o proxy responder, o callback chega com carimbo velho e desiste.
  local pedido = geracao
  if horas <= 0 then
    return comecar(nil, pedido)
  end

  -- Retomar: pergunta ao proxy o que ele ja tem e fresco. Repetir browse de item
  -- ja coletado e exatamente o que inunda o servidor sem trazer nada.
  iniciando = true
  if lblStatus then lblStatus:setText("perguntando ao proxy o que ja foi coletado...") end
  schedule(15000, destravarInicio)
  local ok = pcall(function()
    HTTP.postJSON(cfg.rotaEstado, { mundo = g_game.getWorldName(), idadeMaxMs = horas * 3600000 },
      function(res, err)
        local pular = nil
        if err or type(res) ~= "table" or res.erro then
          warn("[market scan] proxy nao respondeu o estado; varrendo tudo")
        elseif type(res.chaves) == "table" then
          pular = {}
          for _, k in ipairs(res.chaves) do pular[k] = true end
        end
        comecar(pular, pedido)
      end)
  end)
  if not ok then
    warn("[market scan] HTTP indisponivel; varrendo tudo e sem enviar ao proxy")
    comecar(nil, pedido)
  end
end

-- Se o callback do /estado nunca chegar (proxy fora do ar e o fetch pendurado),
-- o botao ficaria travado em "iniciando" para sempre. Solta depois de 15s.
destravarInicio = function()
  if iniciando then
    iniciando = false
    if lblStatus then lblStatus:setText("proxy nao respondeu; clique de novo") end
    warn("[market scan] o proxy nao respondeu ao /estado")
  end
end

-- ---------------------------------------------------------------------------
-- UI (aba Tools)
-- ---------------------------------------------------------------------------
UI.Separator()
UI.Label("Market scan (precos de todos os itens):")
lblStatus = UI.Label("parado")

btn = UI.Button("Varrer market", function()
  if escaneando then
    return parar("parado pelo usuario")
  end
  iniciar()
end)

UI.Label("intervalo entre itens (ms):")
UI.TextEdit(tostring(cfg.intervalo), function(widget, text)
  -- Piso proposital. Sem ele um zero digitado sem querer viraria milhares de
  -- pacotes por segundo -- e o limite do servidor nao e conhecido.
  cfg.intervalo = math.max(PISO_INTERVALO, tonumber(text) or 700)
end)

UI.Label("limite de itens (0 = todos; use 30 no 1o teste):")
UI.TextEdit(tostring(cfg.limite), function(widget, text)
  cfg.limite = math.max(0, math.floor(tonumber(text) or 0))
end)

UI.Label("reaproveitar coleta de (horas, 0 = varrer tudo):")
UI.TextEdit(tostring(cfg.reaproveitarHoras), function(widget, text)
  cfg.reaproveitarHoras = math.max(0, tonumber(text) or 0)
end)

UI.Button("Abrir pagina de precos", function()
  info("[market scan] pagina: /__market__ (mesma porta deste client)")
  pcall(function() g_platform.openUrl("/__market__") end)
end)

UI.Separator()
