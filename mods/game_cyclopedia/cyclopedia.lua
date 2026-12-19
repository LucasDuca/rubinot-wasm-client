-- ============================================================================
-- SHIMS DE COMPATIBILIDADE (fork OTClientV8) -- game_cyclopedia
-- Este mod foi escrito para o client oficial (Cipsoft-style) e usa varios
-- helpers/objetos do corelib/gamelib oficial que ESTE fork nao possui. Cada
-- shim abaixo e GUARDADO (if not X), entao NUNCA sobrepoe uma implementacao
-- nativa quando ela existe -- mesmo padrao de game_dailyreward/game_helper.
-- Modulo e sandboxed: estes globals ficam no ambiente do modulo (nao poluem _G),
-- exceto os que estendem tabelas compartilhadas ja existentes (string, Spells,
-- MarketCategory), que sao aditivos e guardados.
-- ============================================================================

-- KeyBind: no oficial vem de modules/game_shortcuts. E usado NO ESCOPO do
-- arquivo (getKeyBind roda no load), entao precisa existir antes de tudo -- sem
-- isto o chunk estoura e nenhum script do modulo carrega.
if not KeyBind then
  local _kb = {}
  _kb.__index = _kb
  function _kb:active() end
  function _kb:deactive() end
  KeyBind = { getKeyBind = function() return setmetatable({}, _kb) end }
end

-- g_client.setInputLockWidget: prende o teclado num widget modal. Aproximado com
-- grabKeyboard/ungrabKeyboard (que o fork tem). Igual ao shim de dailyreward.
if not g_client then
  local _lock = nil
  g_client = {
    setInputLockWidget = function(widget)
      if _lock and _lock ~= widget then
        local ok = pcall(function() _lock:ungrabKeyboard() end)
        if not ok and g_ui and g_ui.resetKeyboardReceiver then
          pcall(function() g_ui.resetKeyboardReceiver() end)
        end
      end
      _lock = widget
      if widget then
        pcall(function() widget:grabKeyboard() end)
      elseif g_ui and g_ui.resetKeyboardReceiver then
        pcall(function() g_ui.resetKeyboardReceiver() end)
      end
    end
  }
end

-- m_interface: no oficial e a referencia do game_interface. Delega ao
-- modules.game_interface (getRootPanel/getRightPanel existem no fork).
if not m_interface then
  m_interface = setmetatable({}, {
    __index = function(_, k)
      local gi = modules.game_interface
      return gi and gi[k] or nil
    end
  })
end

-- Registros de dados do client oficial (monstros/areas/achievements/precos) que
-- ESTE fork nao expoe no g_things. O mod os chama DIRETO ao abrir as abas de
-- bestiary/boss/map (ex.: g_things.getMonsterList()[raceId]) -- sem os metodos,
-- a aba estoura. Shim vazio: as abas abrem sem dados ate os registros e opcodes
-- correspondentes serem implementados no C++. g_things e uma tabela-singleton no
-- OTClient, entao da para acrescentar metodos; guardado por pcall por seguranca.
pcall(function()
  if g_things then
    if not g_things.getMonsterList then g_things.getMonsterList = function() return {} end end
    if not g_things.getMonsterByID then g_things.getMonsterByID = function() return nil end end
    if not g_things.getAchievementList then g_things.getAchievementList = function() return {} end end
    if not g_things.getItemsPrice then g_things.getItemsPrice = function() return {} end end
    if not g_things.getAreaById then g_things.getAreaById = function() return nil end end
    if not g_things.getBoostedAreas then g_things.getBoostedAreas = function() return {} end end
    if not g_things.getMapBoostPrice then g_things.getMapBoostPrice = function() return 0 end end
  end
end)

-- Getters de dados do cyclopedia que o mod chama em g_game (locais, nao opcodes)
-- e o fork nao expoe. O init de items.lua morria em getUnsortedCyclopediaItems.
pcall(function()
  if g_game then
    if not g_game.getUnsortedCyclopediaItems then g_game.getUnsortedCyclopediaItems = function() return {} end end
    if not g_game.getBoostedAreas then g_game.getBoostedAreas = function() return {} end end
    if not g_game.getMapBoostPrice then g_game.getMapBoostPrice = function() return 0 end end
  end
end)

-- setActionId/getActionId so sao bindados para Item neste fork, mas o cyclopedia
-- os usa em WIDGETS comuns (bestiary/boss/house/items -- 40+ chamadas; era o
-- segundo erro do init, "attempt to call method 'setActionId'"). UIWidget e
-- extensivel via Lua aqui (corelib/ui/uiwidget.lua ja adiciona metodos assim),
-- entao guardamos o valor num campo Lua do proprio widget.
pcall(function()
  if UIWidget and not UIWidget.setActionId then
    function UIWidget:setActionId(id) self.__cycloActionId = id end
    function UIWidget:getActionId() return self.__cycloActionId or 0 end
  end
end)

-- Clique num item na aba Items: o handler chama g_game.sendInspectionObject
-- (opcode server->client que o fork nao tem) e metodos de Item (getProficiencyId,
-- getNPCSaleData) tambem ausentes. Qualquer um deles estoura ANTES de o painel
-- de detalhes ser mostrado -- por isso clicar nao abria nada. Shim: sendInspection
-- vira no-op e os getters devolvem default; assim o painel abre com a imagem e a
-- estrutura do item (o TEXTO das descricoes vem do onInspection do servidor, que
-- e Fase 2). Item e extensivel via Lua neste fork.
pcall(function()
  if g_game and not g_game.sendInspectionObject then g_game.sendInspectionObject = function() end end
  if Item then
    if not Item.getProficiencyId then function Item:getProficiencyId() return 0 end end
    -- {} e nao nil: showNpcData faz pairs() nisto (pairs(nil) estoura).
    if not Item.getNPCSaleData then function Item:getNPCSaleData() return {} end end
    -- Precos de market/valor padrao: metodos do client oficial (alimentados por
    -- opcodes 0xCD/market que o fork nao processa). Sem eles, showItemPrice()
    -- estoura ao clicar num item da lista (items.lua:526/534). Retornam 0 ->
    -- o codigo trata 0 graciosamente (esconde a cor, mostra "0").
    -- [PRECO] Agora ha fonte real: g_things.getItemPrice() e alimentado pelo
    -- opcode 0xCD (chega no login com ~10 mil itens). getDefaultValue vem do
    -- .dat (maior buyPrice de NPC) e ja e nativo -- o shim so cobre o caso de
    -- o bind nao existir.
    if not Item.getAverageMarketValue then
      function Item:getAverageMarketValue()
        local ok, v = pcall(function() return g_things.getItemPrice(self:getId()) end)
        return (ok and v) or 0
      end
    end
    if not Item.getDefaultValue then function Item:getDefaultValue() return 0 end end
  end
end)

-- isTextWraped/getWrappedLinesCount: metodos de UILabel do client oficial que o
-- fork nao tem. A aba Items chama widget.name:isTextWraped() ao montar CADA item
-- da lista -- sem isto o loop estourava no 1o item (por isso so aparecia 1).
pcall(function()
  if UIWidget then
    if not UIWidget.isTextWraped then function UIWidget:isTextWraped() return false end end
    if not UIWidget.getWrappedLinesCount then function UIWidget:getWrappedLinesCount() return 1 end end
  end
end)

-- Modulos que o client oficial tem e este fork (ainda) nao: a aba Items chama
-- modules.game_analyser/npctrade/quickloot/proficiency direto (sem guarda) ao
-- montar a lista e ao clicar num item, e como sao nil, estoura antes de exibir.
--
-- ATENCAO: garantir FUNCAO por FUNCAO, nao a tabela inteira. O fork TEM um
-- modules.game_npctrade REAL, mas sem inWhiteList/addToWhitelist (funcoes
-- especificas do RubinOT). Um "if not modules.game_npctrade" pulava o stub
-- inteiro e a aba estourava em items.lua:386 (inWhiteList nil). Preenchendo
-- so as funcoes que faltam, preservamos a implementacao real onde existe.
pcall(function()
  if modules then
    local function ensure(name, fns)
      modules[name] = modules[name] or {}
      local m = modules[name]
      for k, v in pairs(fns) do
        if m[k] == nil then m[k] = v end
      end
    end
    ensure('game_analyser', {
      isInDropTracker = function() return false end,
      managerDropTracker = function() end,
      getLeaderLootType = function() return 0 end,
      isLeaderParty = function() return false end,
      HuntingAnalyser = {}, LootAnalyser = {},
    })
    ensure('game_npctrade', {
      inWhiteList = function() return false end,
      addToWhitelist = function() end,
      removeItemInList = function() end,
    })
    ensure('game_quickloot', {
      addToQuickLoot = function() end,
      removeItemInList = function() end,
      showQuickLoot = function() end,
      inWhiteList = function() return false end,
    })
    ensure('game_proficiency', { requestOpenWindow = function() end })
  end
end)

-- Metodos custom do LocalPlayer que a aba Items usa para guardar as prefs de
-- preco de mercado (usar preco de mercado x preco custom, por item). Nao
-- existem no fork -- sem eles a aba Items estourava em items.lua:77 e carregava
-- vazia. LocalPlayer e extensivel via Lua; guardamos as prefs em campos do
-- proprio player (nao persistem entre sessoes, mas a aba deixa de quebrar).
pcall(function()
  if LocalPlayer and not LocalPlayer.setCyclopediaMarketList then
    function LocalPlayer:setCyclopediaMarketList(v) self.__cmMarket = v end
    function LocalPlayer:getCyclopediaMarketList() return self.__cmMarket end
    function LocalPlayer:setCyclopediaCustomPrice(v) self.__cmCustom = v end
    function LocalPlayer:getCyclopediaCustomPrice() return self.__cmCustom end
    function LocalPlayer:updateCyclopediaMarketList(id, v)
      self.__cmMarketItems = self.__cmMarketItems or {}; self.__cmMarketItems[id] = v
    end
    function LocalPlayer:updateCyclopediaCustomPrice(id, v)
      self.__cmCustomItems = self.__cmCustomItems or {}; self.__cmCustomItems[id] = v
    end
  end
end)

-- LoadedPlayer: o oficial guarda id/nome do char carregado. Aqui so precisa
-- identificar o personagem para o caminho de arquivo de config.
if not LoadedPlayer then
  LoadedPlayer = {}
  function LoadedPlayer:isLoaded()
    return g_game.isOnline() and g_game.getLocalPlayer() ~= nil
  end
  function LoadedPlayer:getId()
    local p = g_game.getLocalPlayer()
    return p and p:getName() or "desconhecido"
  end
  function LoadedPlayer:getName() return self:getId() end
end

-- Extensoes de string do corelib oficial ausentes aqui (aditivas, guardadas).
if not string.empty then
  function string.empty(str) return str == nil or #str == 0 end
end
if not string.capitalize then
  function string.capitalize(str)
    if type(str) ~= 'string' then return str end
    return (str:gsub("(%a)([%w_']*)", function(a, b) return a:upper() .. b end))
  end
end
if not string.escape then
  function string.escape(str)
    return (tostring(str):gsub("[%-%.%+%[%]%(%)%$%^%%%?%*]", "%%%1"))
  end
end
if not string.todivide then
  function string.todivide(str, n)
    str = tostring(str or '')
    n = tonumber(n) or 10
    local out, count = {}, 0
    for w in str:gmatch('%S+') do
      count = count + 1
      if count > 1 then
        if (count - 1) % n == 0 then out[#out + 1] = string.char(10) else out[#out + 1] = ' ' end
      end
      out[#out + 1] = w
    end
    return table.concat(out)
  end
end

-- short_text: trunca com reticencias. matchText: match case-insensitive por
-- palavra (todas as palavras da busca aparecem no texto).
if not short_text then
  function short_text(text, max)
    text = tostring(text or '')
    if max and #text > max then return text:sub(1, max) .. '...' end
    return text
  end
end
if not matchText then
  function matchText(search, text)
    if search == nil or text == nil then return false end
    search = tostring(search):lower()
    text = tostring(text):lower()
    if search == '' then return true end
    for word in search:gmatch('%S+') do
      if not text:find(word, 1, true) then return false end
    end
    return true
  end
end

-- orderedNumber: itera os VALORES numericos de uma tabela (ex.: MarketCategory)
-- em ordem, pulando os que estiverem em skip. Deduplica (First/Last apontam
-- para valores ja presentes). Retorna iterador (indice, valor).
if not orderedNumber then
  function orderedNumber(t, ascending, skip)
    skip = skip or {}
    local seen, vals = {}, {}
    for _, v in pairs(t) do
      if type(v) == 'number' and not skip[v] and not seen[v] then
        seen[v] = true
        vals[#vals + 1] = v
      end
    end
    table.sort(vals, function(a, b)
      if ascending == false then return a > b end
      return a < b
    end)
    local i = 0
    return function()
      i = i + 1
      if vals[i] ~= nil then return i, vals[i] end
    end
  end
end

-- MarketCategory (gamelib) nao tem estas categorias virtuais neste fork; sem
-- elas o mod indexa marketItems[nil] e estoura. Valores > MetaWeapons(255) para
-- nao colidir. (Ajuste conforme os ids reais do server, se for o caso.)
if MarketCategory then
  if MarketCategory.WeaponsAll == nil then MarketCategory.WeaponsAll = 256 end
  if MarketCategory.Custom == nil then MarketCategory.Custom = 257 end
end

-- Helpers de item/valor/elemento ausentes no fork.
if not getGeneralItemName then
  function getGeneralItemName(id)
    local ok, name = pcall(function()
      local tt = g_things.getThingType(id)
      local md = tt and tt:getMarketData()
      return md and md.name
    end)
    if ok and name and name ~= '' then return name end
    return 'item ' .. tostring(id)
  end
end
if not getItemPriceColor then
  function getItemPriceColor(value)
    value = tonumber(value) or 0
    if value >= 100000 then return 'item-gold'
    elseif value >= 10000 then return 'item-purple'
    elseif value >= 1000 then return 'item-blue'
    elseif value >= 100 then return 'item-green' end
    return 'item-gray'
  end
end
if not getFramePosition then
  function getFramePosition(id, w, h, cols)
    id = tonumber(id) or 0
    cols = tonumber(cols) or 1
    local idx = id - 1
    if idx < 0 then idx = 0 end
    return (idx % cols) * w .. ' ' .. math.floor(idx / cols) * h
  end
end
if not getElementName then
  local _e = {[0]='Physical',[1]='Fire',[2]='Earth',[3]='Energy',[4]='Ice',[5]='Holy',[6]='Death',[7]='Healing',[8]='Drown',[9]='Life Drain',[10]='Mana Drain',[11]='Agony'}
  function getElementName(id) return _e[id] or ('Element ' .. tostring(id)) end
end
if not getCombatName then
  local _c = {[0]='Physical',[1]='Fire',[2]='Earth',[3]='Energy',[4]='Ice',[5]='Holy',[6]='Death',[7]='Healing',[8]='Drowning',[9]='Life Drain',[10]='Mana Drain',[11]='Agony'}
  function getCombatName(id) return _c[id] or ('Combat ' .. tostring(id)) end
end
if not specialTooltips then
  specialTooltips = {
    ['protection'] = 'Damage from %s is %s by %d%%.%s',
    ['protection_note'] = ''
  }
end
if not convertSkillPercent then
  function convertSkillPercent(v) return string.format('%.2f', (tonumber(v) or 0) / 100) end
end
if not getTimeInWords then
  function getTimeInWords(sec)
    sec = tonumber(sec) or 0
    local h = math.floor(sec / 3600)
    local m = math.floor((sec % 3600) / 60)
    local s = sec % 60
    local parts = {}
    if h > 0 then parts[#parts + 1] = h .. 'h' end
    if m > 0 then parts[#parts + 1] = m .. 'min' end
    if s > 0 or #parts == 0 then parts[#parts + 1] = s .. 's' end
    return table.concat(parts, ' ')
  end
end
if not getNextDay then
  function getNextDay(day, month, year)
    local t = os.time({ year = year, month = month, day = day, hour = 12 })
    local nt = os.date('*t', t + 24 * 60 * 60)
    return nt.day, nt.month, nt.year
  end
end
if not formatTimeBySeconds then
  function formatTimeBySeconds(s) return string.format('%.1f', (tonumber(s) or 0) / 3600) end
end
if not formatTimeByMinutes then
  function formatTimeByMinutes(m) return string.format('%.1f', (tonumber(m) or 0) / 60) end
end

-- translateVocation: id do server -> base canonica que SpellInfo usa
-- (8=EK,7=RP,5=MS,6=ED,9=EM). translateWheelVocation: promovido -> base 1-5.
if not translateVocation then
  function translateVocation(id)
    if id == 1 or id == 11 then return 8
    elseif id == 2 or id == 12 then return 7
    elseif id == 3 or id == 13 then return 5
    elseif id == 4 or id == 14 then return 6
    elseif id == 5 or id == 15 then return 9 end
    return 0
  end
end
if not translateWheelVocation then
  function translateWheelVocation(id)
    if id == 1 or id == 11 then return 1
    elseif id == 2 or id == 12 then return 2
    elseif id == 3 or id == 13 then return 3
    elseif id == 4 or id == 14 then return 4
    elseif id == 5 or id == 15 then return 5 end
    return id
  end
end

-- PriceTypeEnum / lootData: normalmente de game_analyser/game_quickloot. Como
-- sao modulos sandboxed (ou ausentes), o global nao chega ate aqui; defaults
-- seguros evitam index-nil.
if not PriceTypeEnum then PriceTypeEnum = { Leader = 1, NpcSell = 2, MarketAverage = 3 } end
if not lootData then lootData = { listType = 'whitelist', whitelistTypes = {}, blacklistTypes = {} } end

-- RealMap / g_realMinimap: subsistema de minimapa do oficial. Sem equivalente
-- aqui; no-ops guardados para que a aba Map/Houses nao estoure (nao renderiza o
-- minimapa, mas o resto da janela funciona).
if not RealMap then
  RealMap = setmetatable({}, { __index = function() return function() end end })
end
if not g_realMinimap then
  g_realMinimap = setmetatable({
    getHousePosition = function() return { x = 0, y = 0, z = 7 } end,
    changeHouseFloor = function() return 7 end,
  }, { __index = function() return function() end end })
end

-- Spells: o fork tem getImageClip/getGroupIds, mas nao as variantes
-- Normal/VerySmall nem getSpellList. Aliases/fallback guardados.
if Spells then
  if not Spells.getImageClipNormal and Spells.getImageClip then Spells.getImageClipNormal = Spells.getImageClip end
  if not Spells.getImageClipVerySmall and Spells.getImageClip then Spells.getImageClipVerySmall = Spells.getImageClip end
  if not Spells.getSpellList then function Spells.getSpellList() return {} end end
end
if type(SpelllistSettings) == 'table' then
  if type(SpelllistSettings['Default']) ~= 'table' then SpelllistSettings['Default'] = {} end
  local d = SpelllistSettings['Default']
  d.iconsFolder = d.iconsFolder or ''
  d.verySmallIconFolder = d.verySmallIconFolder or ''
end
if not SpellIcons then SpellIcons = {} end

-- ============================================================================
-- FIM DOS SHIMS
-- ============================================================================

local order = {"Items", "Bestiary", "Charm", "Map", "Houses", "Character", "Bosstiary", "Boss Slots", "Magical Archive"}
local options = {
  ["Items"] = {icon = "iteminfo", text = "Items", enabled = true, selected = true, assignSpellButton = false, aimTargetBox = false, coinsStatus = false, charmStatus = false, minorCharmStatus = false},
  ["Bestiary"] = {icon = "monsterinfo", text = "Bestiary", enabled = true, assignSpellButton = false, aimTargetBox = false, coinsStatus = true, charmStatus = true, minorCharmStatus = true},
  ["Charm"] =  {icon = "monsterbonusinfo", text = "Charm", enabled = true, assignSpellButton = false, aimTargetBox = false, coinsStatus = true, charmStatus = true, minorCharmStatus = true},
  ["Map"] = {icon = "map", text = "Map", enabled = true, assignSpellButton = false, aimTargetBox = false, coinsStatus = true, charmStatus = false, minorCharmStatus = false},
  ["Houses"] = {icon = "houses", text = "Houses", enabled = true, assignSpellButton = false, aimTargetBox = false, coinsStatus = true, charmStatus = false, minorCharmStatus = false},
  ["Character"] = {icon = "characterinfo", text = "Character", enabled = true, assignSpellButton = false, aimTargetBox = false, coinsStatus = true,  charmStatus = true, minorCharmStatus = true},
  ["Bosstiary"] = {icon = "bosstiary", text = "Bosstiary", enabled = true, assignSpellButton = false, aimTargetBox = false, coinsStatus = false, charmStatus = false, minorCharmStatus = false},
  ["Boss Slots"] =  {icon = "bossslots", text = "Boss Slots", enabled = true, assignSpellButton = false, aimTargetBox = false, coinsStatus = true, charmStatus = false, minorCharmStatus = false},
  ["Magical Archive"] =  {icon = "magicalarchive", text = "Magical Archive", enabled = true, assignSpellButton = true, aimTargetBox = false, coinsStatus = false, charmStatus = false, minorCharmStatus = false},
}

--Verify Buttons
children_visible = true
display_children_visible = true
markShowallMark = true
areaorsub_children_visible = true
--Verify Buttons
buttonspack = {}

Cyclopedia = {}
cyclopediaWindow = nil
cyclopediaOptionsPanel = nil

BestiaryGroups = nil
VisibleCyclopediaPanel = nil

backWidget = nil
backMonster = nil

MinimapViewCheckBox = nil

local selectedOption = nil
local bestiaryTracker = nil
local lastTabSwitchTime = 0

local keybindCycBestiary = KeyBind:getKeyBind("Dialogs", "Open Cyclopedia - Bestiary")
local keybindBestiaryTracker = KeyBind:getKeyBind("Windows", "Show/hide bestiary tracker")

function init()
  local __ok, __err = pcall(function()
  cyclopediaWindow = g_ui.displayUI('cyclopedia.otui')

  g_ui.importStyle('styles/items')
  g_ui.importStyle('styles/bestiary')
  g_ui.importStyle('styles/charm')
  g_ui.importStyle('styles/map')
  g_ui.importStyle('styles/house')
  g_ui.importStyle('styles/character')
  g_ui.importStyle('styles/bosstiary')
  g_ui.importStyle('styles/bossslot')
  g_ui.importStyle('styles/magicalarchive')

  keybindCycBestiary:active(consolePanel)
  keybindBestiaryTracker:active(consolePanel)

  cyclopediaOptionsPanel = cyclopediaWindow.optionsTabBar

  backWidget = nil
  backMonster = nil

  bestiaryTracker = g_ui.createWidget('BestiaryTracker', m_interface.getRightPanel())
  bestiaryTracker:setup()
  bestiaryTracker:setContentMaximumHeight(100)
  bestiaryTracker:setContentMinimumHeight(47)
  bestiaryTracker:hide()

	cyclopediaWindow:hide()
  connect(g_game, {
    onResourceBalance = Charm.onResourceBalance,
    onInspection = CyclopediaItems.onInspection,
    onCyclopediaItemRedirect = CyclopediaItems.onCyclopediaItemRedirect,
    onMonsterTrackerData = Bestiary.bestiaryTracker,
    onCharmData = Charm.onCharmData,
    updateBestiaryMonsterData = Bestiary.updateBestiaryMonsterData,
    updateBestiaryGroup = Bestiary.updateBestiaryGroup,
    updateBestiaryOverview = Bestiary.updateBestiaryOverview,
    onBosstiaryBaseData = Bosstiary.onBosstiaryBaseData,
    onBosstiaryWindowData = Bosstiary.onBosstiaryWindowData,
    onBosstiarySlotsData = BosstiarySlot.onBosstiarySlotsData,
    onCyclopediaInspect = Character.onCyclopediaInspect,
    onCyclopediaBaseInformation = Character.onCyclopediaBaseInformation,
    onCyclopediaRecentDeath = Character.showRecentDeaths,
    onCyclopediaPvpDeath = Character.showPvPDeaths,
    onRecvHousesData = House.onRecvHousesData,
    onRecvHouseMessage = House.onRecvHouseMessage,
    onCyclopediaItemSummary = Character.onCyclopediaItemSummary,
    onCyclopediaAppearances = Character.onCyclopediaAppearances,
    onCyclopediaOffence = Character.onCyclopediaOffence,
    onCyclopediaDefence = Character.onCyclopediaDefence,
    onCyclopediaMisc = Character.onCyclopediaMisc,
    onCyclopediaAchievements = Character.onCyclopediaAchievements,
    onCyclopediaTitles = Titles.parseData,

    onGameStart = Cyclopedia.startGame,
    onGameEnd = Cyclopedia.endGame
  })

  connect(LocalPlayer, {
    onPositionChange = MapCyclopedia.updatePlayerPosition
  })

  for id, v in ipairs(order) do
    local info = options[v]
    local widget = g_ui.createWidget('CyclopediaOptions', cyclopediaOptionsPanel)
    widget:setId(id)
    local size = {width = widget.icon:getImageWidth(), height = widget.icon:getImageHeight()}
    local size2 = {width = widget.image:getImageWidth(), height = widget.image:getImageHeight()}
    widget:setEnabled(info.enabled)
    widget.icon:setSize(size)
    widget.image:setSize(size2)
    widget.icon:setImageSource('images/icons/icon-cyclopedia-'..info.icon)
    widget.image:setImageSource('images/icons/icon-cyclopedia-'..info.icon)
    widget.category:setText(info.text)
    if info.selected then
      onOptionChange(widget)
    end
  end
  end)
  if not __ok then g_logger.error("[game_cyclopedia] init() falhou: " .. tostring(__err)) end

  -- O oficial abre o Cyclopedia por um botao da barra lateral (game_sidebuttons),
  -- que este fork nao tem. Botao no topmenu como adaptacao -- mesmo padrao de
  -- game_dailyreward/game_helper. Guardado para nao derrubar o load se falhar.
  pcall(function()
    if modules.client_topmenu then
      cyclopediaButton = modules.client_topmenu.addRightGameToggleButton(
        'cyclopediaButton', tr('Cyclopedia'), '/images/topbuttons/cyclopedia', toggle)
    end
  end)
end

function terminate()
  local __ok, __err = pcall(function()
  if cyclopediaButton then cyclopediaButton:destroy() cyclopediaButton = nil end
	cyclopediaWindow:hide()
  selectedOption = nil
  searchFilterCharmText = ''
  for _, child in pairs(cyclopediaOptionsPanel:getChildren()) do
    child:destroy()
    child = nil
  end

  g_keyboard.unbindKeyPress('Tab', toggleNextWindow, cyclopediaWindow)
  g_keyboard.unbindKeyPress('Shift+Tab', togglePreviousWindow, cyclopediaWindow)

  keybindCycBestiary:deactive(consolePanel)
  keybindBestiaryTracker:deactive(consolePanel)

  npcValueCheckBox = nil
  marketValueCheckBox = nil
  backWidget = nil
  backMonster = nil
  MonsterList = {}
  listMonsters = {}
  listMonsterShow = {}
  marketItems = {}

  MinimapViewCheckBox = nil

  cyclopediaOptionsPanel = nil
  if VisibleCyclopediaPanel then
    for _, widget in pairs(VisibleCyclopediaPanel:getChildren()) do
      widget:destroy()
      widget = nil
    end
  end

  VisibleCyclopediaPanel = nil
  BestiaryGroups = nil

  local bestiaryTrackerList = bestiaryTracker:getChildById('contentsPanel')
  if bestiaryTrackerList then
    bestiaryTrackerList:destroyChildren()
  end

  if bestiaryTracker then
    bestiaryTracker:destroy()
  end

  bestiaryTracker = nil

  disconnect(g_game, {
    onResourceBalance = Charm.onResourceBalance,
    -- [FORK-FIX] era 'onInspection' bare (global nil) -- nao casava com o connect
    -- (CyclopediaItems.onInspection) e vazava a conexao a cada abre/fecha,
    -- duplicando as InspectLabels em reaberturas.
    onInspection = CyclopediaItems.onInspection,
    onCharmData = Charm.onCharmData,
    onMonsterTrackerData = Bestiary.bestiaryTracker,
    updateBestiaryGroup = Bestiary.updateBestiaryGroup,
    updateBestiaryOverview = Bestiary.updateBestiaryOverview,
    onBosstiaryBaseData = Bosstiary.onBosstiaryBaseData,
    onBosstiaryWindowData = Bosstiary.onBosstiaryWindowData,
    onBosstiarySlotsData = BosstiarySlot.onBosstiarySlotsData,
    onCyclopediaInspect = Character.onCyclopediaInspect,
    onCyclopediaBaseInformation = Character.onCyclopediaBaseInformation,
    onCyclopediaRecentDeath = Character.showRecentDeaths,
    onCyclopediaPvpDeath = Character.showPvPDeaths,
    onRecvHousesData = House.onRecvHousesData,
    onRecvHouseMessage = House.onRecvHouseMessage,
    onCyclopediaItemSummary = Character.onCyclopediaItemSummary,
    onCyclopediaAppearances = Character.onCyclopediaAppearances,
    onCyclopediaOffence = Character.onCyclopediaOffence,
    onCyclopediaDefence = Character.onCyclopediaDefence,
    onCyclopediaMisc = Character.onCyclopediaMisc,
    onCyclopediaAchievements = Character.onCyclopediaAchievements,
    onCyclopediaTitles = Titles.parseData,

    onGameStart = Cyclopedia.startGame,
    onGameEnd = Cyclopedia.endGame
  })

  disconnect(LocalPlayer, {
    onPositionChange = MapCyclopedia.updatePlayerPosition
  })
  end)
  if not __ok then g_logger.error("[game_cyclopedia] terminate() falhou: " .. tostring(__err)) end
end

function Cyclopedia.run()
	cyclopediaWindow:setOn(true)
	cyclopediaWindow:open()
end

function Cyclopedia:open()
  if cyclopediaWindow:isHidden() then
    cyclopediaWindow:show(true)
    cyclopediaWindow:raise()
    cyclopediaWindow:focus()
  end

  g_client.setInputLockWidget(cyclopediaWindow)
  searchFilterCharmText = ''
  if VisibleCyclopediaPanel then
    for _, widget in pairs(VisibleCyclopediaPanel:getChildren()) do
      widget:destroy()
      widget = nil
    end
  end

  for id, child in pairs(cyclopediaOptionsPanel:getChildren()) do
    if child.category:getText() == 'Items' then
      onOptionChange(child)
      break
    end
  end

  g_keyboard.bindKeyPress('Tab', toggleNextWindow, cyclopediaWindow)
  g_keyboard.bindKeyPress('Shift+Tab', togglePreviousWindow, cyclopediaWindow)
end

function toggle()
  if cyclopediaWindow:isVisible() then
    local minimap = VisibleCyclopediaPanel:recursiveGetChildById('minimap')
    if minimap then
        minimap:onHide()
    end
    Cyclopedia.endGame()
    g_keyboard.unbindKeyPress('Tab', toggleNextWindow, cyclopediaWindow)
    g_keyboard.unbindKeyPress('Shift+Tab', togglePreviousWindow, cyclopediaWindow)
  else
    Cyclopedia:open()
  end
end

function toggleRedirect(action, raceId)
  if action == "Bestiary" then
    Cyclopedia:open()
    for _, child in pairs(cyclopediaOptionsPanel:getChildren()) do
      if child.category:getText() == action then
        onOptionChange(child)
        break
      end
    end
    g_game.bestiaryMonsterData(raceId)
  elseif action == "Bosstiary" then
  	local monsterName = g_things.getMonsterList()[raceId]
    if monsterName then
      Bosstiary.onSideButtonRedirect(monsterName[1])
    end
  elseif action == "Character" then
    Cyclopedia:open()
    for _, child in pairs(cyclopediaOptionsPanel:getChildren()) do
      if child.category:getText() == action then
        onOptionChange(child)
        break
      end
    end
  elseif action == "Charm" then
    Cyclopedia:open()
    for _, child in pairs(cyclopediaOptionsPanel:getChildren()) do
      if child.category:getText() == action then
        onOptionChange(child)
        break
      end
    end
  elseif action == "Items" then
    Cyclopedia:open()
    for _, child in pairs(cyclopediaOptionsPanel:getChildren()) do
      if child.category:getText() == action then
        onOptionChange(child)
        break
      end
    end
  elseif action == "Map" then
    Cyclopedia:open()
    onOptionChange(cyclopediaOptionsPanel:recursiveGetChildById('4'))
  end
end

function toggleTracker()
  if bestiaryTracker:isVisible() then
    bestiaryTracker:hide()
  else
    bestiaryTracker:show()
  end
end

function onOptionChange(widget)
  RegisterBackButton(onOptionChange, widget)
  local bntstatus = options[widget.category:getText()]
  cyclopediaWindow.refreshButton:setVisible(false)

  if not selectedOption or selectedOption ~= widget:getId() then
    widget:setWidth(200)
    widget.category:setVisible(true)
    widget:setImageSource('/images/ui/2pixel-up-frame-borderimage-upside-down')
    widget:setImageClip("1 1 98 98")
    widget.icon:setVisible(false)
    widget.image:setVisible(true)
    cyclopediaWindow.coinsStatus:setVisible(bntstatus.coinsStatus)
    cyclopediaWindow.charmStatus:setVisible(bntstatus.charmStatus)
    cyclopediaWindow.minorCharmStatus:setVisible(bntstatus.minorCharmStatus)
    cyclopediaWindow.assignSpellButton:setVisible(bntstatus.assignSpellButton)
    cyclopediaWindow.aimTargetBox:setVisible(bntstatus.aimTargetBox)

    if widget.category:getText() == "Houses" then
      cyclopediaWindow.coinsStatus.imageGold:setImageSource('/game_cyclopedia/images/ui/bank')
      cyclopediaWindow.coinsStatus.imageGold:setMarginTop(3)
    else
      cyclopediaWindow.coinsStatus.imageGold:setImageSource('/game_cyclopedia/images/ui/gold')
      cyclopediaWindow.coinsStatus.imageGold:setMarginTop(5)
    end
  end

  if VisibleCyclopediaPanel then
    if VisibleCyclopediaPanel:getId() == 'CharacterDataPanel' and widget.category:getText() == 'Character' then
      return
    end

    cyclopediaWindow.bestiarytrackerButton:setVisible(false)
    -- [FORK-FIX] Antes so esvaziava (destroyChildren) e deixava o painel vazio
    -- dentro do container -- eles acumulavam e, como os 4 containers ficam na
    -- mesma posicao e todos visiveis, apareciam sobrepostos (aba Items com
    -- dropdowns de Houses e texto de spells por cima). Destruir de vez.
    pcall(function() VisibleCyclopediaPanel:destroy() end)
    VisibleCyclopediaPanel = nil
  end

  selectedOption = widget:getId()
  for _, child in pairs(cyclopediaOptionsPanel:getChildren()) do
    if selectedOption ~= child:getId() then
      child:setWidth(34)
      child.category:setVisible(false)
      child:setImageSource('images/ui/buttons')
      child:setImageClip("0 0 43 20")
      child.icon:setVisible(true)
      child.image:setVisible(false)
    end
  end

  -- [FORK-FIX] Os 4 paineis-container (optionsPanel/optionsBosstiaryPanel/
  -- optionsBossslotPanel/optionsCharacterPanel) ficam ancorados na MESMA posicao
  -- e a OTUI nao os marca visible:false. Cada aba cria seu conteudo num deles.
  -- Sem esconder os inativos, o conteudo de abas diferentes fica sobreposto.
  -- Escondo todos aqui e mostro so o que recebe o conteudo (no fim da funcao).
  for _, pid in ipairs({ 'optionsPanel', 'optionsBosstiaryPanel', 'optionsBossslotPanel', 'optionsCharacterPanel' }) do
    local p = cyclopediaWindow:recursiveGetChildById(pid)
    if p then p:hide() end
  end

  -- functions
  if widget.category:getText() == 'Boss Slots' then
    VisibleCyclopediaPanel = g_ui.createWidget('BossslotGroupPanel', cyclopediaWindow.optionsBossslotPanel)
    VisibleCyclopediaPanel:setId('BossslotGroupPanel')
    BosstiarySlot.requestData()
  elseif widget.category:getText() == 'Bosstiary' then
    VisibleCyclopediaPanel = g_ui.createWidget('BosstiaryGroupPanel', cyclopediaWindow.optionsPanel)
    VisibleCyclopediaPanel:setId('BosstiaryGroupPanel')
    Bosstiary.reset()
    Bosstiary.requestData()
  elseif widget.category:getText() == 'Character' then
    VisibleCyclopediaPanel = g_ui.createWidget('CharacterDataPanel', cyclopediaWindow.optionsCharacterPanel)
    VisibleCyclopediaPanel:setId('CharacterDataPanel')

    -- Request resources
    g_game.requestResource(ResourceBank)
    g_game.requestResource(ResourceInventary)
    g_game.requestResource(ResourceCharmBalance)
    g_game.requestResource(ResourceEchoeBalance)
    g_game.requestResource(ResourceMaxCharmBalance)
    g_game.requestResource(ResourceMaxEchoeBalance)

    -- Request windows
    g_game.requestCyclopediaData(0)
    g_game.requestCyclopediaData(2)
    g_game.requestCyclopediaData(9)

    scheduleEvent(function() Character.initMainWindow() end, 200)
  elseif widget.category:getText() == 'Houses' then
    VisibleCyclopediaPanel = g_ui.createWidget('HouseGroupPanel', cyclopediaWindow.optionsBosstiaryPanel)
    VisibleCyclopediaPanel:setId('HouseGroupPanel')
    House.resetWindow()
    g_game.requestResource(ResourceBank)
    modules.game_cyclopedia.House.refresh()
    cyclopediaWindow.refreshButton:setVisible(true)
    g_game.sendHouseAction(0, "")
  elseif widget.category:getText() == 'Map' then
    MapCyclopedia.setup()
    addButtonsToElementsMarks()
  elseif widget.category:getText() == 'Bestiary' then
    VisibleCyclopediaPanel = g_ui.createWidget('BestiaryGroupPanel', cyclopediaWindow.optionsPanel)
    VisibleCyclopediaPanel:setId('bestiaryGroupPanel')
    Bestiary.reset()
    g_game.openCyclopedia()
    Charm:requestData()
    backWidget = widget
    cyclopediaWindow.bestiarytrackerButton:setVisible(true)
    cyclopediaWindow.optionsPanel:focus()
    VisibleCyclopediaPanel:focus()
  elseif widget.category:getText() == 'Charm' then
    VisibleCyclopediaPanel = g_ui.createWidget('CharmDataPanel', cyclopediaWindow.optionsPanel)
    VisibleCyclopediaPanel:setId('charmDataPanel')
    Charm:requestData()
  elseif widget.category:getText() == 'Items' then
    VisibleCyclopediaPanel = g_ui.createWidget('ItemDataPanel', cyclopediaWindow.optionsPanel)
    cyclopediaWindow.bestiarytrackerButton:setVisible(false)
    VisibleCyclopediaPanel:setId('itemDataPanel')
    CyclopediaItems.showCategories()
    cyclopediaWindow.optionsPanel:focus()
  elseif widget.category:getText() == 'Magical Archive' then
    VisibleCyclopediaPanel = g_ui.createWidget('MagicalArchiveDataPanel', cyclopediaWindow.optionsPanel)
    cyclopediaWindow.bestiarytrackerButton:setVisible(false)
    VisibleCyclopediaPanel:setId('MagicalArchiveDataPanel')
    MagicalArchive.showSpellList()
    cyclopediaWindow.optionsPanel:focus()
  else
    VisibleCyclopediaPanel = nil
  end

  -- [FORK-FIX] mostra so o container que recebeu o conteudo da aba ativa.
  if VisibleCyclopediaPanel then
    local parent = VisibleCyclopediaPanel:getParent()
    if parent then parent:show() end
  end
end

function Cyclopedia.startGame()
  RealMap.load()
  CyclopediaItems.loadItems()
  CyclopediaItems.loadJson()

  MagicalArchive.loadJson()
end

function Cyclopedia.endGame()
  -- RealMap.unload()
  g_client.setInputLockWidget(nil)
  m_interface.getRootPanel():focus()
  cyclopediaWindow:hide()
  searchFilterCharmText = ''
  if VisibleCyclopediaPanel then
    VisibleCyclopediaPanel:destroy()
  end

  House.closeWindows()

  if MapCyclopedia.askWindow then
    MapCyclopedia.askWindow:destroy()
    MapCyclopedia.askWindow = nil
  end
  VisibleCyclopediaPanel = nil
  Bosstiary.reset()
  Charm:reset()
  CyclopediaItems.terminate()
  MagicalArchive.saveJson()
end

function toggleDisplayChildren()
  local display = g_ui.getRootWidget():recursiveGetChildById('display')

  if not display then
      return
  end

  local miniButtonDisplay = g_ui.getRootWidget():recursiveGetChildById('miniButtonDisplay')

  for _, child in pairs(display:getChildren()) do
      if child:isVisible() then
          display_children_visible = true
      else
          display_children_visible = false
      end
  end

  if display_children_visible then
      for _, child in pairs(display:getChildren()) do
            child:setVisible(false)
      end
      miniButtonDisplay:setImageClip("99 1 12 12")
      display:setHeight(19)
  else
      for _, child in pairs(display:getChildren()) do
          child:setVisible(true)
      end
      miniButtonDisplay:setImageClip("99 29 12 12")
      display:setHeight(253)
  end
end

function toggleNavigationChildren()
  local navigation = g_ui.getRootWidget():recursiveGetChildById('navigation')

  if not navigation then
      return
  end

  local miniButton = g_ui.getRootWidget():recursiveGetChildById('miniButton')

  for _, child in pairs(navigation:getChildren()) do
      if child:isVisible() then
          children_visible = true
      else
          children_visible = false
      end
  end

  if children_visible then
      for _, child in pairs(navigation:getChildren()) do
        if child:getId() ~= 'miniButton' then
            child:setVisible(false)
        end
    end
      miniButton:setImageClip("99 1 12 12")
      navigation:setHeight(19)
  else
      for _, child in pairs(navigation:getChildren()) do
          child:setVisible(true)
      end
      miniButton:setImageClip("99 29 12 12")
      navigation:setHeight(97)
  end
end

function toggleAreaOrSubChildren()
  local areaorsub = g_ui.getRootWidget():recursiveGetChildById('areaorsub')

  if not areaorsub then
      return
  end

  local miniButtonArea = g_ui.getRootWidget():recursiveGetChildById('miniButtonArea')

  for _, child in pairs(areaorsub:getChildren()) do
      if child:isVisible() then
        areaorsub_children_visible = true
      else
        areaorsub_children_visible = false
      end
  end

  if areaorsub_children_visible then
      for _, child in pairs(areaorsub:getChildren()) do
            child:setVisible(false)
      end
      miniButtonArea:setImageClip("99 1 12 12")
      areaorsub:setHeight(19)
  else
      for _, child in pairs(areaorsub:getChildren()) do
          child:setVisible(true)
      end
      miniButtonArea:setImageClip("99 29 12 12")
      areaorsub:setHeight(201)
  end
end

function addButtonsToElementsMarks()
  local elementsMarks = g_ui.getRootWidget():recursiveGetChildById('elementsMarks')
  if not elementsMarks then
      return
  end

  for i = 1, 23 do
      local newButton = g_ui.createWidget('markButton', elementsMarks)
      newButton:setId('marksButton' .. i)
      newButton:setIcon('/images/game/minimap/icon/'..i)

      newButton.onClick = function()
          modules.game_cyclopedia.MapCyclopedia.onChangeButtonMarks(newButton, i)
      end
  end
end

function toggleDisplayShowAll()
  local markShowall = g_ui.getRootWidget():recursiveGetChildById('markShowall')

  if not markShowall then return end
    if markShowallMark then
      for i = 1, 23 do
          local button = g_ui.getRootWidget():recursiveGetChildById('marksButton' .. i)
          if button then
            button:setImageClip("0 20 43 20")
            MapCyclopedia.onChangeButtonMarks(button, i)
          end

      end
      markShowall:setChecked(true)
      markShowallMark = false
    else
      for i = 1, 23 do
        local button = g_ui.getRootWidget():recursiveGetChildById('marksButton' .. i)
        if button then
          button:setImageClip("0 0 43 20")
          MapCyclopedia.onChangeButtonMarks(button, i)
        end
      end

      markShowall:setChecked(false)
      markShowallMark = true
    end
end

function toggleNextWindow()
  local currentTime = g_clock.millis()
  if currentTime - lastTabSwitchTime < 200 then
    return
  end
  lastTabSwitchTime = currentTime

  local widgetList = {
    "Items",
    "Bestiary",
    "Charm",
    "Map",
    "Houses",
    "Character",
    "Bosstiary",
    "Boss Slots",
    "Magical Archive"
  }

  local selected = tonumber(selectedOption)
  local nextWidgetId = (selected == #widgetList and 1 or selectedOption + 1)
  if nextWidgetId == 4 then
    nextWidgetId = 5
  end
  onOptionChange(cyclopediaOptionsPanel:recursiveGetChildById(nextWidgetId))
end

function togglePreviousWindow()
  local currentTime = g_clock.millis()
  if currentTime - lastTabSwitchTime < 200 then
    return
  end
  lastTabSwitchTime = currentTime

  local widgetList = {
    "Items",
    "Bestiary",
    "Charm",
    "Map",
    "Houses",
    "Character",
    "Bosstiary",
    "Boss Slots",
    "Magical Archive"
  }

  local selected = tonumber(selectedOption)
  local previousWidgetId = (selected == 1 and #widgetList or selectedOption - 1)
  if previousWidgetId == 4 then
    previousWidgetId = 3
  end
  onOptionChange(cyclopediaOptionsPanel:recursiveGetChildById(previousWidgetId))
end

function onRedirectToStore()
  g_client.setInputLockWidget(nil)
  cyclopediaWindow:hide()
  g_game.openStore()
end
