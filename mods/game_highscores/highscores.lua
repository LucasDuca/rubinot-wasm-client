-- =====================================================================
-- game_highscores -- porte para o fork OTClientV8-WASM (Lua 5.1)
--
-- O .lua original (client limpo de maio do RubinOT) roda no LuaJIT do
-- client oficial e assume varias APIs que ESTE fork nao tem. Aqui nada
-- do LuaJIT foi usado (sem goto/continue, sem // e sem operadores
-- bit a bit), entao o codigo ja e Lua 5.1 valido -- o trabalho de porte
-- e nas DEPENDENCIAS ausentes, resolvidas por shims locais no topo, no
-- mesmo estilo de mods/game_dailyreward e mods/game_helper.
--
-- Fluxo de dados (o coracao do recurso): a lista de highscores chega do
-- servidor pelo evento onHighscores e o filtro/paginacao sai por
-- g_game.highscore(...). NENHUM dos dois existe como opcode neste fork
-- (nem bind em luafunctions_client.cpp, nem parser em
-- protocolgameparse.cpp, nem codigo em protocolcodes.h). Por isso este e
-- um porte TIER 2: a janela, os filtros e a montagem da tabela estao
-- 100% portados e funcionais, mas para popular de verdade e preciso
-- adicionar o opcode em C++ (fora do escopo desta tarefa). Ate la,
-- g_game.highscore e um no-op guardado -- a janela abre, os cliques nao
-- quebram o client, e a tabela fica vazia.
-- =====================================================================

-- g_client nao existe neste fork (e do client oficial). A unica coisa
-- usada dele e setInputLockWidget, que prende o input num widget modal.
-- Aproximado com grabKeyboard/ungrabKeyboard (que o fork tem), com
-- fallback por g_ui.resetKeyboardReceiver -- mesmo shim ja adotado em
-- game_dailyreward/game_helper. Local de proposito: nao cria global que
-- colida com outro modulo.
local inputLockWidget = nil
local g_client = {
  setInputLockWidget = function(widget)
    if inputLockWidget and inputLockWidget ~= widget then
      local ok = pcall(function() inputLockWidget:ungrabKeyboard() end)
      if not ok and g_ui and g_ui.resetKeyboardReceiver then
        pcall(function() g_ui.resetKeyboardReceiver() end)
      end
    end
    inputLockWidget = widget
    if widget then
      pcall(function() widget:grabKeyboard() end)
    elseif g_ui and g_ui.resetKeyboardReceiver then
      pcall(function() g_ui.resetKeyboardReceiver() end)
    end
  end
}

-- game_sidebuttons e um modulo INTEIRO do client oficial que este fork
-- nao tem (aqui os botoes ficam em client_topmenu). O botao
-- "highscoresDialog" nem existe, entao esconder/mostrar/consultar viram
-- no-op guardado -- so nao pode estourar. Mesmo tratamento que o
-- game_dailyreward deu ao "rewardWallDialog".
local function setSideButtonVisible(id, visible)
  if modules.game_sidebuttons and modules.game_sidebuttons.setButtonVisible then
    pcall(function() modules.game_sidebuttons.setButtonVisible(id, visible) end)
  end
end
local function isSideButtonVisible(id)
  if modules.game_sidebuttons and modules.game_sidebuttons.isButtonVisible then
    local ok, res = pcall(function() return modules.game_sidebuttons.isButtonVisible(id) end)
    return ok and res or false
  end
  return false
end

-- short_text: helper global do corelib oficial (trunca uma string a N
-- chars). Este fork nao o tem -- usado so na coluna estreita "Game World"
-- (84px), entao truncar sem reticencias evita estouro de largura.
if not short_text then
  function short_text(text, size)
    text = tostring(text or '')
    if size and size > 0 and #text > size then
      return text:sub(1, size)
    end
    return text
  end
end

-- g_game.getVocationName / g_game.highscore nao existem neste fork.
--  * getVocationName: o client oficial mapeia id->nome via gamelib; aqui
--    fica uma tabela local com os nomes canonicos (fallback = "Vocation N")
--    para o caso do parser server->client ser adicionado depois.
--  * highscore: opcode client->server AUSENTE (ver cabecalho). No-op
--    guardado para os cliques de filtro/paginacao nao quebrarem a UI.
-- Assignment em singleton segue o padrao ja usado em game_helper
-- (g_ui.getActionTimer = ..., g_mouse.updateGrabber = ...); envolto em
-- pcall por seguranca.
local vocationNames = {
  [0] = "None",
  [1] = "Sorcerer",
  [2] = "Druid",
  [3] = "Paladin",
  [4] = "Knight",
  [5] = "Master Sorcerer",
  [6] = "Elder Druid",
  [7] = "Royal Paladin",
  [8] = "Elite Knight",
}
pcall(function()
  if g_game and not g_game.getVocationName then
    g_game.getVocationName = function(id)
      return vocationNames[id] or ('Vocation ' .. tostring(id))
    end
  end
  if g_game and not g_game.highscore then
    g_game.highscore = function(...)
      -- Opcode nao implementado neste fork -- ver relatorio do porte.
      if g_logger and g_logger.info then
        pcall(function() g_logger.info("[highscores] g_game.highscore chamado, mas o opcode nao existe neste fork (stub).") end)
      end
    end
  end
end)

local highscoresWindow
local gameworldbox
local vocationbox
local categorybox
local highscoreTable
local highscoresButton

local pvpTypesById = {
  ["openPvpCheck"] = 0,
  ["optionalPvpCheck"] = 1,
  ["hardcorePvpCheck"] = 2,
  ["retroOpenPvpCheck"] = 3,
  ["retroHardcorePvpCheck"] = 4,
}

function init()
  pcall(function()
    highscoresWindow = g_ui.displayUI('highscores')
    highscoresWindow:hide()

    connect(g_game, {
      onGameEnd = offline,
      onHighscores = onHighscores,
    })

    initInterface()

    -- game_sidebuttons nao existe aqui, entao nao ha botao para abrir a
    -- janela. Segue o padrao do game_dailyreward: um toggle no topmenu.
    -- Imagem existente ('skills') para nao quebrar por asset ausente --
    -- nao ha topbutton "highscores" neste fork.
    if modules.client_topmenu and modules.client_topmenu.addRightGameToggleButton then
      highscoresButton = modules.client_topmenu.addRightGameToggleButton(
        'highscoresButton', tr('Highscores'), '/images/topbuttons/skills', toggle)
    end
  end)
end

function terminate()
  pcall(function()
    disconnect(g_game, {
      onGameEnd = offline,
      onHighscores = onHighscores,
    })

    if highscoresButton then
      highscoresButton:destroy()
      highscoresButton = nil
    end

    if highscoresWindow then
      highscoresWindow:destroy()
      highscoresWindow = nil
    end
  end)
end

function toggle()
  if not highscoresWindow then return end
  if highscoresWindow:isVisible() then
    hide()
  else
    show()
  end
end

function hide()
  highscoresWindow:hide()
  g_client.setInputLockWidget(nil)
  setSideButtonVisible("highscoresDialog", false)
end

function show()
  highscoresWindow:show(true)
  highscoresWindow:focus()
  g_client.setInputLockWidget(highscoresWindow)
  setSideButtonVisible("highscoresDialog", true)
  g_game.highscore(0, 0, 0xFFFFFFFF, g_game.getWorldName(), 1, 20)
end

function offline()
  if isSideButtonVisible("highscoresDialog") then
    setSideButtonVisible("highscoresDialog", false)
  end
  hide()
end

function initInterface()
  highscoreTable = highscoresWindow.highscoreList
  gameworldbox = highscoresWindow.filters.gameworldbox
  vocationbox = highscoresWindow.filters.vocationbox
  categorybox = highscoresWindow.filters.categorybox
end

local function getHours(seconds)
  return math.floor((seconds/60)/60)
end

local function getMinutes(seconds)
  return math.floor(seconds/60)
end

local function getSeconds(seconds)
  return seconds%60
end

local function getTimeinWords(secs)
  local hours, minutes, seconds = getHours(secs), getMinutes(secs), getSeconds(secs)
  if (minutes > 59) then
    minutes = minutes-hours*60
  end

  local timeStr = ''

  if hours > 0 then
    timeStr = timeStr .. ' hours '
  end

  if minutes > 0 then
    timeStr = timeStr .. minutes .. ' minutes'
  elseif seconds > 0 then
    timeStr =  seconds .. ' seconds'
  end

  return timeStr
end

-- Le o estado ATUAL dos checkboxes de World Type. Era um bloco inline dentro de
-- onHighscores, o que congelava o valor no momento da RESPOSTA: marcar um
-- checkbox e clicar Submit reenviava o filtro antigo ate a proxima atualizacao.
local function montarPvpTypes()
  local s = ""
  for checkboxId, typeId in pairs(pvpTypesById) do
    local checkbox = highscoresWindow and highscoresWindow:recursiveGetChildById(checkboxId)
    if checkbox and checkbox:isChecked() then
      if s ~= "" then s = s .. "," end
      s = s .. typeId
    end
  end
  return s
end

local function getIndex(tb, value)
  for index, name in pairs(tb) do
    if name == value then
      return index
    end
  end

  return 1
end

function onHighscores(worlds, selectedWorld, vocations, selectedVocation, categories, selectedCategory, page, pages, characters, lastUpdate)
  gameworldbox:clearOptions()
  gameworldbox:addOption("All Game Worlds")
  for id, world in pairs(worlds) do
    gameworldbox:addOption(world)
  end

  gameworldbox:setCurrentOption(selectedWorld, false)

  vocationbox:clearOptions()
  for id, vocation in pairs(vocations) do
    vocationbox:addOption(vocation)
  end
  vocationbox:setCurrentOption(vocations[selectedVocation], false)

  categorybox:clearOptions()
  local sortedCategories = table.copy(categories)
  table.sort(sortedCategories)

  for id, option in pairs(sortedCategories) do
    categorybox:addOption(option)
  end
  categorybox:setCurrentOption(categories[selectedCategory], false)

  highscoreTable:destroyChildren()
  for id, character in pairs(characters) do
    local widget = g_ui.createWidget('ListHighscore', highscoreTable)
    widget.rank:setText(character[1])
    widget.rank:setColor("#c0c0c0")
    widget.name:setText(character[2])
    widget.name:setColor("#c0c0c0")
    -- A lista de vocacoes vem no proprio pacote, com os ids do RubinOT -- e a
    -- fonte autoritativa. O g_game.getVocationName aqui e um shim com a tabela
    -- padrao do Tibia (1..8) e so serve de ultimo recurso: os ids promovidos
    -- deste servidor (13, por exemplo) nao existem nela.
    widget.vocation:setText(vocations[character[3]] or g_game.getVocationName(character[3]))
    widget.vocation:setColor("#c0c0c0")
    widget.gameworld:setText(short_text(character[4], 8))
    widget.gameworld:setColor("#c0c0c0")
    widget.level:setText(character[5])
    widget.level:setColor("#c0c0c0")
    widget:setBackgroundColor((id % 2 == 0 and '#484848' or '#414141'))
    widget.points:setText(comma_value(character[7]))
    widget.points:setColor("#c0c0c0")
    if character[6] then
      widget.rank:setColor("#60f860")
      widget.name:setColor("#60f860")
      widget.vocation:setColor("#60f860")
      widget.gameworld:setColor("#60f860")
      widget.points:setColor("#60f860")
    end
  end

  local rest = 20 - #highscoreTable:getChildren()
  if rest > 0 then
    for i = 1, rest do
      local widget = g_ui.createWidget('ListHighscore', highscoreTable)
      widget:setBackgroundColor((i % 2 == 0 and '#484848' or '#414141'))
    end
  end

  highscoresWindow.page:setText(string.format("%d / %d", page, pages))
  highscoresWindow.page:setColor("#c0c0c0")
  highscoresWindow.lastUpdate:setText("Last Update: "..getTimeinWords(os.time() - lastUpdate) .. " ago")
  highscoresWindow.lastUpdate:setColor("#909090")

  -- buttons
  local m_seletecdWorld = selectedWorld
  if m_seletecdWorld == "All Game Worlds" then
    m_seletecdWorld = ""
  end

  local stringPvpTypes = montarPvpTypes()

  highscoresWindow.showOwnRank.onClick = function()
    g_game.highscore(1, getIndex(categories, categorybox:getCurrentOption().text), getIndex(vocations, vocationbox:getCurrentOption().text), m_seletecdWorld, 1, 20, montarPvpTypes())
  end
  highscoresWindow.first.onClick = function()
    g_game.highscore(0, selectedCategory, selectedVocation, m_seletecdWorld, 1, 20, stringPvpTypes)
  end
  highscoresWindow.prevButton.onClick = function()
    g_game.highscore(0, selectedCategory, selectedVocation, m_seletecdWorld, math.max(1, page -1), 20, stringPvpTypes)
  end
  highscoresWindow.nextButton.onClick = function()
    g_game.highscore(0, selectedCategory, selectedVocation, m_seletecdWorld, math.min(pages, page +1), 20, stringPvpTypes)
  end
  highscoresWindow.last.onClick = function()
    g_game.highscore(0, selectedCategory, selectedVocation, m_seletecdWorld, pages, 20, stringPvpTypes)
  end


  highscoresWindow.filters.submit.onClick = function()
    local m_seletecdWorld = gameworldbox:getCurrentOption().text
    if m_seletecdWorld == "All Game Worlds" then
      m_seletecdWorld = ""
    end
    g_game.highscore(0, getIndex(categories, categorybox:getCurrentOption().text), getIndex(vocations, vocationbox:getCurrentOption().text), m_seletecdWorld, 1, 20, montarPvpTypes())
  end
end
