dailyRewardWindow = nil
confirmRewardWindow = nil
selectRewardWindow = nil

-- Constantes de tipo de recurso do 0xEE (onResourceBalance). O client oficial
-- as define em gamelib/const.lua; este fork nao tem nenhuma constante Resource*,
-- entao ficam locais ao mod. Valores conferidos contra o const.lua oficial.
ResourceReward = ResourceReward or 20
ResourceJokerReward = ResourceJokerReward or 21

-- Saldos por tipo, alimentados pelo 0xEE. Substitui
-- LocalPlayer:setResourceInfo/getResourceValue, que sao do client oficial e nao
-- existem neste fork -- mesma solucao ja adotada em modules/game_market.
local resourceBalances = {}

-- g_client nao existe neste fork (e do client oficial). A unica coisa usada dele
-- e setInputLockWidget, que prende o input num widget modal. Aproximado aqui com
-- grabKeyboard/ungrabKeyboard, que o fork tem. Local de proposito: sombreia o
-- nome so dentro deste arquivo, sem criar um global que possa colidir com outro
-- modulo (o mod roda com sandboxed: false).
local inputLockWidget = nil
local g_client = {
  setInputLockWidget = function(widget)
    if inputLockWidget and inputLockWidget ~= widget then
      -- Soltar pelo widget falha se ele ja foi destruido, e o pcall engolia o
      -- erro em silencio: o teclado ficava presto num ponteiro morto e nao dava
      -- mais para digitar no chat. Por isso o fallback pelo g_ui, que nao
      -- depende do widget existir.
      local ok = pcall(function() inputLockWidget:ungrabKeyboard() end)
      if not ok and g_ui and g_ui.resetKeyboardReceiver then
        pcall(function() g_ui.resetKeyboardReceiver() end)
      end
    end
    inputLockWidget = widget
    if widget then
      pcall(function() widget:grabKeyboard() end)
    elseif g_ui and g_ui.resetKeyboardReceiver then
      -- Soltando de vez: garante que o receptor volta para a raiz mesmo que o
      -- ungrab acima nao tenha tido efeito.
      pcall(function() g_ui.resetKeyboardReceiver() end)
    end
  end
}

-- As funcoes de ENVIO (openDailyReward / dailyRewardHistory /
-- dailyRewardConfirm) sao binds nativos agora -- ver Game::openDailyReward em
-- game.cpp e os opcodes em protocolcodes.h, lidos do binario oficial com IDA.
-- Os stubs de aviso que existiam aqui foram removidos por isso.

-- UIWidget:setFormatedText e do client oficial (interpreta marcacao tipo
-- <li>...</li>). Este fork tem setColoredText, que e outra coisa (marcacao de
-- COR, nao de estrutura) -- passar a marcacao do mod para ela nao renderiza
-- lista nenhuma. Shim: tira as tags e vira texto simples, uma linha por <li>.
if UIWidget and not UIWidget.setFormatedText then
  function UIWidget:setFormatedText(text)
    if type(text) ~= 'string' then
      self:setText(text and tostring(text) or '')
      return
    end
    local plain = text:gsub('<br%s*/?>', '\n')
                      :gsub('</li>', '\n')
                      :gsub('<li>', '- ')
                      :gsub('<[^>]->', '')
                      :gsub('\n+$', '')
    self:setText(plain)
  end
end

-- string.empty e uma extensao do corelib oficial (modules/corelib/string.lua la
-- define "return #str == 0"); este fork nao tem nenhuma extensao de string.
-- Aqui vai nil-safe de proposito: globalMessage comeca nil, e a versao oficial
-- estouraria no # ao inves de responder "vazio".
if not string.empty then
  function string.empty(str)
    return str == nil or #str == 0
  end
end

-- setStringColor: helper global do corelib oficial que monta o array plano
-- {texto1, cor1, texto2, cor2, ...} consumido por setColoredText. O
-- setColoredText DESTE fork (UIWidget::setColoredText, uiwidgettext.cpp:134) le
-- exatamente esse mesmo layout e ja faz o cast da cor a partir da string --
-- por isso nao preciso do tovar() que a versao oficial usa.
if not setStringColor then
  function setStringColor(t, text, color)
    table.insert(t, text)
    table.insert(t, color)
  end
end

-- UIWidget:setRichText tambem e do client oficial. Usado uma vez no mod, com
-- marcacao [color=#rrggbb]...[/color]. Traduzo para o array plano do
-- setColoredText em vez de descartar a cor.
if UIWidget and not UIWidget.setRichText then
  function UIWidget:setRichText(text)
    if type(text) ~= 'string' then
      self:setText(text and tostring(text) or '')
      return
    end
    local parts, pos, default = {}, 1, '#c0c0c0'
    while true do
      local s, e, color, inner = text:find('%[color=(#%x+)%](.-)%[/color%]', pos)
      if not s then break end
      if s > pos then setStringColor(parts, text:sub(pos, s - 1), default) end
      setStringColor(parts, inner, color)
      pos = e + 1
    end
    if pos <= #text then setStringColor(parts, text:sub(pos), default) end
    if #parts == 0 then
      self:setText(text)
    else
      self:setColoredText(parts)
    end
  end
end

-- freecap/maxcap sao helpers globais do gamelib oficial
-- (modules/gamelib/core/player.lua la). Este fork nao os tem, mas TEM os
-- metodos que eles envolvem (LocalPlayer:getFreeCapacity/getTotalCapacity,
-- ambos bindados em luafunctions_client.cpp), entao o shim e literal.
if not freecap then
  function freecap()
    local localPlayer = g_game.getLocalPlayer()
    return localPlayer and localPlayer:getFreeCapacity() or 0
  end
end
if not maxcap then
  function maxcap()
    local localPlayer = g_game.getLocalPlayer()
    return localPlayer and localPlayer:getTotalCapacity() or 0
  end
end

local instantTokens
local jokerTokens
local rewardAmount = 0
local totalOz = 0
local freeCap = 0
local globalMessage
local gameFromShrine

function init()
  dailyRewardWindow = g_ui.displayUI('dailyreward')
  dailyRewardWindow:hide()

  g_ui.importStyle('selectreward')
  g_ui.importStyle('simplereward')

  connect(g_game, {
    onGameEnd = offline,
    onDailyReward = onDailyReward,
    onOpenRewardWall = onOpenRewardWall,
    onDailyRewardHistory = onDailyRewardHistory,
    onResourceBalance = onResourceBalance,
  })

  connect(LocalPlayer, {
    onFreeCapacityChange = onFreeCapacityChange,
  })

  dailyRewardButton = modules.client_topmenu.addRightGameToggleButton(
    'dailyRewardButton', tr('Daily Reward'), '/images/topbuttons/dailyreward', show)
end

function terminate()
  stopRewardTimer()
  if dailyRewardButton then
    dailyRewardButton:destroy()
    dailyRewardButton = nil
  end
  disconnect(g_game, {
    onGameEnd = offline,
    onDailyReward = onDailyReward,
    onOpenRewardWall = onOpenRewardWall,
    onDailyRewardHistory = onDailyRewardHistory,
    onResourceBalance = onResourceBalance,
  })

  disconnect(LocalPlayer, {
    onFreeCapacityChange = onFreeCapacityChange,
  })

  dailyRewardWindow:destroy()

  if dailyRewardHistory then
    dailyRewardHistory:destroy()
    dailyRewardHistory = nil
  end

  if selectRewardWindow then
    g_client.setInputLockWidget(nil)
    selectRewardWindow:destroy()
    selectRewardWindow = nil
  end
  if confirmRewardWindow then
    g_client.setInputLockWidget(nil)
    confirmRewardWindow:destroy()
    confirmRewardWindow = nil
  end
end

function closeSelectReward()
  g_client.setInputLockWidget(nil)
  selectRewardWindow:destroy()
  selectRewardWindow = nil
  dailyRewardWindow:show(true)
  g_client.setInputLockWidget(dailyRewardWindow)
end

function closeDaily()
  dailyRewardWindow:hide()
  g_client.setInputLockWidget(nil)
  -- modules.game_sidebuttons e um modulo INTEIRO do client oficial que este fork
  -- nao tem (aqui os botoes ficam em client_topmenu / game_topbar). O botao
  -- "rewardWallDialog" nem existe, entao nao ha o que esconder -- so nao pode
  -- estourar ao fechar a janela.
  if modules.game_sidebuttons and modules.game_sidebuttons.setButtonVisible then
    modules.game_sidebuttons.setButtonVisible("rewardWallDialog", false)
  end
  if selectRewardWindow then
    selectRewardWindow:hide()
    g_client.setInputLockWidget(nil)
  end
  if confirmRewardWindow then
    confirmRewardWindow:hide()
  end
  if dailyRewardHistory then
    dailyRewardHistory:destroy()
    dailyRewardHistory = nil
  end

  -- Devolver o foco ao chat depois de fechar. game_console.getConsole() e
  -- recursiveFocus() sao do client oficial; aqui o game_console nao exporta
  -- getConsole e UIWidget nao tem recursiveFocus. Sem equivalente direto, e
  -- isto e cosmetico (so tira o foco da janela fechada) -- entao fica
  -- condicional em vez de estourar no fechamento.
  local console = modules.game_console
  if console and console.getConsole then
    local widget = console.getConsole()
    if widget and widget.recursiveFocus then
      widget:recursiveFocus(ActiveFocusReason)
    elseif widget and widget.focus then
      widget:focus()
    end
  end
end

function show()
  g_game.openDailyReward()
  g_client.setInputLockWidget(dailyRewardWindow)
end

function requestHistory()
  closeDaily()
  g_game.dailyRewardHistory()

end

-- Botao "store" do cabecalho. O @onClick inline do .otui roda FORA do chunk
-- deste arquivo, entao ele NAO enxerga o `local g_client` do topo -- era o
-- "dailyreward.otui:844: attempt to index global 'g_client' (a nil value)" que
-- se repetia no client_log a cada clique. Os outros handlers do mesmo .otui ja
-- usavam o padrao certo (modules.game_dailyreward.closeDaily()); este ficou
-- para tras.
--
-- Corrigir so o g_client moveria o erro uma chamada adiante: modules.game_store
-- e um modulo INTEIRO do client oficial que este fork nao tem (mesmo caso do
-- game_sidebuttons em closeDaily). g_game.openStore() e bind nativo e existe
-- (luafunctions_client.cpp), entao a abertura em si funciona -- so a navegacao
-- para a home da loja fica condicional.
function openStoreFromDaily()
  g_client.setInputLockWidget(nil)
  if dailyRewardWindow then
    dailyRewardWindow:hide()
  end
  g_game.openStore()
  local store = modules.game_store
  if store and store.Store and store.Store.openHome then
    store.Store:openHome()
  end
end

function offline()
  dailyRewardWindow:hide()
  g_client.setInputLockWidget(nil)
  if confirmRewardWindow then
    confirmRewardWindow:destroy()
    confirmRewardWindow = nil
  end
  if selectRewardWindow then
    selectRewardWindow:destroy()
    selectRewardWindow = nil
  end
end

-- Adaptador: o parser nativo (ProtocolGame::parseDailyReward em
-- protocolgameparse.cpp, verificado byte a byte contra 22 capturas reais)
-- manda g_game.onDailyReward(bundles, bonuses, maxBonuses) -- forma
-- diferente da que DailyReward:onDailyReward espera (freeRewards,
-- premiumRewards, descriptions). Os dois lados foram reverse-engineered
-- separadamente; em vez de reescrever o parser (arriscar reintroduzir o bug
-- do formato antigo), traduzimos aqui na borda.
--
-- Cada bundle chega como tabela 1-based (tupla C++ empurrada sem nome de
-- campo): {day, isPremium, type, itemsToSelect, items, bonusItems}, e vem
-- INTERCALADO (dia1-free, dia1-premium, dia2-free, ...). items = lista de
-- {itemId, name, weight}; bonusItems = lista de {kind, value}, kind 2 = prey
-- wildcards, kind 3 = xp boost em minutos.
function onDailyReward(bundles, bonuses, maxBonuses)
  local freeRewards, premiumRewards = {}, {}
  for _, bundle in ipairs(bundles) do
    local day, isPremium, rtype, amount, items, bonusItems =
      bundle[1], bundle[2], bundle[3], bundle[4], bundle[5], bundle[6]

    local reward = { type = rtype, amount = amount, items = {}, preyCount = 0, xpboost = 0 }
    for _, it in ipairs(items or {}) do
      -- [ANGULO-C] Os nomes dos campos TEM que ser `item` e `oz`: quem le isto
      -- e o bloco de montagem da janela de selecao (linhas 518-521), que faz
      -- `w.item:setItemId(i.item)` e `w.ozNumber = i.oz` -- codigo identico ao
      -- do mod oficial. Este adaptador nomeava `itemId` e `count`, entao os
      -- dois viravam nil:
      --   * setItemId(nil)  -> o slot do premio ficava sem item, e o
      --     `items[child.item:getItemId()] = count` do yesCallback (linha 664)
      --     colhia id 0;
      --   * ozNumber = nil  -> `count * child.ozNumber` estoura, o yesCallback
      --     morre ANTES do g_game.dailyRewardConfirm e o pacote nunca sai.
      -- Resultado pro jogador: clicar em confirmar nao fazia nada.
      -- it[3] e o peso (o consumidor divide por 100 e escreve "%.2f oz"),
      -- por isso `oz` e nao `count`.
      table.insert(reward.items, { item = it[1], name = it[2], oz = it[3] })
    end
    for _, b in ipairs(bonusItems or {}) do
      if b[1] == 2 then
        reward.preyCount = b[2]
      elseif b[1] == 3 then
        reward.xpboost = b[2]
      end
    end

    if isPremium then
      premiumRewards[day] = reward
    else
      freeRewards[day] = reward
    end
  end

  -- descriptions: DailyReward.lua usa isso so como tooltip de texto puro nos
  -- 6 icones de bonus streak -- o nome do bonus (ex.: "Hit Point
  -- Regeneration") ja serve.
  local descriptions = {}
  for i, b in ipairs(bonuses or {}) do
    descriptions[i] = b[1]
  end

  DailyReward:onDailyReward(freeRewards, premiumRewards, descriptions)
end

-- [ANGULO-C] O 0xE2 do RubinOT manda `nextRewardTime`/`serverSave` como Unix
-- timestamp ancorado no server save diario (sempre um limite de 13:00 UTC). Nas
-- capturas ele chega 1-2 dias no PASSADO em relacao ao relogio do browser
-- (os.time()): p.ex. proxima=1786971600 = 2026-08-17 13:00 com o browser em
-- 08-19, entao `nextRewardTime - os.time()` dava -175943 s e a barra escrevia
-- "-49:14". Pode ser clock do server atrasado ou o campo apontar pro ultimo
-- save; de qualquer forma, o que a UI quer mostrar e "quando posso pegar de
-- novo" = o PROXIMO save. Como o save e diario, rolo o timestamp de 24 em 24 h
-- ate cair no futuro, preservando a ancora de 13:00 UTC.
local function proximoSaveFuturo(t)
  if type(t) ~= "number" or t <= 0 then return t end
  local agora = os.time()
  if t > agora then return t end
  local dia = 24 * 60 * 60
  t = t + math.ceil((agora - t) / dia) * dia
  return t
end

-- [FORK-FIX 20/08] Timer AO VIVO. O timer era calculado uma unica vez ao abrir a
-- janela (nextRewardTime - os.time()) e nunca mais atualizava -- ficava travado
-- em "17:08" e "nunca zerava". Aqui um scheduleEvent recalcula a cada segundo e
-- reescreve o label; ao chegar em 0 mostra "00:00" e para (o servidor manda um
-- 0xE2 novo no proximo save). rewardTimer guarda o alvo e os labels a atualizar.
local rewardTimerEvent = nil
local rewardTimer = nil

local function fmtTimer(secs)
  if secs < 0 then secs = 0 end
  return string.format("%02d:%02d", math.floor(secs / 3600), math.floor((secs % 3600) / 60))
end

local function stopRewardTimer()
  if rewardTimerEvent then removeEvent(rewardTimerEvent); rewardTimerEvent = nil end
  rewardTimer = nil
end

local function tickRewardTimer()
  rewardTimerEvent = nil
  local t = rewardTimer
  if not t or not t.progress then return end
  local ok = pcall(function()
    local secs = t.target - os.time()
    local txt = fmtTimer(secs)
    t.progress:setText(txt)
    t.progress:setValue(os.time(), 0, t.target)
    if t.streak then
      t.streak:setText(txt)
      t.streak:setValue(os.time(), 0, t.target)
    end
  end)
  -- Widget destruido (janela fechou) -> para. Se ainda contando, reagenda.
  if not ok then rewardTimer = nil; return end
  rewardTimerEvent = scheduleEvent(tickRewardTimer, 1000)
end

-- Arma o timer ao vivo para o slot ativo (progress) e, no state 2, tambem para o
-- label do streak. Cancela o anterior para nao acumular eventos ao reabrir.
local function startRewardTimer(progress, target, streak)
  stopRewardTimer()
  if not progress or type(target) ~= "number" then return end
  rewardTimer = { progress = progress, target = target, streak = streak }
  tickRewardTimer()
end

function onOpenRewardWall(fromShrine, nextRewardTime, currentIndex, message, dailyState, jokerToken, serverSave, dayStreakLevel)
  -- Valor CRU, antes de qualquer rolagem: e ele que carrega o sinal de
  -- disponibilidade (ver [FORK-FIX 26/08 #2] mais abaixo).
  local cruNextReward = nextRewardTime
  -- [REWARD-DBG] Registra o que o servidor mandou x o que a UI vai mostrar. Sem
  -- isto nao da para distinguir "timer travado" de "timer certo visto sempre no
  -- mesmo horario do dia" -- os dois parecem iguais na tela.
  pcall(function()
    local cru = nextRewardTime
    local rolado = proximoSaveFuturo(nextRewardTime)
    local agora = os.time()
    g_logger.error(string.format(
      "[REWARD-DBG] servidor=%s serverSave=%s agora=%s rolado=%s faltam=%ss (%02d:%02d) estado=%s",
      tostring(cru), tostring(serverSave), tostring(agora), tostring(rolado),
      tostring(rolado - agora), math.floor((rolado-agora)/3600),
      math.floor(((rolado-agora)%3600)/60), tostring(dailyState)))
  end)
  -- [FORK-FIX 26/08] O alvo nem sempre vem no MESMO campo. Medido no log, na
  -- mesma rodada e com o mesmo build, duas instancias receberam:
  --   servidor=1787749200 serverSave=1           (alvo em nextRewardTime)
  --   servidor=0          serverSave=1787835600  (alvo em serverSave)
  -- Com nextRewardTime=0, proximoSaveFuturo devolve 0 intacto (a guarda
  -- `t <= 0` sai cedo) e a conta vira 0 - os.time() = -1787751615s, que o log
  -- registrou como "-496598:19". Na tela o fmtTimer clampa para 00:00, ou seja
  -- o relogio some sem dizer por que.
  -- Escolho o campo que PARECE epoch em vez de confiar na posicao.
  local function ehEpoch(v) return type(v) == "number" and v > 1000000000 end
  if not ehEpoch(nextRewardTime) and ehEpoch(serverSave) then
    g_logger.error(string.format(
      "[REWARD-DBG] alvo veio em serverSave (nextRewardTime=%s) -- usando %s",
      tostring(nextRewardTime), tostring(serverSave)))
    nextRewardTime = serverSave
  end

  -- [FORK-FIX 26/08 #2] O SINAL DE DISPONIBILIDADE E ESTE, e eu o destruia.
  --
  -- Medido nos dois lados de uma coleta REAL (porta 79, streak 5 -> 6):
  --   antes:  proxima=1787749200 (26/08 13:00, JA PASSOU) pegou=1  -> coletou
  --   depois: proxima=1787835600 (27/08 13:00, no futuro) pegou=1  -> esperando
  -- 'pegou' e a string de confirmacao sao IDENTICOS nos dois -- nao dizem nada
  -- sobre estado. Quem diz e o nextRewardTime: passado = ha premio, futuro =
  -- ainda nao. Bate com o nome do campo.
  --
  -- E o proximoSaveFuturo, que existe para o RELOGIO, apagava justamente isso:
  -- ao empurrar a data passada +24h ele transformava "disponivel agora" em
  -- "disponivel amanha". O comentario antigo ate registrava o sintoma ("antes
  -- de coletar o servidor manda nextRewardTime defasado") sem perceber que o
  -- atraso ERA a informacao.
  local premioDisponivel = (type(cruNextReward) == "number"
                            and cruNextReward > 0
                            and cruNextReward <= os.time())

  nextRewardTime = proximoSaveFuturo(nextRewardTime)
  serverSave = proximoSaveFuturo(serverSave)
  local player = g_game.getLocalPlayer()
  if not player then
    return
  end

  -- [ANGULO-C] Traducao de `dailyState`. O parser nativo NAO tem esse campo no
  -- wire e passa `wasDailyRewardTaken` (0/1) no lugar dele -- o comentario do
  -- proprio ProtocolGame::parseOpenRewardWall admite o improviso e diz que e
  -- aqui que se corrige. Só que o resto deste modulo e porte fiel do oficial e
  -- espera um TRI-ESTADO com outro significado:
  --
  --   0 = "You already claimed your daily reward."   (dia NAO clicavel)
  --   1 = "You did not claim your daily reward in time..."
  --   2 = "Claim your daily reward before server save."
  --
  -- e o laco dos sete dias so liga o onClick quando `dailyState ~= 0`.
  --
  -- Com o valor cru os dois sentidos ficavam INVERTIDOS: premio disponivel
  -- (taken=0) virava dailyState=0, entao a janela escrevia "You already
  -- claimed your daily reward" e nenhum dia ficava clicavel -- exatamente o
  -- que aparecia na tela. Nao adiantava corrigir a coleta: nao havia como
  -- nem chegar nela.
  --
  -- [FORK-FIX 20/08 #2] O SENTIDO ESTAVA INVERTIDO.
  --
  -- A observacao antiga que fixou "taken=0 -> disponivel" veio de uma janela
  -- aberta por LIXO durante a cacada (0xE2 falso vindo dos pacotes de prey), com
  -- o byte lido de dentro de outro pacote -- valor nao confiavel. Numa abertura
  -- LEGITIMA (shrine=1, valores validos, o [MURAL] loga pegou=1) o Lucas
  -- confirmou em jogo que NAO tinha coletado hoje e o premio estava disponivel.
  --
  -- Logo o sentido real do campo do RubinOT e o oposto do que estava aqui:
  --   taken=1 -> HA premio a pegar (disponivel) -> dailyState 2 (dia clicavel)
  --   taken=0 -> nada a pegar (ja coletado)     -> dailyState 0 (nao clicavel)
  -- [FORK-FIX 25/08] TERCEIRA leitura deste campo -- e a primeira com dado, nao
  -- com uma observacao isolada. O campo do 0xE2 e o `wasDailyRewardTaken`, e o
  -- log de aberturas LEGITIMAS (shrine=1) mostra os DOIS valores acontecendo
  -- (pegou=1 em 35 aberturas, pegou=0 em 23), entao ele realmente varia com o
  -- estado do dia -- nao e lixo. Somando: o nome do campo diz "ja pegou", a
  -- leitura natural e 0 = nao peguei, e em 25/08 o servidor mandou pegou=0 com o
  -- premio comprovadamente por coletar.
  --
  -- CONFIRMADO EM JOGO (25/08): com taken=0 a janela ficou clicavel e o Lucas
  -- COLETOU a varinha. Depois disso o servidor passou a mandar taken=1 e o
  -- nextRewardTime correto (26/08 13:00 UTC). Nao e mais deducao: os dois
  -- sentidos do campo foram observados com o resultado esperado. Nao inverter de
  -- novo sem uma coleta real falhando.
  --
  -- Observado junto: ANTES de coletar o servidor manda nextRewardTime defasado
  -- (22/08, tres dias no passado) -- por isso o proximoSaveFuturo continua
  -- necessario; DEPOIS de coletar ele manda o horario certo. E o premio libera no
  -- SERVER SAVE (13:00 UTC), nao 24h apos a coleta.
  -- O estado sai do nextRewardTime cru, nao mais de wasDailyRewardTaken:
  --   premio disponivel -> 2 ("Claim your daily reward before server save")
  --   ainda esperando   -> 0 ("You already claimed your daily reward")
  dailyState = premioDisponivel and 2 or 0
  g_logger.error(string.format(
    "[REWARD-DBG] disponivel=%s (cru=%s agora=%s) -> dailyState=%s",
    tostring(premioDisponivel), tostring(cruNextReward), tostring(os.time()), tostring(dailyState)))

  dailyRewardWindow:focus()
  g_client.setInputLockWidget(dailyRewardWindow)
  dailyRewardWindow.miniWindowBonuses.jokerInfo.streakWidget:setText(dayStreakLevel)
  dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakProgress:setVisible(false)
  dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakLabel:setText("")
  dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakCheck:setVisible(true)

  -- ResourceJokerReward = tipo 21 no 0xEE (o tipo 20 e o instant token, ja
  -- tratado em onResourceBalance). getResourceValue nao existe neste fork --
  -- ver a nota em onResourceBalance.
  local jokerBalance = resourceBalances[ResourceJokerReward] or 0
  local text = jokerToken > 3 and ">3" or jokerToken
  dailyRewardWindow.miniWindowBonuses.jokerInfo.jokers.jokerInfoLabel:setText(text)

  local textColor = jokerToken > jokerBalance and "#d33c3c" or "#c0c0c0"
  dailyRewardWindow.miniWindowBonuses.jokerInfo.jokers.jokerInfoLabel:setColor(textColor)

  dailyRewardWindow.jokers.jokersLabel:setText(math.min(3, jokerBalance))

  if dailyState == 0 then
    dailyRewardWindow.miniWindowBonuses.bonusLabel:setText("You already claimed your daily reward.")
  elseif dailyState == 1 then
    dailyRewardWindow.miniWindowBonuses.bonusLabel:setText("You did not claim your daily reward in time.\nToo bad, you do not have enough Daily Reward Jokers.")
  elseif dailyState == 2 then
    dailyRewardWindow.miniWindowBonuses.bonusLabel:setRichText("Claim your daily reward before server save.\n If you don't claim your reward now, your [color=#d33c3c]streak will be reset[/color].")
  end

  globalMessage = message
  dailyRewardWindow.miniWindowBonuses.bonusLabel.onHoverChange = function(_, hovered) setupBonusLabelDesc(hovered, dailyState, jokerToken) end

  for i = 0, 6 do
    local widget = dailyRewardWindow.miniWindowDailyReward.dailyReward:recursiveGetChildById("dailyButton_".. i)
    if widget and i ~= currentIndex then
      widget:setImageSource("/images/dailyreward/nextbg")
      widget.blocked:setImageSource("/images/ui/ditherpattern64")
      widget.blocked:setMargin(1)
      local style = {}
      style["$pressed"] = {
        ["image-clip"] = "0 0 66 66"
      }
      widget:mergeStyle(style)
      widget.onClick = function() end
    elseif widget and dailyState ~= 0 then
      widget:setImageSource("/images/dailyreward/buttonbg")
      local style = {}
      style["$pressed"] = {
        ["icon-offset"] = "1 1",
        ["image-clip"] = "0 66 66 66"
      }
      widget:mergeStyle(style)
      widget.onClick = onClaimReward
      widget.blocked:setImageSource("")
    elseif widget then
      widget.blocked:setImageSource("")
      widget:setImageSource("/images/dailyreward/nextbg")
      local style = {}
      style["$pressed"] = {
        ["image-clip"] = "0 0 66 66"
      }
      widget:mergeStyle(style)
      -- [FORK-FIX 26/08] O CLIENTE NAO DECIDE MAIS SE DA PARA COLETAR.
      --
      -- O sentido de wasDailyRewardTaken ja foi invertido duas vezes aqui, com
      -- observacoes de jogo que se contradizem: em 25/08 a coleta funcionou com
      -- taken=0, e em 26/08 o servidor mandou taken=1 acompanhado da string
      -- 'Are you sure you want to pick this reward?' -- que tanto pode indicar
      -- premio disponivel quanto ser apenas o texto do dialogo de confirmacao.
      -- Enquanto o campo nao estiver decidido, travar o clique aqui e o cliente
      -- adivinhando no lugar de quem sabe.
      --
      -- O servidor e a autoridade e recusa sozinho se ja tiver sido coletado.
      -- Deixo clicavel: no pior caso vem uma recusa, que e informacao; no melhor,
      -- o premio e coletado. E a recusa (ou a coleta) responde de vez qual e o
      -- sentido do campo.
      widget.onClick = onClaimReward
    end

    gameFromShrine = fromShrine

    local widget = dailyRewardWindow.miniWindowDailyReward.dailyReward:recursiveGetChildById("dailyPanel_".. i)
    widget.dailyPanelProgress:setVisible(false)
    if widget and i < currentIndex then
      widget.dailyBlocked:setVisible(false)
      widget.dailyPanelLabel:setVisible(true)
      widget.dailyPanelLabel:setText(" ")
      widget.dailyPanelLabel:setIcon("/images/dailyreward/icon-checkmark")
      widget.dailyIconLabel:setVisible(false)
    elseif widget and i > currentIndex then
      widget.dailyBlocked:setVisible(true)
      widget.dailyPanelLabel:setVisible(false)
      widget.dailyIconLabel:setVisible(false)
    elseif widget and dailyState == 0 then
      widget.dailyBlocked:setVisible(false)
      widget.dailyPanelLabel:setIcon("")
      widget.dailyPanelLabel:setText("")
      widget.dailyPanelLabel:setVisible(true)
      widget.dailyIconLabel:setVisible(false)
      widget.dailyPanelProgress:setVisible(true)

      local time = nextRewardTime - os.time()
      local hours = math.floor(time / 3600)
      local minutes = math.floor((time % 3600) / 60)
      local formattedTime = string.format("%02d:%02d", hours, minutes)

      widget.dailyPanelProgress:setText(formattedTime)
      local minimus = nextRewardTime - (24*60*60)
      widget.dailyPanelProgress:setValue(os.time(), 0, nextRewardTime)
      widget.dailyPanelProgress:setMinimum(minimus)
      widget.dailyPanelProgress:updateBackground()
      startRewardTimer(widget.dailyPanelProgress, nextRewardTime, nil)

    elseif widget and dailyState == 1 then
      widget.dailyBlocked:setVisible(false)
      widget.dailyPanelLabel:setIcon("")
      widget.dailyPanelLabel:setText(gameFromShrine and "0" or "1")
      widget.dailyIconLabel:setVisible(true)
      widget.dailyPanelProgress:setVisible(false)
      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakLabel:setText("expired")
      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakCheck:setVisible(false)
    elseif widget and dailyState == 2 then
      widget.dailyBlocked:setVisible(false)
      widget.dailyPanelLabel:setIcon("")
      widget.dailyPanelLabel:setVisible(true)
      widget.dailyPanelLabel:setText(gameFromShrine and "0" or "1")
      widget.dailyIconLabel:setVisible(true)
      widget.dailyPanelProgress:setVisible(false)

      local time = serverSave - os.time()
      local hours = math.floor(time / 3600)
      local minutes = math.floor((time % 3600) / 60)
      local formattedTime = string.format("%02d:%02d", hours, minutes)

      widget.dailyPanelProgress:setText(formattedTime)
      local minimus = serverSave - (24*60*60)
      widget.dailyPanelProgress:setValue(os.time(), 0, serverSave)
      widget.dailyPanelProgress:setMinimum(minimus)
      widget.dailyPanelProgress:updateBackground()

      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakProgress:setVisible(true)
      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakProgress:setText(formattedTime)
      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakProgress:setValue(os.time(), 0, serverSave)
      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakProgress:setMinimum(minimus)
      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakProgress:updateBackground()
      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakLabel:setText("")
      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakLabel:setVisible(false)
      dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakCheck:setVisible(false)
      startRewardTimer(widget.dailyPanelProgress, serverSave,
        dailyRewardWindow.miniWindowBonuses.jokerInfo.timerStreakPanel.timerStreakProgress)
    end

    local widget = dailyRewardWindow.miniWindowDailyReward.dailyReward:recursiveGetChildById("processArrow_".. i)
    if widget and i < currentIndex then
      widget:setText(" ")
      widget:setIcon("/images/dailyreward/icon-rewardarrow-active")
    end
  end

  dailyRewardWindow:show(true)
end

function setupBonusLabelDesc(hovered, dailyState, jokerToken)
  if not hovered then
    dailyRewardWindow.Description.tooltipTodo:setText("")
    return
  end

  local text = ""
  if dailyState == 0 then
    text = "Congratulations! You claimed your daily reward in time. Come back after\nthe next regular server save for more rewards.\nRaise your reward streak to benefit from bonuses in resting areas."
  elseif dailyState == 1 then
    text = string.format("Oh no! You are too late! You did not claim your daily reward before server\nsave. Your reward streak will be reset to 1 as you do not have at least %s\nDaily Reward Jokers to keep the streak going.\nRaise your reward streak to benefit from bonuses in resting areas.", jokerToken)
  elseif dailyState == 2 then
    if jokerToken > 0 then
      text = string.format("Hurry! Claim your daily reward before the next regular server save to raise\nyour reward streak by one.\nTo prevent a reset of your reward streak, %d Daily Reward Jokers will be used.\nRaise your reward streak to benefit from bonuses in resting areas.", jokerToken)
    else
      text = "Hurry! Claim your daily reward before the next regular server save to raise\nyour reward streak by one.\nTo prevent a reset of your reward streak.\nRaise your reward streak to benefit from bonuses in resting areas."
    end
  end
  dailyRewardWindow.Description.tooltipTodo:setText(text)
end

-- ===================== Janela enxuta de coleta =====================
--
-- Por que ela existe: o caminho antigo de "escolher itens" (mais abaixo neste
-- arquivo) abre a janela com
--     g_ui.createWidget('MainWindowSelect', m_interface.getRootPanel())
-- e `m_interface` NAO EXISTE neste fork -- e um global do modulo
-- client_settings do client oficial, que nao foi portado. A linha estoura com
-- "attempt to index global 'm_interface'", entao quando o premio e do tipo
-- "escolha" a lista simplesmente nunca aparecia.
--
-- Em vez de portar o client_settings inteiro so para isso, esta janela usa
-- widgets de estilo padrao e o rootWidget. Faz as duas coisas que importam:
-- confirmar o premio e, quando houver, listar os itens para escolher.

local simpleWindow = nil
local simpleRows = {}

function simpleClose()
  -- Soltar o teclado ANTES de destruir: era a unica funcao do modulo com a
  -- ordem invertida (as outras ja soltavam antes) e por isso a unica que
  -- deixava o input preso.
  g_client.setInputLockWidget(nil)
  if simpleWindow then
    simpleWindow:destroy()
    simpleWindow = nil
  end
  simpleRows = {}
  if dailyRewardWindow then
    dailyRewardWindow:hide()
  end
end

-- Recalcula peso/limites e decide se da para coletar. O client oficial apenas
-- fazia `return` silencioso quando nao cabia -- dai a sensacao de "o botao nao
-- faz nada". Aqui o motivo fica escrito na janela.
function simpleUpdateTotals()
  if not simpleWindow then return end

  local totalOz, totalItens = 0, 0
  for _, row in ipairs(simpleRows) do
    local n = row.count:getValue() or 0
    if n < 0 then n = 0 end
    totalItens = totalItens + n
    totalOz = totalOz + n * (row.ozNumber or 0)
    row.oz:setText(string.format('%.2f oz', (n * (row.ozNumber or 0)) / 100))
  end

  local livre = freecap()
  local maxItens = simpleWindow.maxItens or 0
  local motivo = nil
  if maxItens > 0 and totalItens > maxItens then
    motivo = string.format('Escolheu %d de no maximo %d itens.', totalItens, maxItens)
  elseif (totalOz / 100) > livre then
    motivo = string.format('Peso %.2f oz acima da capacidade livre (%.2f oz).', totalOz / 100, livre)
  elseif maxItens > 0 and totalItens == 0 then
    motivo = 'Escolha pelo menos 1 item.'
  end

  simpleWindow.totals:setText(string.format(
    'Selecionado: %d%s   |   Peso: %.2f oz   |   Livre: %.2f oz%s',
    totalItens,
    maxItens > 0 and (' de ' .. maxItens) or '',
    totalOz / 100, livre,
    motivo and ('\n' .. motivo) or ''))

  simpleWindow.collect:setEnabled(motivo == nil)
end

function openSimpleReward(reward)
  simpleClose()

  local root = rootWidget or g_ui.getRootWidget()
  simpleWindow = g_ui.createWidget('SimpleRewardWindow', root)
  g_client.setInputLockWidget(simpleWindow)

  local itens = (reward and reward.items) or {}
  -- type == 1 e o premio "escolha N entre estes itens"; qualquer outro tipo e
  -- premio fixo, que so precisa de confirmacao.
  local escolher = reward and reward.type == 1 and #itens > 0
  simpleWindow.maxItens = escolher and (reward.amount or 0) or 0

  local extras = {}
  if reward and (reward.preyCount or 0) > 0 then
    table.insert(extras, string.format('%d prey wildcard(s)', reward.preyCount))
  end
  if reward and (reward.xpboost or 0) > 0 then
    table.insert(extras, string.format('%d min de XP boost', reward.xpboost))
  end
  simpleWindow.status:setText(#extras > 0 and ('Premio do dia: ' .. table.concat(extras, ' + '))
                                           or 'Premio do dia')

  if escolher then
    simpleWindow.hint:setText(string.format('Escolha ate %d item(ns):', simpleWindow.maxItens))
    for _, i in ipairs(itens) do
      local row = g_ui.createWidget('SimpleRewardRow', simpleWindow.list)
      row.itemId = i.item
      row.ozNumber = i.oz or 0
      row.item:setItemId(i.item)
      row.name:setText(i.name or ('item ' .. tostring(i.item)))
      -- onValueChange e o hook vazio que o UISpinBox deixa de proposito para
      -- ser sobrescrito; sobrescrever onTextChange, ao contrario, sombrearia o
      -- metodo da classe que faz o clamp de minimo/maximo.
      row.count:setMinimum(0)
      row.count:setMaximum(math.max(1, simpleWindow.maxItens))
      row.count:setValue(0)
      row.count.onValueChange = function() simpleUpdateTotals() end
      table.insert(simpleRows, row)
    end
  else
    simpleWindow.hint:setText('Este premio nao tem itens para escolher -- e so confirmar.')
  end

  simpleUpdateTotals()
end

function simpleCollect()
  if not simpleWindow then return end

  local items = {}
  for _, row in ipairs(simpleRows) do
    local n = row.count:getValue() or 0
    if n > 0 and row.itemId then
      items[row.itemId] = n
    end
  end

  -- Premio fixo manda mapa vazio, igual ao mod oficial (la o `items` fica {}
  -- quando nao existe janela de selecao e ele chama assim mesmo).
  g_game.dailyRewardConfirm(not gameFromShrine, items)
  simpleClose()
end

function onClaimReward(widget)
  local player = g_game.getLocalPlayer()
  if not player then
    return
  end

  -- Desvio para a janela enxuta. O corpo original continua abaixo, intacto,
  -- para poder voltar atras: basta remover este bloco. Ele nao roda hoje
  -- porque depende do `m_interface` que este fork nao tem (ver comentario da
  -- janela enxuta acima).
  do
    if selectRewardWindow then
      selectRewardWindow:destroy()
      selectRewardWindow = nil
    end
    if dailyRewardWindow then
      dailyRewardWindow:hide()
    end
    openSimpleReward(player:isPremium() and widget.premiumRewards or widget.freeRewards)
    return
  end

  if selectRewardWindow then
    selectRewardWindow:destroy()
    selectRewardWindow = nil
  end

  selectedAmount = 0
  selectItems = {}
  local reward = g_game.getLocalPlayer():isPremium() and widget.premiumRewards or widget.freeRewards
  if reward.type == 1 then
    dailyRewardWindow:hide()
    g_client.setInputLockWidget(nil)
    selectRewardWindow = g_ui.createWidget('MainWindowSelect', m_interface.getRootPanel())
    g_client.setInputLockWidget(selectRewardWindow)

    for c, i in pairs(reward.items) do
      local w = g_ui.createWidget("RewardSelectLabel", selectRewardWindow.itemPanel)
      if w then
        w.item:setItemId(i.item)
        w.name:setText(i.name)
        w.oz:setText("0.00 oz")
        w.ozNumber = i.oz
        --w.oz:setText(string.format("%.2f oz", (i.oz)/100))
        w.leftSkipPlus.onClick = onClickAmount
        w.leftSkip.onClick = onClickAmount
        w.rightSkip.onClick = onClickAmount
        w.rightSkipPlus.onClick = onClickAmount
        w.leftSkipPlus.window = w
        w.leftSkip.window = w
        w.rightSkip.window = w
        w.rightSkipPlus.window = w
        w:setBackgroundColor((c % 2 ~= 0 and "#484848" or "#414141"))
      end
    end

    selectRewardWindow.freeCapacityLabel:setText(string.format("Free Capacity: %d oz", freeCap))
    local m = {}
    setStringColor(m, "You have selected ", "#C0C0C0")
    setStringColor(m, "0", "#F75F5F")
    totalOz = 0
    rewardAmount = reward.amount
    setStringColor(m, string.format(" of %d reward items.", reward.amount), "#C0C0C0")
    selectRewardWindow.selectLabel:setColoredText(m)

    selectRewardWindow.closeButton.onClick = function()
      g_client.setInputLockWidget(nil)
      selectRewardWindow:destroy()
      dailyRewardWindow:show(true)
      g_client.setInputLockWidget(dailyRewardWindow)
    end
  else
    onClickConfirm(widget)
  end
end

function onFreeCapacityChange(localPlayer, freeCapacity)
  freeCap = freeCapacity
end

function onClickAmount(widget)
  local id = widget:getId()

  local value = widget.window.countEdit:getText()
  if not tonumber(value) then
    value = 0
  end

  if id == "leftSkipPlus" then
    selectedAmount = math.max(0, selectedAmount - value)
    widget.window.countEdit:setText('0')
  elseif id == "leftSkip" then
    selectedAmount = math.max(0, selectedAmount - value)
    widget.window.countEdit:setText(tostring(math.max(0, value - 1)))
  elseif id == "rightSkip" then
    selectedAmount = selectedAmount + 1
    if selectedAmount > rewardAmount then
      selectedAmount = selectedAmount - 1
    else
      widget.window.countEdit:setText(value + 1)
    end
  elseif id == "rightSkipPlus" and selectedAmount < rewardAmount then
    selectedAmount = rewardAmount - selectedAmount
    if selectedAmount > rewardAmount then
      selectedAmount = selectedAmount - 1
    else
      widget.window.countEdit:setText(selectedAmount)
    end
  end

  local value = tonumber(widget.window.countEdit:getText()) or 0
  totalOz = (value * widget.window.ozNumber)
  widget.window.oz:setText(string.format("%.2f oz", (widget.window.ozNumber * value)/100))
  selectRewardWindow.totalWeightLabel:setText(string.format('Total Weight:        %.2f oz', totalOz/100))

  -- arrumando as coisas
  if selectedAmount < rewardAmount then
    for i, child in pairs(selectRewardWindow.itemPanel:getChildren()) do
      child.rightSkipPlus:setIcon("/images/dailyreward/icon-arrowskipright")
      child.rightSkip:setIcon("/images/dailyreward/icon-arrowright")
    end
  else
    for i, child in pairs(selectRewardWindow.itemPanel:getChildren()) do
      child.rightSkipPlus:setIcon("/images/dailyreward/icon-arrowskipright-disabled")
      child.rightSkip:setIcon("/images/dailyreward/icon-arrowright-disabled")
    end
  end

  for i, child in pairs(selectRewardWindow.itemPanel:getChildren()) do
    if tonumber(child.countEdit:getText()) > 0 then
      child.leftSkipPlus:setIcon("/images/dailyreward/icon-arrowskip")
      child.leftSkip:setIcon("/images/dailyreward/icon-arrow")
    else
      child.leftSkipPlus:setIcon("/images/dailyreward/icon-arrowskip-disabled")
      child.leftSkip:setIcon("/images/dailyreward/icon-arrow-disabled")
    end
  end

  local m = {}
  setStringColor(m, "You have selected ", "#C0C0C0")
  if selectedAmount < rewardAmount then
    setStringColor(m, string.format("%d", selectedAmount), "#F75F5F")
  else
    setStringColor(m, string.format("%d", selectedAmount), "#0B8A0A")
  end
  setStringColor(m, string.format(" of %d reward items.", rewardAmount), "#C0C0C0")
  selectRewardWindow.selectLabel:setColoredText(m)

  if selectedAmount == rewardAmount then
    selectRewardWindow.ok:setEnabled(true)
    selectRewardWindow.ok.onClick = onClickConfirm
  else
    selectRewardWindow.ok:setEnabled(false)
  end

end

function onClickConfirm(widget)
  if confirmRewardWindow then
    return
  end

  if selectRewardWindow then
    selectRewardWindow:hide()
    g_client.setInputLockWidget(nil)
  end

  dailyRewardWindow:hide()
  g_client.setInputLockWidget(nil)

  local yesCallback = function()
    if confirmRewardWindow then
      confirmRewardWindow:destroy()
      confirmRewardWindow=nil
      dailyRewardWindow:show()
      g_client.setInputLockWidget(dailyRewardWindow)
    end

    local items = {}
    local totalOz = 0
    if selectRewardWindow then
      local childrens = selectRewardWindow.itemPanel:getChildren()
      for i, child in pairs(childrens) do
        if child and child.item and tonumber(child.countEdit:getText()) and tonumber(child.countEdit:getText()) > 0 then
          local count = tonumber(child.countEdit:getText())
          items[child.item:getItemId()] = count
          totalOz = totalOz + (count * child.ozNumber)
        end
      end
    end

    if (totalOz/ 100) > freecap() then
      return
    end
    g_game.dailyRewardConfirm(not gameFromShrine, items)
  end

  local noCallback = function()
    if selectRewardWindow then
      selectRewardWindow:show(true)
      g_client.setInputLockWidget(selectRewardWindow)
    end
    confirmRewardWindow:destroy()
    confirmRewardWindow=nil
    dailyRewardWindow:show()
    g_client.setInputLockWidget(dailyRewardWindow)
  end

  if string.empty(globalMessage) then
    globalMessage = "Are you sure you want to claim this reward?"
  end

  confirmRewardWindow = displayGeneralBox(tr('Warning'), tr(globalMessage), {
      { text=tr('Yes'), callback=yesCallback },
      { text=tr('No'), callback=noCallback },
    }, yesCallback, noCallback)


  g_keyboard.bindKeyPress("Y", yesCallback, confirmRewardWindow)
  g_keyboard.bindKeyPress("N", noCallback, confirmRewardWindow)
end

function onTextChange(widget)
  local text = widget:getText()
  if not tonumber(text) then
    widget:setText('0')
    return false
  end

  return true
end

function onResourceBalance(type, value)
  -- LocalPlayer:setResourceInfo/getResourceValue nao existem neste fork (sao do
  -- client oficial). O proprio fork ja resolveu isso no game_market: guardar os
  -- saldos numa tabela local alimentada pelo 0xEE onResourceBalance. Mesmo
  -- padrao aqui -- ver resourceBalances/Market.onResourceBalance em
  -- modules/game_market/market.lua.
  resourceBalances[type] = value
  if type == 20 then
    instantTokens = value
    dailyRewardWindow.instantAcess.instantLabel:setText(value)
  end
end

function closeHistory()
  closeDaily()
end
function backHistory()
  closeDaily()
  dailyRewardWindow:show(true)
  g_client.setInputLockWidget(dailyRewardWindow)
end

function onDailyRewardHistory(dailyRewardHistories)
  dailyRewardHistory = g_ui.displayUI('history')
  dailyRewardHistory:focus()
  g_client.setInputLockWidget(dailyRewardHistory)

  dailyRewardHistory.instantAcess.instantLabel:setText(instantTokens)
  dailyRewardHistory.jokers.jokersLabel:setText(jokerTokens)
  for i, info in pairs(dailyRewardHistories) do
    local widget = g_ui.createWidget('HistoryDescription', dailyRewardHistory.historyPanel.historyListPanel)
    widget.date:setText(os.date("%Y.%m.%d, %X", info[1]))
    widget.streak:setText(info[4])
    widget.description:setText(info[3])
    widget:setBackgroundColor(i % 2 == 0 and "#414141" or "#484848")
  end
end
