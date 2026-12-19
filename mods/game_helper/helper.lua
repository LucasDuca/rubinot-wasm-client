-- DEPENDENCIAS DO CLIENT OFICIAL QUE ESTE FORK NAO TEM ----------------------
-- Tres coisas vinham de modulos do client oficial (gamelib/spells.lua e
-- gamelib/core/player.lua) que nao existem aqui. Em vez de trazer os modulos
-- inteiros -- que puxariam mais dependencias -- fica so o que o helper usa.

-- 1) SpellAreas: tabela de formatos de area, copiada do gamelib oficial.
SpellAreas = {
    AREA_BEAM5 = {
        {1},
        {1},
        {1},
        {1},
        {1},
        {3}
    },
    AREA_BEAM6 = {
        {1},
        {1},
        {1},
        {1},
        {1},
        {1},
        {3}
    },
    AREA_BEAM7 = {
        {1},
        {1},
        {1},
        {1},
        {1},
        {1},
        {1},
        {3}
    },
    AREA_BEAM8 = {
        {1},
        {1},
        {1},
        {1},
        {1},
        {1},
        {1},
        {1},
        {3}
    },
    AREA_SQUAREWAVE1 = {
        {1, 1, 1},
        {0, 3, 0}
    },
    AREA_SQUAREWAVE3 = {
        {1, 1, 1},
        {1, 1, 1},
        {0, 1, 0},
        {0, 3, 0}
    },
    AREA_SQUAREWAVE4 = {
        {1, 1, 1},
        {1, 1, 1},
        {1, 1, 1},
        {0, 1, 0},
        {0, 1, 0},
        {0, 3, 0}
    },
    AREA_SQUAREWAVE5 = {
        {1, 1, 1, 1, 1},
        {0, 1, 1, 1, 0},
        {0, 1, 1, 1, 0},
        {0, 0, 1, 0, 0},
        {0, 0, 3, 0, 0}
    },
    AREA_SQUAREWAVE6 = {
        {1, 1, 1, 1, 1},
        {1, 1, 1, 1, 1},
        {0, 1, 1, 1, 0},
        {0, 1, 1, 1, 0},
        {0, 0, 1, 0, 0},
        {0, 0, 3, 0, 0}
    },
    --Circles
    AREA_CIRCLE1X1 = {
        {1, 1, 1},
        {1, 3, 1},
        {1, 1, 1},
    },
    AREA_CIRCLE2X2 = {
        {0, 1, 1, 1, 0},
        {1, 1, 1, 1, 1},
        {1, 1, 3, 1, 1},
        {1, 1, 1, 1, 1},
        {0, 1, 1, 1, 0}
    },
    AREA_CIRCLE3X3 = {
        {0, 0, 1, 1, 1, 0, 0},
        {0, 1, 1, 1, 1, 1, 0},
        {1, 1, 1, 1, 1, 1, 1},
        {1, 1, 1, 3, 1, 1, 1},
        {1, 1, 1, 1, 1, 1, 1},
        {0, 1, 1, 1, 1, 1, 0},
        {0, 0, 1, 1, 1, 0, 0}
    },
    AREA_CIRCLE5X5 = {
        {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0},
        {0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0},
        {0, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0},
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0},
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0},
        {1, 1, 1, 1, 1, 3, 1, 1, 1, 1, 1},
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0},
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0},
        {0, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0},
        {0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0},
        {0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0}
    },
    AREA_CIRCLE6X6 = {
        {0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0},
        {0, 0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0, 0},
        {0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0},
        {0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0},
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0},
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0},
        {1, 1, 1, 1, 1, 1, 3, 1, 1, 1, 1, 1, 1},
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0},
        {0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0},
        {0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0},
        {0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0},
        {0, 0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0, 0},
        {0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0}
    },
    AREA_RING_BURST3 = {
        { 0, 0, 0, 1, 1, 1, 0, 0, 0 },
        { 0, 0, 1, 1, 1, 1, 1, 0, 0 },
        { 0, 1, 1, 1, 1, 1, 1, 1, 0 },
        { 1, 1, 1, 0, 0, 0, 1, 1, 1 },
        { 1, 1, 1, 0, 3, 0, 1, 1, 1 },
        { 1, 1, 1, 0, 0, 0, 1, 1, 1 },
        { 0, 1, 1, 1, 1, 1, 1, 1, 0 },
        { 0, 0, 1, 1, 1, 1, 1, 0, 0 },
        { 0, 0, 0, 1, 1, 1, 0, 0, 0 },
    },
    AREA_BURSTWAVE1 = {
        {0, 1, 1, 1, 0},
        {1, 1, 1, 1, 1},
        {1, 1, 3, 1, 1},
        {0, 1, 0, 1, 0}
    },
    AREA_FLURRYWAVE = {
      {0, 0, 1, 0, 0},
      {0, 1, 1, 1, 0},
      {0, 1, 1, 1, 0},
      {0, 1, 3, 1, 0},
    },
    AREA_GREATER_FLURRYWAVE = {
        {0, 0, 1, 0, 0},
        {0, 1, 1, 1, 0},
        {0, 1, 1, 1, 0},
        {1, 1, 1, 1, 1},
        {0, 1, 3, 1, 0}
     },
    AREA_SHORTWAVE4 = {
        {0, 1, 1, 1, 0},
        {1, 1, 1, 1, 1},
        {1, 1, 1, 1, 1},
        {1, 1, 1, 1, 1},
        {1, 1, 3, 1, 1},
    }
      
}

-- 2) LoadedPlayer: o oficial guarda id/nome/vocacao do char carregado. Aqui
-- o helper so precisa identificar o personagem para gravar a config dele.
LoadedPlayer = LoadedPlayer or {}
function LoadedPlayer:isLoaded()
  return g_game.isOnline() and g_game.getLocalPlayer() ~= nil
end
function LoadedPlayer:getId()
  local p = g_game.getLocalPlayer()
  -- Nome em vez de id numerico: e estavel entre sessoes, que e o que importa
  -- para o caminho do arquivo. O id de criatura muda a cada login.
  return p and p:getName() or "desconhecido"
end
function LoadedPlayer:getName() return self:getId() end

-- 10) LocalPlayer:isInProtectionZone(): metodo do oficial que nao existe aqui.
-- O macro do Shooter/Healer chamava a cada frame e estourava, por isso ligar
-- "Auto Target"/"Shooter Helper" nao surtia efeito. PZ e o bit 16384 (PlayerStates.Pz)
-- do getStates(). Uso bit32, que o gamelib deste fork ja usa.
if LocalPlayer and not LocalPlayer.isInProtectionZone then
  function LocalPlayer:isInProtectionZone()
    local st = self.getStates and self:getStates() or 0
    return bit32.band(st, PlayerStates and PlayerStates.Pz or 16384) ~= 0
  end
end

-- isInPz: alias de isInProtectionZone. O checkAutoHaste usa esse nome curto.
if LocalPlayer and not LocalPlayer.isInPz then
  function LocalPlayer:isInPz() return self:isInProtectionZone() end
end

-- 9) SpellRunesData + Spells.getRuneSpellByItem: dados de runa (por id de item)
-- do gamelib oficial. Sem eles o seletor de RUNA nao listava nada
-- ("attempt to call field 'getRuneSpellByItem' (a nil value)").
SpellRunesData = {
	[3172] = {id = 26, group = 1, name = 'Poison Field', exhaustion = 2000},
	[3173] = {id = 91, group = 1, name = 'Poison Bomb', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE1X1},
	[3176] = {id = 32, group = 1, name = 'Poison Wall', exhaustion = 2000},
	[3188] = {id = 25, group = 1, name = 'Fire Field', exhaustion = 2000},
	[3192] = {id = 17, group = 1, name = 'Fire Bomb', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE1X1},
	[3190] = {id = 28, group = 1, name = 'Fire Wall', exhaustion = 2000},
	[3195] = {id = 50, group = 1, name = 'Soulfire', exhaustion = 2000},
	[3189] = {id = 15, group = 1, name = 'Fireball', exhaustion = 2000},
	[3191] = {id = 16, group = 1, name = 'Great Fireball', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE3X3},
	[3164] = {id = 27, group = 1, name = 'Energy Field', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE1X1}, 
	[3149] = {id = 55, group = 1, name = 'Energy Bomb', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE1X1},
	[3166] = {id = 33, group = 1, name = 'Energy Wall', exhaustion = 2000},
	[3174] = {id = 7, group = 1, name = 'Light Magic Missile', exhaustion = 2000},
	[3198] = {id = 8, group = 1, name = 'Heavy Magic Missile', exhaustion = 2000},
	[3200] = {id = 18, group = 1, name = 'Explosion', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE1X1},
	[3155] = {id = 21, group = 1, name = 'Sudden Death', exhaustion = 2000},
	[3158] = {id = 114, group = 1, name = 'Icicle', exhaustion = 2000},
	[3161] = {id = 115, group = 1, name = 'Avalanche', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE3X3},
	[3175] = {id = 116, group = 1, name = 'Stone Shower', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE3X3},
	[3202] = {id = 117, group = 1, name = 'Thunderstorm', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE3X3},
	[3179] = {id = 77, group = 1, name = 'Stalagmite', exhaustion = 2000},
	[3182] = {id = 130, group = 1, name = 'Holy Missile', exhaustion = 2000, vocations = {3, 7}},
	[3180] = {id = 86, group = 3, name = 'Magic Wall',exhaustion = 2000},
	[3156] = {id = 94, group = 3, name = 'Wild Growth', exhaustion = 2000, vocations = {2, 6}},
	[3153] = {id = 31, group = 3, name = 'Antidote', exhaustion = 2000},
	[3152] = {id = 4, group = 2, name = 'Intense Healing Rune', exhaustion = 1000},
	[3160] = {id = 5, group = 2, name = 'Ultimate Healing Rune', exhaustion = 1000},
	[3177] = {id = 12, group = 1, name = 'Convince Creature Rune', exhaustion = 2000},
	[3203] = {id = 83, group = 3, name = 'Animate Dead', exhaustion = 2000},
	[3197] = {id = 78, group = 3, name = 'Desintegrate', exhaustion = 2000},
	[3148] = {id = 30, group = 3, name = 'Destroy Field', exhaustion = 2000},
	[3178] = {id = 14, group = 3, name = 'Chameleon Rune', exhaustion = 2000},
	[3165] = {id = 54, group = 1, name = 'Paralyze', exhaustion = 6000, vocations = {2, 6}},
	[21351] = {id = 116, group = 1, name = 'Light Stone Shower', exhaustion = 2000, area = SpellAreas.AREA_CIRCLE3X3},
	[21352] = {id = 7, group = 1, name = 'Lightest Missile', exhaustion = 2000},
}
if Spells and not Spells.getRuneSpellByItem then
  function Spells.getRuneSpellByItem(itemId)
    return SpellRunesData[itemId]
  end
end

-- 8) UIWidget:setSpellPreviewTooltipById: no oficial mostra um tooltip rico com
-- o icone da spell; roda em TODA atribuicao (okFunc). Nao existe aqui, entao
-- okFunc estourava e os botoes Ok/Apply pareciam nao fazer nada. Versao
-- simples: tooltip de texto, que e o que importa para a funcao.
if UIWidget and not UIWidget.setSpellPreviewTooltipById then
  function UIWidget:setSpellPreviewTooltipById(spellId, text)
    self:setTooltip(text or "")
  end
end

-- 7) mouseGrabberWidget + g_mouse.updateGrabber: o oficial usa uma "mira" de
-- mouse para atribuir potion/exercise -- clica no slot, o cursor vira alvo, e
-- o proximo clique num item do inventario define a atribuicao. Este fork nao
-- tem nem o widget nem a funcao. Criamos um widget que cobre a tela e captura
-- o proximo clique; updateGrabber vira no-op porque grabMouse + onMouseRelease
-- ja fazem o trabalho.
if not mouseGrabberWidget then
  pcall(function()
    mouseGrabberWidget = g_ui.createWidget('UIWidget', rootWidget)
    mouseGrabberWidget:setId('helperMouseGrabber')
    mouseGrabberWidget:setVisible(false)
    mouseGrabberWidget:setFocusable(false)
    mouseGrabberWidget:fill('parent')
  end)
end
if g_mouse and not g_mouse.updateGrabber then
  g_mouse.updateGrabber = function() end
end

-- 6) Spells.getImageClipNormal: o oficial recorta o sheet de icones em 20
-- colunas de 32px; o nosso sheet e de 12 colunas (Spells.getImageClip). Usar a
-- conta do oficial recortaria o icone errado contra a NOSSA imagem, entao
-- apontamos para o nosso getImageClip.
if Spells and not Spells.getImageClipNormal then
  Spells.getImageClipNormal = Spells.getImageClip
end

-- Spells.getPrimaryGroup: menor id de grupo da spell. Roda por spell no loop
-- do seletor; sem ela estourava depois do 1o item e so vinha UM spell.
if Spells and not Spells.getPrimaryGroup then
  function Spells.getPrimaryGroup(spell)
    local indexes = {}
    for k in pairs(spell.group or {}) do table.insert(indexes, k) end
    table.sort(indexes)
    return indexes[1] or -1
  end
end

-- Spells.getSpellByClientId: acha a spell pelo id, varrendo SpellInfo. Usado
-- no okFunc (Ok/Apply); sem ela o Ok do spell de ATAQUE estourava.
if Spells and not Spells.getSpellByClientId then
  function Spells.getSpellByClientId(id)
    for profile, data in pairs(SpellInfo) do
      for k, spell in pairs(data) do
        if spell.id == id then return spell, profile, k end
      end
    end
    return nil
  end
end

-- g_ui.getActionTimer: tempo desde a ultima acao do usuario (AFK). Nao existe
-- aqui e o macro do shooter/healer o chamava a cada frame. Devolve 0 = nunca
-- AFK, que e o comportamento seguro (nao desliga sozinho).
if g_ui and not g_ui.getActionTimer then
  g_ui.getActionTimer = function() return 0 end
end

-- getHarmony (LocalPlayer) e getCollisionSquare (Creature): metodos que o
-- macro do shooter chama a cada frame e que este fork nao tem, por isso
-- ativar o shooter/auto-target nao atacava nada. Harmony e mecanica de monk
-- (0 para outras vocacoes); collisionSquare e o tamanho do alvo (1 = normal).
if LocalPlayer and not LocalPlayer.getHarmony then
  function LocalPlayer:getHarmony() return 0 end
end
if Creature and not Creature.getCollisionSquare then
  function Creature:getCollisionSquare() return 1 end
end

-- 4) translateVocation: mapeia o id de vocacao do servidor para a base que o
-- helper usa (8=EK, 7=RP, 5=MS, 6=ED, 9=EM). Copiado do gamelib oficial.
function translateVocation(id)
  -- RubinOT (mage promovido = 13), nao a do fork. Base 1-5 e promovido 11-15.
  -- Mapeia para a canonica que SpellInfo.vocations usa (5 MS casa com 13).
  if id == 1 or id == 11 then return 8
  elseif id == 2 or id == 12 then return 7
  elseif id == 3 or id == 13 then return 5
  elseif id == 4 or id == 14 then return 6
  elseif id == 5 or id == 15 then return 9
  end
  return 0
end

-- 5) m_interface: no oficial e a referencia do game_interface. Aqui delega ao
-- nosso modules.game_interface (que tem getRootPanel/getRightPanel) e cobre o
-- unico metodo ausente, addToPanels -- usado so para docar o tracker lateral.
-- Sem um MiniWindowContainer proprio, devolve false: o tracker nao doca, mas
-- isso nao afeta a janela principal.
m_interface = setmetatable({
  addToPanels = function() return false end,
}, {
  __index = function(_, k)
    local gi = modules.game_interface
    return gi and gi[k] or nil
  end
})


-- 3) getInventoryCount(itemId) -- metodo de Player do client oficial, que este
-- fork nao tem. Aqui se conta percorrendo os containers abertos, que e a
-- informacao que o client realmente possui: o servidor so manda o conteudo de
-- container que esta aberto. Consequencia pratica: mochila fechada conta zero,
-- entao o helper considera que nao ha o item -- que e o comportamento seguro
-- (deixa de usar, em vez de tentar usar o que nao consegue ver).
local function contarNoInventario(itemId)
  if not itemId then return 0 end
  local total = 0
  local ok = pcall(function()
    for _, cont in pairs(g_game.getContainers() or {}) do
      for _, item in ipairs(cont:getItems() or {}) do
        if item:getId() == itemId then
          total = total + (item:getCount() or 1)
        end
      end
    end
  end)
  if not ok then return 0 end
  return total
end


-- ADAPTACAO PARA ESTE FORK -------------------------------------------------
-- g_client e do client oficial e nao existe aqui. A unica coisa usada dele e
-- setInputLockWidget, que prende o teclado num widget modal. Aproximado com
-- grabKeyboard, e o fallback por g_ui.resetKeyboardReceiver importa: se o
-- widget for destruido antes de soltar, o ungrab falha e o teclado fica preso
-- num ponteiro morto -- foi isso que travou a digitacao no chat pelo
-- game_dailyreward em 17/08.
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

-- game_actionbar deste fork nao tem as funcoes de hotkey do client oficial.
-- Em vez de espalhar "if modules.x and modules.x.y", uma ponte unica: chama se
-- existir, devolve nil se nao. nil e falso nos testes que o helper faz, entao
-- o efeito e "nenhuma hotkey esta em uso pelo actionbar" -- que e a verdade
-- aqui, ja que esse actionbar nao registra hotkeys.
local function __ab(fn, ...)
  local m = modules.game_actionbar
  if m and type(m[fn]) == 'function' then return m[fn](...) end
  return nil
end

local player = nil
local healingPanel = nil
local toolsPanel = nil
local mouseGrabberWidget = nil
local helper = nil
local helperTracker = nil
local helperRules = nil
local friendListWidget = nil
local granListWidget = nil
local hotkeyHelperStatus = false
local autoTargetOnHold = false
local multiUseExDelay = 0
local afkTime = 180
local autoTargetModes = {
  ["A"] = 1,
  ["B"] = 2,
  ["C"] = 3,
  ["D"] = 4,
  ["E"] = 5,
  ["F"] = 6,
  ["G"] = 7,
  ["H"] = 8,
  ["I"] = 9
}

local function deepCopy(original)
  local copy = {}
  for k, v in pairs(original) do
    if type(v) == "table" then
      copy[k] = deepCopy(v)
    else
      copy[k] = v
    end
  end
  return copy
end

local defaultShooterProfile = {
  spells = {
    {id = 0, percent = 0, creatures = 1, priority = 1, forceCast = false, selfCast = false},
    {id = 0, percent = 0, creatures = 1, priority = 2, forceCast = false, selfCast = false},
    {id = 0, percent = 0, creatures = 1, priority = 3, forceCast = false, selfCast = false},
    {id = 0, percent = 0, creatures = 1, priority = 4, forceCast = false, selfCast = false},
    {id = 0, percent = 0, creatures = 1, priority = 5, forceCast = false, selfCast = false},
  },
  runes = {
    {id = 0, creatures = 1, priority = 6, forceCast = false},
    {id = 0, creatures = 1, priority = 7, forceCast = false},
  },
  autoTargetMode = autoTargetModes['F']
}

local foodConfig = {id = "food", exhaustion = 1000}
local potionConfig = {id = "potion", exhaustion = 1000}

local helperEvents = {
  helperCycleEvent = nil,
  helperCycleTimer = 50
}

local timers = {
  checkHealthHealing = 0,
  checkMana = 0,
  routineChecks = 0,
  checkFriendHealing = 0,
  checkAutoHaste = 0,
  checkMagicShooter = 0,
  checkAutoTarget = 0,
  checkExerciseEvent = 0
}

local eventTable = {
  checkHealthHealing = { interval = 250, action = nil },
  checkMana = { interval = 100, action = nil },
  routineChecks = { interval = 1000, action = nil },
  checkFriendHealing = { interval = 250, action = nil },
  checkAutoHaste = { interval = 500, action = nil },
  checkMagicShooter = { interval = 100, action = nil },
  checkAutoTarget = { interval = 250, action = nil },
  checkExerciseEvent = { interval = 10000, action = nil }
}

local spellsCooldown = {}
local function getSpellCooldown(spellId)
  return spellsCooldown[spellId] or 0
end

local groupsCooldown = {}
local function getGroupSpellCooldown(groupId)
  return groupsCooldown[groupId] or 0
end

local function getDistanceBetween(p1, p2)
  return math.max(math.abs(p1.x - p2.x), math.abs(p1.y - p2.y))
end

local function positionCompare(position1, position2)
  return position1.x == position2.x and position1.y == position2.y and position1.z == position2.z
end

local function playerHasSpell(player, spellId)
  local spells = player:getSpells()
  -- Se o servidor nao reporta a lista de aprendidas (m_spells vazio), nao da
  -- para filtrar por "aprendida" -- mostrar tudo e melhor que lista vazia.
  if not spells or #spells == 0 then return true end
  return table.contains(spells, spellId)
end

local function numberToOrdinal(n)
  local lastDigit = n % 10
  local lastTwoDigits = n % 100
  if lastTwoDigits >= 11 and lastTwoDigits <= 13 then
    return tostring(n) .. "th"
  end
  if lastDigit == 1 then
    return tostring(n) .. "st"
  elseif lastDigit == 2 then
    return tostring(n) .. "nd"
  elseif lastDigit == 3 then
    return tostring(n) .. "rd"
  else
    return tostring(n) .. "th"
  end
end

local function isWithinReach(playerPos, targetPos)
  if type(targetPos) ~= "table" then
    return false
  end

  local deltaX = math.abs(playerPos.x - targetPos.x)
  local deltaY = math.abs(playerPos.y - targetPos.y)
  local withinX = deltaX <= 7
  local withinY = deltaY <= 5
  return withinX and withinY and playerPos.z == targetPos.z
end

local spectators = {}

helperConfig = {
  spells = {
    { id = 0, percent = 80 },
    { id = 0, percent = 80 },
    { id = 0, percent = 80 }
  },
  potions = {
    { id = 0, percent = 50, priority = 0 },
    { id = 0, percent = 50, priority = 0 },
    { id = 0, percent = 50, priority = 0 }
  },
  training = {
    {id = 0, percent = 0, enabled = false }
  },
  haste = {
    {id = 0, enabled = false, safecast = false }
  },
  friendhealing = {
    {name = "", percent = 0, enabled = false },
    {name = "", percent = 0, enabled = false }
  },
  gransiohealing = {
    {name = "", percent = 0, enabled = false },
    {name = "", percent = 0, enabled = false }
  },

  shooterProfiles = {
    ["Default"] = defaultShooterProfile
  }, 
  selectedShooterProfile = "Default",

  terms = false,
  autoEatFood = false,
  autoReconnect = false,
  autoChangeGold = false,
  magicShooterEnabled = false,
  magicShooterOnHold = false,
  autoTargetEnabled = false,
  autoTargetMode = autoTargetModes['F'],
  currentLockedTargetId = 0
}

local foodIds = {
  3577, 3578, 3579, 3581, 3582, 3583, 3585, 3586, 3587,
  3588, 3589, 3592, 3595, 3597, 3600, 3601, 3602, 3606,
  3607, 3723, 3724, 3725, 3728, 3731, 3732, 8011, 8014,
  8016, 8017, 12310, 14085, 17457, 17820, 17821, 21143,
  21144, 21146, 23535, 23545, 24382
}

local infiniteFoodIds = {
  61615, 61672, 61930, 62184, 62267, 62268, 63235, 63314,
  63723, 64356, 64568, 65027, 65026, 65587
}

local exerciseDummies = {
  28558, 28559, 28560, 28561, 28562, 28563, 28564, 28565,
  61621, 61622, 61623, 61624, 61698, 61699, 61892, 61893,
  61974, 61975, 62118, 62119, 62191, 62192, 62228, 62229,
  62294, 62295, 63249, 63250, 63713, 63721, 65028, 65036,
  65629, 65630
}

local exercises = {
  28552, 28553, 28554, 28555, 28556, 28557, 35279, 35280,
  35281, 35282, 35283, 35284, 35285, 35286, 35287, 35288,
  35289, 35290, 44064, 44065, 44066, 44067, 50292, 50293,
  50294, 50295, 62101, 62102, 62103, 62104, 62105, 62106,
  62107, 63492
}

-- spells that can be cast on both targets and self
local bothCastTypeSpells = {
  258
}

local ignoredSpellsIds = {
  [29]  = true,  -- Cure Poison
  [84]  = true,  -- Heal Friend
  [128] = true,  -- Heal Party
  [138] = true,  -- Ignite
  [139] = true,  -- Curse
  [140] = true,  -- Electrify
  [141] = true,  -- Inflict Wound
  [142] = true,  -- Envenom
  [143] = true,  -- Holy Flash
  [144] = true,  -- Cure Bleeding
  [145] = true,  -- Cure Burning
  [146] = true,  -- Cure Electrification
  [147] = true,  -- Cure Curse
  [159] = true,  -- Recovery
  [160] = true,  -- Intense Recovery
  [242] = true,  -- Nature's Embrace
  [274] = true,  -- Virtue of Harmony
  [275] = true,  -- Virtue of Justice
  [276] = true,  -- Virtue of Sustain
  [296] = true,  -- Mass Spirit Mend
  [297] = true,  -- Restore Balance
}

local ignoredTrainingSpells = {
  [1]   = true,  -- Light Healing
  [2]   = true,  -- Intense Healing
  [9]   = true,  -- Summon Creature
  [29]  = true,  -- Cure Poison
  [36]  = true,  -- Salvation
  [38]  = true,  -- Creature Illusion
  [82]  = true,  -- Mass Healing
  [84]  = true,  -- Heal Friend
  [93]  = true,  -- Challenge
  [123] = true,  -- Wound Cleansing
  [125] = true,  -- Divine Healing
  [128] = true,  -- Heal Party
  [133] = true,  -- Blood Rage
  [135] = true,  -- Sharpshooter
  [138] = true,  -- Ignite
  [139] = true,  -- Curse
  [140] = true,  -- Electrify
  [141] = true,  -- Inflict Wound
  [142] = true,  -- Envenom
  [143] = true,  -- Holy Flash
  [144] = true,  -- Cure Bleeding
  [145] = true,  -- Cure Burning
  [146] = true,  -- Cure Electrification
  [147] = true,  -- Cure Curse
  [158] = true,  -- Intense Wound Cleansing
  [159] = true,  -- Recovery
  [160] = true,  -- Intense Recovery
  [170] = true,  -- Bruise Bane
  [172] = true,  -- Magic Patch
  [237] = true,  -- Chivalrous Challenge
  [238] = true,  -- Divine Dazzle
  [239] = true,  -- Fair Wound Cleansing
  [241] = true,  -- Restoration
  [242] = true,  -- Nature's Embrace
  [243] = true,  -- Expose Weakness
  [244] = true,  -- Sap Strength
  [268] = true,  -- Divine Empowerment
  [277] = true,  -- Mentor Other
  [280] = true,  -- Balanced Brawl
}

local potionWhitelist = {
  {id = 268, name = "Mana Potion", type = "mana"},
  {id = 237, name = "Strong Mana Potion", type = "mana"},
  {id = 238, name = "Great Mana Potion", type = "mana"},
  {id = 23373, name = "Ultimate Mana Potion", type = "mana"},
  {id = 266, name = "Health Potion", type = "health"},
  {id = 236, name = "Strong Health Potion", type = "health"},
  {id = 239, name = "Great Health Potion", type = "health"},
  {id = 7643, name = "Ultimate Health Potion", type = "health"},
  {id = 23375, name = "Supreme Health Potion", type = "health"},
  {id = 7642, name = "Great Spirit Potion", type = "health"},
  {id = 23374, name = "Ultimate Spirit Potion", type = "health"},
  {id = 7876, name = "Small Health Potion", type = "health"}
}

local hasteWhiteList = {
  [9] = {6, 39}, -- em
  [8] = {6, 131}, -- ek
  [7] = {6, 134}, -- rp
  [6] = {6, 39}, -- ed
  [5] = {6, 39}, -- ms
  [0] = {}, -- rook
}


local function initReal()
  connect(LocalPlayer, {
    onPartyMembersChange = onPartyMembersChange,
	})

  connect(g_game, {
		onGameStart = online,
		onGameEnd = offline,
    onSpellCooldown = onSpellCooldown,
    onSpellGroupCooldown = onSpellGroupCooldown,
    onUpdateSpellArea = onUpdateSpellArea,
    onPartyDataUpdate = onPartyDataUpdate,
    onPartyDataClear = onPartyDataClear,
    onMultiUseCooldown = onMultiUseCooldown,
	})

  connect(Creature, {
    onAppear = onCreatureAppear,
    onDisappear = onCreatureDisappear,
  })

  -- Botao na lista lateral. No client oficial quem cria e o game_sidebuttons,
  -- que este fork nao tem; aqui os botoes ficam no client_topmenu.
  helperButton = modules.client_topmenu.addRightGameToggleButton(
    'helperButton', tr('RTC Helper'), '/images/topbuttons/helper', toggle)
  -- Confirmacao no log: sem isto nao da para distinguir "o botao nao foi
  -- criado" de "foi criado e nao esta visivel na grade".
  g_logger.error("[helper] botao criado: " .. tostring(helperButton ~= nil) ..
                 " | pai: " .. tostring(helperButton and helperButton:getParent()
                 and helperButton:getParent():getId() or "?"))

  -- As variaveis $var-* e o estilo NewHeadlessWindow vem do data/styles do
  -- client oficial, que este fork nao tem. base.otui traz so o que o helper
  -- usa (7 variaveis e um estilo). Sem isto o helper.otui inteiro falha e
  -- createWidget devolve nil para todos os widgets dele.
  --
  -- A fonte foi trocada: o oficial usa "Verdana Bold-11px", que aqui nao
  -- existe -- fonte inexistente derruba o estilo do mesmo jeito.
  g_ui.importStyle('styles/base')

  helper = g_ui.displayUI('styles/helper')
  helperTracker = g_ui.createWidget('HelperTracker')
  helperRules =  g_ui.createWidget('HelperRules', rootWidget)
  helperRules:hide()
  helperTracker:setup()
  helperTracker:close()

  player = g_game.getLocalPlayer()
  hide()
  healingPanel = helper.contentPanel:getChildById('healingPanel')
  toolsPanel = helper.contentPanel:getChildById('toolsPanel')
  healingPanel = helper.contentPanel:getChildById('healingPanel')
  potionButton2 = healingPanel:recursiveGetChildById("potionButton2")
  rmvPotionPercentButton2 = healingPanel:recursiveGetChildById("rmvPotionPercentButton2")
  potionPercentBg2 = healingPanel:recursiveGetChildById("potionPercentBg2")
  addPotionPercentButton2 = healingPanel:recursiveGetChildById("addPotionPercentButton2")
  priority2 = healingPanel:recursiveGetChildById("priority2")
  friendHealingPanel = healingPanel:recursiveGetChildById("friendHealingPanel")
  granSioPanel = healingPanel:recursiveGetChildById("granSioPanel")
  spellButton2 = healingPanel:recursiveGetChildById("spellButton2")
  rmvPercentButton2 = healingPanel:recursiveGetChildById("rmvPercentButton2")
  spellPercentBg2 = healingPanel:recursiveGetChildById("spellPercentBg2")
  addPercentButton2 = healingPanel:recursiveGetChildById("addPercentButton2")
  healPanel = helper.contentPanel.healingPanel.healingPanel
  priorityButton1 = healingPanel:recursiveGetChildById("priority0")
  priorityButton2 = healingPanel:recursiveGetChildById("priority1")
  priorityButton3 = healingPanel:recursiveGetChildById("priority2")
  equipPanel = toolsPanel:recursiveGetChildById("equipPanel")
  shooterPanel = helper.contentPanel:getChildById('shooterPanel')
  runePanel = shooterPanel:recursiveGetChildById("runePanel")
  attackSpellPanel3 = shooterPanel:recursiveGetChildById("attackSpellPanel3")
  attackSpellPanel4 = shooterPanel:recursiveGetChildById("attackSpellPanel4")
  spellPanel = shooterPanel:recursiveGetChildById("spellPanel")
  enableButtons = shooterPanel:recursiveGetChildById("enableButtons")
  presetsPanel = shooterPanel:recursiveGetChildById('presetsPanel')
  friendListWidget = healingPanel:recursiveGetChildById('friendList')
  granListWidget = healingPanel:recursiveGetChildById('friendList2')
  helperTabs = helper.contentPanel.optionsTabBar

  botStatus()

  mouseGrabberWidget = g_ui.createWidget('UIWidget')
  mouseGrabberWidget:setVisible(false)
  mouseGrabberWidget:setFocusable(false)

  if g_game.isOnline() then
		online()
	end
end

local function terminateReal()
  if helperButton then
    helperButton:destroy()
    helperButton = nil
  end
  disconnect(LocalPlayer, {
    onPartyMembersChange = onPartyMembersChange,
	})

  disconnect(g_game, {
		onGameStart = online,
		onGameEnd = offline,
    onSpellCooldown = onSpellCooldown,
    onSpellGroupCooldown = onSpellGroupCooldown,
    onUpdateSpellArea = onUpdateSpellArea,
    onPartyDataUpdate = onPartyDataUpdate,
    onPartyDataClear = onPartyDataClear,
    onMultiUseCooldown = onMultiUseCooldown,
	})

  disconnect(Creature, {
    onAppear = onCreatureAppear,
    onDisappear = onCreatureDisappear,
  })

  if helper then
    g_keyboard.unbindKeyPress('Tab', toggleNextWindow, helper)
    helper:destroy()
    helper = nil
  end
end

function toggle()
  if helper:isVisible() then
    helper:hide()
  else
    helper:show(true)
    helper:raise()
    helper:focus()
    g_keyboard.bindKeyPress('Tab', toggleNextWindow, helper)
    loadMenu('healingMenu')
  end
end

function hide()
  if helper then
    g_keyboard.unbindKeyPress('Tab', toggleNextWindow, helper)
    helper:hide()
    saveSettings()
  end
end

function show()
  if helper then
    helper:show(true)
    helper:raise()
    helper:focus()
    g_keyboard.bindKeyPress('Tab', toggleNextWindow, helper)
    loadMenu('healingMenu')
  end
end

function helperCycleEvent()
  for eventName, eventData in pairs(eventTable) do
    timers[eventName] = timers[eventName] + helperEvents.helperCycleTimer
    if timers[eventName] >= eventData.interval then
      timers[eventName] = 0
      local func = eventData.action
      if func and type(func) == "function" then
        func()
      end
    end
  end
end

function online()
	player = g_game.getLocalPlayer()

  reset()
  loadSettings()
  loadProfileOptions()
  onLoadHelperData()

  helperConfig.currentLockedTargetId = 0
  helperEvents.helperCycleEvent = cycleEvent(helperCycleEvent, helperEvents.helperCycleTimer)

  resetPartyPanel()
end

function offline()
  local presets = presetsPanel:recursiveGetChildById('presets')
  if presets then
    presets:clear()
  end
  removeEvent(helperEvents.helperCycleEvent)
  hide()
  helperTracker:close()
  helperTracker:setParent(nil)
end

function onSpellCooldown(spellId, delay)
  spellsCooldown[spellId] = g_clock.millis() + delay

  -- Momentum fix: When the server resets a spell's cooldown (delay = 0),
  -- also reset the group cooldown for that spell's groups
  -- This ensures the caster can immediately use the spell again
  if delay == 0 then
    local spell = Spells.getSpellByClientId(spellId)
    if spell and spell.group then
      if type(spell.group) == "table" then
        for groupId, _ in pairs(spell.group) do
          groupsCooldown[groupId] = 0
        end
      else
        groupsCooldown[spell.group] = 0
      end
    end
  end
end

function onSpellGroupCooldown(groupId, delay)
  groupsCooldown[groupId] = g_clock.millis() + delay
end

function onMultiUseCooldown(time)
  multiUseExDelay = g_clock.millis() + time
end

function onUpdateSpellArea(energyWaveEnlarged)
  if energyWaveEnlarged then
    SpellInfo.Default["Energy Wave"].area = SpellAreas.AREA_SQUAREWAVE6
  else
    SpellInfo.Default["Energy Wave"].area = SpellAreas.AREA_SQUAREWAVE4
  end
end

function getShooterProfileCount()
  local i = 0
  for n, j in pairs(helperConfig.shooterProfiles) do
    i = i + 1
  end
  return i
end

function getShooterProfile()
  local profile = helperConfig.shooterProfiles[helperConfig.selectedShooterProfile]
  if not profile then
    return defaultShooterProfile
  end
  return profile
end

function loadMenu(menuId)
  local buttons = {
    healMenuButton = 'healingMenu',
    toolsMenuButton = 'toolsMenu',
    shooterMenuButton = 'shooterMenu'
  }

  for buttonName, buttonId in pairs(buttons) do
    local button = helper.contentPanel.optionsTabBar:getChildById(buttonId)
    if button then
      button:setChecked(false)
    end
  end

  local selectedButton = helper.contentPanel.optionsTabBar:getChildById(menuId)
  if selectedButton then
    selectedButton:setChecked(true)
  end

  local currentPlayer = g_game.getLocalPlayer()
  if not currentPlayer then
    -- If no player, just show default layout
    healingPanel:show(true)
    toolsPanel:hide()
    shooterPanel:hide()
    helper:setSize(tosize("295 240"))
    return
  end

  local vocationId = translateVocation(player:getVocation())

  if menuId == 'healingMenu' then
    healingPanel:show(true)
    toolsPanel:hide()
    shooterPanel:hide()
    if vocationId == 8 then -- Knight
      helper:setSize(tosize("295 278"))
      healPanel:setHeight(160)
      friendHealingPanel:setVisible(false)
      granSioPanel:setVisible(false)
      spellButton2:setVisible(true)
      rmvPercentButton2:setVisible(true)
      spellPercentBg2:setVisible(true)
      addPercentButton2:setVisible(true)
      potionButton2:setVisible(true)
      rmvPotionPercentButton2:setVisible(true)
      potionPercentBg2:setVisible(true)
      addPotionPercentButton2:setVisible(true)
      priority2:setVisible(true)
      priorityButton1:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
      priorityButton2:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
      priorityButton3:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
    elseif vocationId == 7 then -- Paladin
      helper:setSize(tosize("295 278"))
      friendHealingPanel:setVisible(false)
      granSioPanel:setVisible(false)
      healPanel:setHeight(160)
      rmvPercentButton2:setVisible(true)
      spellPercentBg2:setVisible(true)
      addPercentButton2:setVisible(true)
      potionButton2:setVisible(true)
      rmvPotionPercentButton2:setVisible(true)
      potionPercentBg2:setVisible(true)
      addPotionPercentButton2:setVisible(true)
      priority2:setVisible(true)
      priorityButton1:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.\nClick on this button to change the potion priority:\n  - Icon: Blue (Mana Priority)\n  - Icon: Red  (Health Priority)")
      priorityButton2:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.\nClick on this button to change the potion priority:\n  - Icon: Blue (Mana Priority)\n  - Icon: Red  (Health Priority)")
      priorityButton3:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.\nClick on this button to change the potion priority:\n  - Icon: Blue (Mana Priority)\n  - Icon: Red  (Health Priority)")
    elseif vocationId == 5 then -- Sorcerer
      helper:setSize(tosize("295 363"))
      healPanel:setHeight(120)
      friendHealingPanel:setVisible(true)
      granSioPanel:setVisible(false)
      friendHealingPanel.secondPanel.enableSio0:setText('Enable UH')
      friendHealingPanel.secondPanel.enableSio1:setText('Enable UH')
      rmvPercentButton2:setVisible(false)
      spellPercentBg2:setVisible(false)
      addPercentButton2:setVisible(false)
      potionButton2:setVisible(false)
      rmvPotionPercentButton2:setVisible(false)
      potionPercentBg2:setVisible(false)
      addPotionPercentButton2:setVisible(false)
      priority2:setVisible(false)
      priorityButton1:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
      priorityButton2:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
    elseif vocationId == 6 then -- Druid
      helper:setSize(tosize("295 490"))
      healPanel:setHeight(120)
      friendHealingPanel:setVisible(true)
      granSioPanel:setVisible(true)
      friendHealingPanel.secondPanel.enableSio0:setText('Enable Sio')
      friendHealingPanel.secondPanel.enableSio1:setText('Enable Sio')
      rmvPercentButton2:setVisible(false)
      spellPercentBg2:setVisible(false)
      addPercentButton2:setVisible(false)
      potionButton2:setVisible(false)
      rmvPotionPercentButton2:setVisible(false)
      potionPercentBg2:setVisible(false)
      addPotionPercentButton2:setVisible(false)
      priority2:setVisible(false)
      priorityButton1:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
      priorityButton2:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
    elseif vocationId == 9 then -- Monk
      helper:setSize(tosize("295 405"))
      healPanel:setHeight(160)
      friendHealingPanel:setVisible(true)
      granSioPanel:setVisible(false)
      friendHealingPanel.secondPanel.enableSio0:setText('Enable Sio')
      friendHealingPanel.secondPanel.enableSio1:setText('Enable Sio')
      rmvPercentButton2:setVisible(true)
      spellPercentBg2:setVisible(true)
      addPercentButton2:setVisible(true)
      potionButton2:setVisible(true)
      rmvPotionPercentButton2:setVisible(true)
      potionPercentBg2:setVisible(true)
      addPotionPercentButton2:setVisible(true)
      priority2:setVisible(true)
      priorityButton1:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.\nClick on this button to change the potion priority:\n  - Icon: Blue (Mana Priority)\n  - Icon: Red  (Health Priority)")
      priorityButton2:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.\nClick on this button to change the potion priority:\n  - Icon: Blue (Mana Priority)\n  - Icon: Red  (Health Priority)")
      priorityButton3:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.\nClick on this button to change the potion priority:\n  - Icon: Blue (Mana Priority)\n  - Icon: Red  (Health Priority)")
    else
      helper:setSize(tosize("295 240"))
      healPanel:setHeight(120)
      friendHealingPanel:setVisible(false)
      granSioPanel:setVisible(false)
      rmvPercentButton2:setVisible(false)
      spellPercentBg2:setVisible(false)
      addPercentButton2:setVisible(false)
      potionButton2:setVisible(false)
      rmvPotionPercentButton2:setVisible(false)
      potionPercentBg2:setVisible(false)
      addPotionPercentButton2:setVisible(false)
      priority2:setVisible(false)
      priorityButton1:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
      priorityButton2:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
    end
  elseif menuId == 'toolsMenu' then
    helper:setSize(tosize("295 275"))
    healingPanel:hide()
    shooterPanel:hide()
    toolsPanel:show(true)
  elseif menuId == 'shooterMenu' then
    healingPanel:hide()
    toolsPanel:hide()
    shooterPanel:show(true)
    if vocationId == 8 or vocationId == 9 then -- Knight
      helper:setSize(tosize("295 487"))
      runePanel:setVisible(false)
      spellPanel:setHeight(245)
      attackSpellPanel3:setVisible(true)
      attackSpellPanel4:setVisible(true)
      enableButtons:addAnchor(AnchorTop, 'spellPanel', AnchorBottom)
      enableButtons:setMarginTop(5)
    else
      helper:setSize(tosize("295 533"))
      runePanel:setVisible(true)
      spellPanel:setHeight(163)
      attackSpellPanel3:setVisible(false)
      attackSpellPanel4:setVisible(false)
      enableButtons:addAnchor(AnchorTop, 'prev', AnchorBottom)
      enableButtons:setMarginTop(5)
    end
  end
end

function onCreatureAppear(creature)
  if creature:isPlayer() then return end
  -- isSummon nao existe no Creature deste fork. Com a guarda, nenhuma
  -- criatura e descartada por esse motivo -- que e o comportamento seguro.
  if creature.isSummon and creature:isSummon() then return end
  if creature:getHealthPercent() <= 0 then return end
  if not spectators[creature:getId()] and creature:isMonster() then
    spectators[creature:getId()] = creature
  end
end

function onCreatureDisappear(creature)
  if spectators[creature:getId()] then
    spectators[creature:getId()] = nil
  end
end

--[[ Events ]]--
function assignTrainingSpell(button, isHaste)
  local radio = UIRadioGroup.create()
  window = g_ui.loadUI('styles/spell', g_ui.getRootWidget())
  if not window then
    return true
  end

  window:show(true)
  window:raise()
  window:focus()
  g_client.setInputLockWidget(window)
  helper:hide()

  local windowHeader = isHaste and "Assign Haste Spell" or "Assign Training Spell"
  window:setText(windowHeader)

  local playerVocation = translateVocation(player:getVocation())
  local spells = SpellInfo['Default']


  for spellName, spellData in pairs(spells) do
    repeat   -- envolve o corpo: break aqui = "continue" do laco
    if isHaste and not table.contains(hasteWhiteList[playerVocation], spellData.id) then
      break
    end

    if not isHaste and not (table.contains(Spells.getGroupIds(spellData), 3) or table.contains(Spells.getGroupIds(spellData), 2)) then
      break
    end

    if not isHaste and table.contains(hasteWhiteList[playerVocation], spellData.id) then
      break
    end

    if table.contains(spellData.vocations, playerVocation) and not ignoredTrainingSpells[spellData.id] then
      local widget = g_ui.createWidget('SpellPreview', window.contentPanel.spellList)
      local spellId = SpellIcons[spellData.icon][1]

      radio:addWidget(widget)
      widget:setId(spellData.id)
      widget:setText(spellName.."\n"..spellData.words)
      widget.voc = spellData.vocations
      widget.source = SpelllistSettings['Default'].iconsFolder
      widget.clip = Spells.getImageClipNormal(spellId, 'Default')
      widget.image:setImageSource(widget.source)
      widget.image:setImageClip(widget.clip)

      if spellData.level then
        widget.levelLabel:setVisible(true)
        widget.levelLabel:setText(string.format("Level: %d", spellData.level))
        if player:getLevel() < spellData.level then
          widget.image.gray:setVisible(true)
        end
      end

      local primaryGroup = Spells.getPrimaryGroup(spellData)
      if primaryGroup ~= -1 then
        local offSet = 1
        if primaryGroup == 2 then
          offSet = (23 * (primaryGroup - 1))
        elseif primaryGroup == 3 then
          offSet = (23 * (primaryGroup - 1)) - 1
        end
        widget.imageGroup:setImageClip(offSet .. " 25 20 20")
        widget.imageGroup:setVisible(true)
      end

      widget:setSpellPreviewTooltipById(spellData.id, spellName .. "\n" .. spellData.words)
    end

    until true   -- era ::continue:: (Lua 5.1 nao tem goto)
  end

  -- Order the spell list
  local widgets = window.contentPanel.spellList:getChildren()
  table.sort(widgets, function(a, b) return a:getText() < b:getText() end)
  for i, widget in ipairs(widgets) do
    window.contentPanel.spellList:moveChildToIndex(widget, i)
  end

  -- Callback of radio
  radio.onSelectionChange = function(widget, selected)
    if selected then
      window.contentPanel.preview:setText(selected:getText())
      window.contentPanel.preview.image:setImageSource(selected.source)
      window.contentPanel.preview.image:setImageClip(selected.clip)
      window.contentPanel.paramLabel:setOn(selected.param)
      window.contentPanel.paramText:setEnabled(selected.param)
      window.contentPanel.paramText:clearText()
      window.contentPanel.spellList:ensureChildVisible(widget)
    end
  end

  if window.contentPanel.spellList:getChildren() then
    radio:selectWidget(window.contentPanel.spellList:getChildren()[1])
  end

  local okFunc = function(destroy)
    local selected = radio:getSelectedWidget()
    if not selected then return end

    local spellIcon = selected.source
    local spellClip = selected.clip
    local spellId = selected:getId()
    local spellName = selected:getText():match("^(.-)\n")
    local spellWords = selected:getText():match("\n(.+)")

    local slotID = tonumber(button:getId():match("%d+"))
    if isHaste then
      helperConfig.haste[1].id = tonumber(spellId)
    else
      helperConfig.training[1].id = tonumber(spellId)
      if helperConfig.training[1].percent == 0 then
        helperConfig.training[1].percent = 100
        updateTrainingPercent('spellTrainingButton0', helperConfig.training[1].percent)
      end
    end

    g_client.setInputLockWidget(nil)
    button:setImageSource(spellIcon)
    button:setImageClip(spellClip)
    button:setBorderColorTop("#1b1b1b")
    button:setBorderColorLeft("#1b1b1b")
    button:setBorderColorRight("#757575")
    button:setBorderColorBottom("#757575")
    button:setBorderWidth(1)
    button:setSpellPreviewTooltipById(tonumber(spellId), "Spell: " .. spellName .. "\nWords: " .. spellWords)

    if destroy then
      helper:show(true)
      window:destroy()
    end
  end

  local cancelFunc = function()
    helper:show(true)
    g_client.setInputLockWidget(nil)
    window:destroy()
  end

  window.contentPanel.buttonOk.onClick = function() okFunc(true) end
  window.contentPanel.buttonApply.onClick = function() okFunc(false) end
  window.contentPanel.buttonClose.onClick = cancelFunc
  window.contentPanel.onEnter = function() okFunc(true) end
  window.onEscape = cancelFunc
end

local function invalidPresetName(name)
  if helperConfig.shooterProfiles[name] then
    return true, "There is already a preset with this name."
  elseif name:len() == 0 then
    return true, "The name cannot be empty."
  elseif name:len() > 7 then
    return true, "The name cannot be longer than 7 characters."
  elseif name:match("[^%w]") then
    return true, "The name cannot contain special characters or spaces."
  end
  return false
end

function sendRenameOrAddWindow(isRename)
  local radio = UIRadioGroup.create()
	window = g_ui.loadUI('styles/shooterPreset', g_ui.getRootWidget())
  if not window then
    return true
  end

  if isRename then
    window:setText("Rename shooter preset")
    window.contentPanel.target:setText(helperConfig.selectedShooterProfile)
  else
    window:setText("Add shooter preset")
    window.contentPanel.target:setText("")
  end


  local options = presetsPanel:recursiveGetChildById('presets')

  window:show(true)
  window:raise()
  window:focus()
  window.contentPanel.target:focus()
  g_client.setInputLockWidget(window)
  helper:hide()

  local onWrite = function()
    local warning = window.contentPanel.warning
    local block = false
    local text = window.contentPanel.target:getText()
    local invalid, message = invalidPresetName(text)
    if invalid then
      warning:setVisible(true)
      warning:setTooltip(message)
    elseif not invalid and warning:isVisible() then
      warning:setVisible(false)
      warning:setTooltip('')
    end
  end

  local renameConfirm = function()
    local input = window.contentPanel.target:getText()
    if input == helperConfig.selectedShooterProfile then
      return
    end

    if invalidPresetName(input) then
      return
    end

    local oldProfileName = helperConfig.selectedShooterProfile
    local profileConfig = helperConfig.shooterProfiles[oldProfileName]
    if profileConfig then
      helperConfig.shooterProfiles[input] = profileConfig
      helperConfig.selectedShooterProfile = input
      options:addOption(input)
      options:setCurrentOption(input)
      helperConfig.shooterProfiles[oldProfileName] = nil
      options:removeOption(oldProfileName)
    end

    helper:show()
    window:destroy()
  end


  local addConfirm = function()
    local input = window.contentPanel.target:getText()
    for profileName, _ in pairs(helperConfig.shooterProfiles) do
      if profileName == input then
        return -- repeated profile
      end
    end

    if invalidPresetName(input) then
      return
    end

    local default = deepCopy(defaultShooterProfile)
    helperConfig.shooterProfiles[input] = default

    options:addOption(input)
    options:setCurrentOption(input)

    helper:show()
    window:destroy()
  end

  local cancel = function()
    helper:show()
    g_client.setInputLockWidget(nil)
		window:destroy()
	end

	window.contentPanel.cancelButton.onClick = cancel
	window.onEscape = cancel
  window.contentPanel.target.onTextChange = function() onWrite() end
  if isRename then
    window.contentPanel.okButton.onClick = function() renameConfirm() end
    window.contentPanel.onEnter = function() renameConfirm() end
  else
    window.contentPanel.okButton.onClick = function() addConfirm() end
    window.contentPanel.onEnter = function() addConfirm() end
  end
end

function assignSpell(button, groupName, groups, tableToAssign)
	local radio = UIRadioGroup.create()
	window = g_ui.loadUI('styles/spell', g_ui.getRootWidget())
  if not window then
    return true
  end

	window:show(true)
	window:raise()
	window:focus()
  g_client.setInputLockWidget(window)
  helper:hide()

	window:setText("Assign " .. groupName .. " Spell")

  local profile = getShooterProfile()
	local playerVocation = translateVocation(player:getVocation())
  local spells = SpellInfo['Default']


  for spellName, spellData in pairs(spells) do
    repeat   -- envolve o corpo: break aqui = "continue" do laco
      local groupIds = Spells.getGroupIds(spellData)
      local function containsAnyGroup(groups, targetGroups)
          for _, group in ipairs(targetGroups) do
              if table.contains(groups, group) then
                  return true
              end
          end
          return false
      end
      if containsAnyGroup(groupIds, groups) and table.contains(spellData.vocations, playerVocation) and not ignoredSpellsIds[spellData.id] then
          if player:getLevel() < spellData.level or not playerHasSpell(player, spellData.id) then
              break
          end
          local widget = g_ui.createWidget('SpellPreview', window.contentPanel.spellList)
          local spellId = SpellIcons[spellData.icon][1]
          radio:addWidget(widget)
          widget:setId(spellData.id)
          widget:setText(spellName.."\n"..spellData.words)
          widget.voc = spellData.vocations
          widget.source = SpelllistSettings['Default'].iconsFolder
          widget.clip = Spells.getImageClipNormal(spellId, 'Default')
          widget.image:setImageSource(widget.source)
          widget.image:setImageClip(widget.clip)

          if spellData.level then
            widget.levelLabel:setVisible(true)
            widget.levelLabel:setText(string.format("Level: %d", spellData.level))
            if player:getLevel() < spellData.level then
              widget.image.gray:setVisible(true)
            end
          end

          local primaryGroup = Spells.getPrimaryGroup(spellData)
          if primaryGroup ~= -1 then
            local offSet = 1
            if primaryGroup == 2 then
              offSet = (23 * (primaryGroup - 1))
            elseif primaryGroup == 3 then
              offSet = (23 * (primaryGroup - 1)) - 1
            end
            widget.imageGroup:setImageClip(offSet .. " 25 20 20")
            widget.imageGroup:setVisible(true)
          end

          widget:setSpellPreviewTooltipById(spellData.id, spellName .. "\n" .. spellData.words)
      end
      until true   -- era ::continue:: (Lua 5.1 nao tem goto)
  end

	-- sort alphabetically
	local widgets = window.contentPanel.spellList:getChildren()
	table.sort(widgets, function(a, b) return a:getText() < b:getText() end)
	for i, widget in ipairs(widgets) do
		window.contentPanel.spellList:moveChildToIndex(widget, i)
	end

	-- callback
	radio.onSelectionChange = function(widget, selected)
		if selected then
			window.contentPanel.preview:setText(selected:getText())
			window.contentPanel.preview.image:setImageSource(selected.source)
			window.contentPanel.preview.image:setImageClip(selected.clip)
			window.contentPanel.paramLabel:setOn(selected.param)
			window.contentPanel.paramText:setEnabled(selected.param)
			window.contentPanel.paramText:clearText()
			window.contentPanel.spellList:ensureChildVisible(widget)
		end
	end

	if window.contentPanel.spellList:getChildren() then
		radio:selectWidget(window.contentPanel.spellList:getChildren()[1])
	end

  window:recursiveGetChildById('tick'):setChecked(true)
  window:recursiveGetChildById('tick'):setEnabled(false)

  local okFunc = function(destroy, profile)
    local selected = radio:getSelectedWidget()
    if not selected then return end

    local profile = getShooterProfile()
    local spellIcon = selected.source
    local spellClip = selected.clip
    local spellId = selected:getId()
    local spellName = selected:getText():match("^(.-)\n")
    local spellWords = selected:getText():match("\n(.+)")

    local slotID = tonumber(button:getId():match("%d+"))
    if button:getId():find("attackSpellButton") then
      profile.spells[slotID + 1].id = tonumber(spellId)
    else
      tableToAssign[slotID + 1].id = tonumber(spellId)
    end

    g_client.setInputLockWidget(nil)
    button:setImageSource(spellIcon)
    button:setImageClip(spellClip)
    button:setBorderColorTop("#1b1b1b")
    button:setBorderColorLeft("#1b1b1b")
    button:setBorderColorRight("#757575")
    button:setBorderColorBottom("#757575")
    button:setBorderWidth(1)
    button:setSpellPreviewTooltipById(tonumber(spellId), "Spell: " .. spellName .. "\nWords: " .. spellWords)

    if button:getId():find("attackSpellButton") then
      local creaturesMin = shooterPanel:recursiveGetChildById("countMinCreature" .. slotID)
      local forceCast = shooterPanel:recursiveGetChildById("conditionSetting" .. slotID)
      local selfCast = shooterPanel:recursiveGetChildById("selfCast" .. slotID)
      local spell = Spells.getSpellByClientId(tonumber(spellId))
      if spell then
          if table.contains(bothCastTypeSpells, spell.id) then -- divine grenade self cast
            if not selfCast then
              selfCast = g_ui.createWidget('CheckBox', creaturesMin:getParent())
              local style = {
                ["width"] = 12,
                ["anchors.top"] = "countMinCreature" .. slotID .. ".top",
                ["anchors.left"] = "countMinCreature" .. slotID .. ".right",
                ["margin-top"] = 7,
                ["margin-left"] = 5
              }
              selfCast:mergeStyle(style)
              selfCast:setId('selfCast' .. slotID)
              selfCast:setTooltip('Cast on yourself')
              selfCast:setVisible(true)
              selfCast.onCheckChange = function() toggleSelfCast(selfCast:getId():match("%d+"), selfCast:isChecked()) end
            end
          else
            if forceCast then
              if selfCast then
                selfCast:destroy()
              end
              forceCast:setTooltip(tr('Cast if have +1 creatures'))
            end
          end
          if selfCast and not table.contains(bothCastTypeSpells, spell.id) then
            profile.spells[slotID + 1].selfCast = false
            selfCast:destroy()
          end
          if (spell.range > 0 or not spell.area) and not table.contains(bothCastTypeSpells, spell.id) then
            profile.spells[slotID + 1].creatures = 1
            creaturesMin:setCurrentOption("1+")
            creaturesMin:disable()
            if forceCast then
              forceCast:setChecked(profile.spells[slotID + 1].forceCast)
              forceCast:setVisible(true)
            end
          else
            creaturesMin:enable()
            if forceCast then
              forceCast:setChecked(false)
              forceCast:setVisible(false)
              profile.spells[slotID + 1].forceCast = false
            end
          end
        end
      end
    if destroy then
      helper:show()
      window:destroy()
    end
  end

	local cancelFunc = function()
    helper:show()
    g_client.setInputLockWidget(nil)
		window:destroy()
	end

	window.contentPanel.buttonOk.onClick = function() okFunc(true) end
	window.contentPanel.buttonApply.onClick = function() okFunc(false) end
	window.contentPanel.buttonClose.onClick = cancelFunc
	window.contentPanel.onEnter = function() okFunc(true) end
	window.onEscape = cancelFunc
end

function assignRune(button, groupName, groups, tableToAssign)
  g_mouse.updateGrabber(mouseGrabberWidget, 'target')
  mouseGrabberWidget:grabMouse()
  helper:hide()
  g_mouse.pushCursor('target')
  mouseGrabberWidget.onMouseRelease = function(self, mousePosition, mouseButton)
      onAssignRune(self, mousePosition, mouseButton, button)
  end
end

function onAssignRune(self, mousePosition, mouseButton, button)
  g_mouse.updateGrabber(mouseGrabberWidget, 'target')
  mouseGrabberWidget:ungrabMouse()
  helper:show()
  g_mouse.popCursor('target')
  mouseGrabberWidget.onMouseRelease = nil

  local rootWidget = g_ui.getRootWidget()
  if not rootWidget then
    return true
  end

  local clickedWidget = rootWidget:recursiveGetChildByPos(mousePosition, false)
  if not clickedWidget then
    return true
  end

  local runeId = 0
  if clickedWidget:getClassName() == 'UIItem' and not clickedWidget:isVirtual() then
    local item = clickedWidget:getItem()
    if item then
      runeId = item:getId()
    end
  elseif clickedWidget:getClassName() == 'UIGameMap' then
    local tile = clickedWidget:getTile(mousePosition)
    if tile then
      local topUseThing = tile:getTopUseThing()
      if topUseThing then
        runeId = topUseThing:getId()
      end
    end
  end

  local rune = Spells.getRuneSpellByItem(runeId)
  if rune and rune.group == 1 then
    if rune.vocations and not table.contains(rune.vocations, translateVocation(player:getVocation())) then
      modules.game_textmessage.displayFailureMessage(tr('Your vocation can not use this rune.'))
      return true
    end
    updateRuneButton(button, runeId, rune)
  else
    modules.game_textmessage.displayFailureMessage(tr('Invalid rune!'))
  end
end

function updateRuneButton(button, runeId, rune)
  button:setImageSource('/images/ui/item')

  if not button:getChildById('runeItem') then
    local itemWidget = g_ui.createWidget('RuneItem', button)
    itemWidget:setId('runeItem')
  end

  local itemWidget = button:getChildById('runeItem')
  itemWidget:setItemId(runeId)

  local runeTooltipText = string.format(rune.name .. " %s", rune.area and "(Area Target)" or "(Single Target)")
  button:setSpellPreviewTooltipById(rune.id, runeTooltipText)

  local profile = getShooterProfile()
  local buttonId = button:getId()
  local slotID = tonumber(buttonId:match("%d+"))
  local creaturesMin = runePanel:recursiveGetChildById("countMinCreature" .. slotID)
  local forceCast = runePanel:recursiveGetChildById("conditionSetting" .. slotID)

  profile.runes[slotID + 1].id = runeId
  profile.runes[slotID + 1].creatures = profile.runes[slotID + 1].creatures

  local runeSpell = Spells.getRuneSpellByItem(runeId)
  if runeSpell and not runeSpell.area then
    creaturesMin:setCurrentOption("1+")
    creaturesMin:disable()
    forceCast:setChecked(profile.runes[slotID + 1].forceCast)
    forceCast:setVisible(true)
    profile.runes[slotID + 1].creatures = 1
    return
  end
  profile.runes[slotID + 1].forceCast = false
  forceCast:setChecked(false)
  forceCast:setVisible(false)
  creaturesMin:enable()
end

function getPotionInfoById(itemId)
  for _, potion in pairs(potionWhitelist) do
      if itemId == potion.id then
          return true, potion.name
      end
  end
  return false, "Unknown Potion"
end

function isHealthPotion(potionId)
  for _, potion in ipairs(potionWhitelist) do
    if potion.id == potionId and potion.type == "health" then
      return true
    end
  end
  return false
end

function isManaPotion(potionId)
  for _, potion in ipairs(potionWhitelist) do
    if potion.id == potionId and potion.type == "mana" then
      return true
    end
  end
  return false
end

function usePotion(potionId)
  local player = g_game.getLocalPlayer()
  if not player then
    return
  end

  local cooldown = getSpellCooldown(potionConfig.id)
  if cooldown > g_clock.millis() then
    return true
  end

  if multiUseExDelay > g_clock.millis() then
    return true
  end

  helperConfig.magicShooterOnHold = true

  local potionCount = contarNoInventario(potionId)
  if potionCount > 0 then
    g_game.doThing(false)
    g_game.useInventoryItemWith(potionId, player, 0, true)
    g_game.doThing(true)
    spellsCooldown[potionConfig.id] = g_clock.millis() + potionConfig.exhaustion
  end

  helperConfig.magicShooterOnHold = false
end

function assignPotionEvent(button)
  g_mouse.updateGrabber(mouseGrabberWidget, 'target')
  mouseGrabberWidget:grabMouse()
  helper:hide()
  g_mouse.pushCursor('target')
  mouseGrabberWidget.onMouseRelease = function(self, mousePosition, mouseButton)
      onAssignPotion(self, mousePosition, mouseButton, button)
  end
end

function onAssignPotion(self, mousePosition, mouseButton, button)
  g_mouse.updateGrabber(mouseGrabberWidget, 'target')
  mouseGrabberWidget:ungrabMouse()
  helper:show()
  g_mouse.popCursor('target')
  mouseGrabberWidget.onMouseRelease = nil

  local rootWidget = g_ui.getRootWidget()
  if not rootWidget then
    return true
  end

  local clickedWidget = rootWidget:recursiveGetChildByPos(mousePosition, false)
  if not clickedWidget then
    return true
  end

  local potionId = 0
  if clickedWidget:getClassName() == 'UIItem' and not clickedWidget:isVirtual() then
    local item = clickedWidget:getItem()
    if item then
      potionId = item:getId()
    end
  elseif clickedWidget:getClassName() == 'UIGameMap' then
    local tile = clickedWidget:getTile(mousePosition)
    if tile then
      local topUseThing = tile:getTopUseThing()
      if topUseThing then
        potionId = topUseThing:getId()
      end
    end
  end

  local isPotion, potionName = getPotionInfoById(potionId)
  if isPotion then
    updatePotionButton(button, potionId, potionName)
  else
    modules.game_textmessage.displayFailureMessage(tr('Invalid potion!'))
  end
end

function updatePotionButton(button, potionId, potionName)
  button:setImageSource('/images/ui/item')

  if not button:getChildById('potionItem') then
    local itemWidget = g_ui.createWidget('PotionItem', button)
    itemWidget:setId('potionItem')
  end

  local itemWidget = button:getChildById('potionItem')
  itemWidget:setItemId(potionId)
  itemWidget:setTooltip(potionName)

  local buttonId = button:getId()
  local slotID = tonumber(buttonId:match("%d+"))
  local priorityButton = healingPanel:recursiveGetChildById("priority" .. slotID)
  
  helperConfig.potions[slotID + 1].id = potionId
  helperConfig.potions[slotID + 1].percent = helperConfig.potions[slotID + 1].percent

  if potionId == 7642 or potionId == 23374 then
    helperConfig.potions[slotID + 1].priority = 1
    priorityButton:setImageSource("/images/skin/show-gui-help-red")
    priorityButton:setTooltip("This potion is healing health...")
    if priorityButton.setActionId then priorityButton:setActionId(1) end
  else
    -- Reset priority for non-spirit potions
    helperConfig.potions[slotID + 1].priority = 0
    priorityButton:setImageSource("/images/skin/show-gui-help-grey")
    if priorityButton.setActionId then priorityButton:setActionId(0) end
    
    -- Update tooltip based on vocation
    local vocationId = translateVocation(player:getVocation())
    if vocationId == 7 or vocationId == 9 then -- Paladin or Monk
      priorityButton:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.\nClick on this button to change the potion priority:\n  - Icon: Blue (Mana Priority)\n  - Icon: Red  (Health Priority)")
    else
      priorityButton:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.")
    end
  end
end

-- Clique ESQUERDO no slot abre o seletor direto -- o mecanismo original era so
-- por botao direito, escondido. abrirSeletor decide pelo id do slot qual janela
-- abrir (spell / runa / potion / training / haste) e ainda chama updateButton,
-- que mantem o menu de botao direito (Edit/Remove) armado.
function abrirSeletor(button)
  updateButton(button)
  local id = button:getId()
  local index = tonumber(id:match("%d+")) or 0
  local ok, err = pcall(function()
    if id:find("runeShooterButton") then
      assignRune(button)
    elseif id:find("attackSpellButton") then
      assignSpell(button, "Aggressive", {1, 4, 8}, getShooterProfile().spells)
    elseif id:find("spellButton") then
      assignSpell(button, "Healing", {2}, helperConfig.spells)
    elseif id:find("potionButton") then
      assignPotionEvent(button)
    elseif id:find("hasteButton") then
      assignTrainingSpell(button, true)
    elseif id:find("spellTrainingButton") then
      assignTrainingSpell(button)
    end
  end)
  if not ok then g_logger.error("[helper] seletor falhou (" .. id .. "): " .. tostring(err)) end
end

function updateButton(button)
  local profile = getShooterProfile()
  local index = tonumber(button:getId():match("%d+"))
  button.onMousePress = function(self, mousePos, mouseButton)
    if mouseButton == MouseRightButton then
      local menu = g_ui.createWidget('PopupMenu')
      menu:setGameMenu(true)
      local buttonId = button:getId()
      if buttonId:find("runeShooterButton") then
        if profile.runes[index + 1].id > 0 then
          menu:addOption(tr('Edit Rune'), function() assignRune(button) end)
          menu:addOption(tr('Remove'), function() removeAction("rune", button) end)
        else
          menu:addOption(tr('Assign Rune'), function() assignRune(button) end)
        end
      elseif buttonId:find("attackSpellButton") then
        if profile.spells[index + 1].id > 0 then
          menu:addOption(tr('Edit Spell'), function() assignSpell(button, "Aggressive", {1, 4, 8}, profile.spells) end)
          menu:addOption(tr('Remove'), function() removeAction("shooter", button) end)
        else
          menu:addOption(tr('Assign Spell'), function() assignSpell(button, "Aggressive", {1, 4, 8}, profile.spells) end)
        end
      elseif buttonId:find("spellButton") then
        if helperConfig.spells[index + 1].id > 0 then
          menu:addOption(tr('Edit Spell'), function() assignSpell(button, "Healing", {2}, helperConfig.spells) end)
          menu:addOption(tr('Remove'), function() removeAction("spell", button) end)
        else
          menu:addOption(tr('Assign Spell'), function() assignSpell(button, "Healing", {2}, helperConfig.spells) end)
        end
      elseif buttonId:find("potionButton") then
        if helperConfig.potions[index + 1].id > 0 then
          menu:addOption(tr('Edit Potion'), function() assignPotionEvent(button) end)
          menu:addOption(tr('Remove'), function() removeAction("potion", button) end)
        else
          menu:addOption(tr('Assign Potion'), function() assignPotionEvent(button) end)
        end
      elseif buttonId:find("spellTrainingButton") then
        if helperConfig.training[index + 1].id > 0 then
          menu:addOption(tr('Edit Training Spell'), function() assignTrainingSpell(button) end)
          menu:addOption(tr('Remove'), function() removeAction("training", button) end)
        else
          menu:addOption(tr('Assign Training Spell'), function() assignTrainingSpell(button) end)
        end
      elseif buttonId:find("hasteButton") then
         if helperConfig.haste[index + 1].id > 0 then
          menu:addOption(tr('Edit Haste Spell'), function() assignTrainingSpell(button, true) end)
          menu:addOption(tr('Remove'), function() removeAction("haste", button) end)
        else
          menu:addOption(tr('Assign Haste Spell'), function() assignTrainingSpell(button, true) end)
        end


      elseif buttonId:find("autoTrainingItem") then
        if not button.potionItem or button.potionItem:getItemId() == 0 then
          menu:addOption(tr('Select exercise weapon'), function() assignExerciseEvent(button) end)
        else
          menu:addOption(tr('Remove'), function() removeAction("exercise", button) end)
        end
      end

      menu:display(mousePos)
      return true
    end
    return false
  end
end

function onPartyDataClear()
  if not friendListWidget or not granListWidget then
    return
  end

  friendListWidget:destroyChildren()
  granListWidget:destroyChildren()
  resetPartyPanel()
end

function onPartyDataUpdate(members)
  if table.empty(members) or not friendListWidget or not granListWidget then
    return
  end

  if (#members - 1) ~= friendListWidget:getChildCount() then
    friendListWidget:destroyChildren()
    granListWidget:destroyChildren()
    resetPartyPanel()

    for _, member in pairs(members) do
      local creature = g_map.getCreatureById(member.id)
      if creature and not creature:isLocalPlayer() and creature:isPlayer() and creature:isPartyMember() then
        local widget_1 = g_ui.createWidget("PlayerName", friendListWidget)
        local widget_2 = g_ui.createWidget("PlayerName", granListWidget)
        widget_1:setText(member.name)
        widget_2:setText(member.name)
        widget_1.creature = creature
        widget_2.creature = creature
      end
    end
  end
end

function resetPartyPanel()
  local sioPanel = healingPanel:recursiveGetChildById('friendHealingPanel')
  local granSioPanel = healingPanel:recursiveGetChildById('granSioPanel')

  local player = g_game.getLocalPlayer()
  if not player or not player:isPartyMember() then
    friendListWidget:destroyChildren()
    granListWidget:destroyChildren()
    for i = 0, 1 do
      sioPanel:recursiveGetChildById("healPercent" .. i):setEnabled(false)
      granSioPanel:recursiveGetChildById("healPercent" .. i):setEnabled(false)

      sioPanel:recursiveGetChildById("enableSio" .. i):setEnabled(false)
      granSioPanel:recursiveGetChildById("enableSio" .. i):setChecked(false)

      sioPanel:recursiveGetChildById("friendButton" .. i):setCreature(nil)
      granSioPanel:recursiveGetChildById("friendButton" .. i):setCreature(nil)

      sioPanel:recursiveGetChildById("friendButton" .. i):setImageSource("/images/store/bazaar-add-item")
      granSioPanel:recursiveGetChildById("friendButton" .. i):setImageSource("/images/store/bazaar-add-item")

      helperConfig.friendhealing[i + 1].name = ""
      helperConfig.friendhealing[i + 1].percent = 0
      helperConfig.friendhealing[i + 1].enabled = false

      helperConfig.gransiohealing[i + 1].name = ""
      helperConfig.gransiohealing[i + 1].percent = 0
      helperConfig.gransiohealing[i + 1].enabled = false
    end
    return
  end

  if not sioPanel:recursiveGetChildById("healPercent0"):isEnabled() then
    for i = 0, 1 do
      sioPanel:recursiveGetChildById("healPercent" .. i):setEnabled(true)
      sioPanel:recursiveGetChildById("enableSio" .. i):setEnabled(true)
      sioPanel:recursiveGetChildById("friendButton" .. i):setEnabled(true)
    end
  end

  if not granSioPanel:recursiveGetChildById("healPercent0"):isEnabled() then
    for i = 0, 1 do
      granSioPanel:recursiveGetChildById("healPercent" .. i):setEnabled(true)
      granSioPanel:recursiveGetChildById("enableSio" .. i):setEnabled(true)
      granSioPanel:recursiveGetChildById("friendButton" .. i):setEnabled(true)
    end
  end
end

function onAddPartyMember(self)
  local slotIndex = tonumber(self:getId():match("%d+"))
  local panel = healingPanel:recursiveGetChildById('secondPanel')
  local selectedWidget = friendListWidget:getFocusedChild()
  if not selectedWidget then
    return true
  end

  local sioPanel = healingPanel:recursiveGetChildById('friendHealingPanel')
  local enabled = sioPanel:recursiveGetChildById("enableSio" .. slotIndex) and sioPanel:recursiveGetChildById("enableSio" .. slotIndex):isChecked()
  local percent = panel:recursiveGetChildById("healPercent" .. slotIndex):getCurrentOption().text
  if self:getImageSource() == "/images/store/clean-button" then
    helperConfig.friendhealing[slotIndex + 1].name = ""
    helperConfig.friendhealing[slotIndex + 1].percent = 0
    helperConfig.friendhealing[slotIndex + 1].enabled = false
    self:setCreature(nil)
    self:setImageSource("/images/store/bazaar-add-item")
    manageSioSettings(false, slotIndex)
  else
    if (selectedWidget:getText() == helperConfig.friendhealing[1].name) or (selectedWidget:getText() == helperConfig.friendhealing[2].name) then
      return true
    end
    helperConfig.friendhealing[slotIndex + 1].name = selectedWidget:getText()
    helperConfig.friendhealing[slotIndex + 1].percent = tonumber(percent:match("%d+"))
    helperConfig.friendhealing[slotIndex + 1].enabled = enabled
    self:setCreature(selectedWidget.creature)
    self:setImageSource("/images/store/clean-button")
    manageSioSettings(true, slotIndex)
  end
end

function onAddPartyGranSioMember(self)
  local slotIndex = tonumber(self:getId():match("%d+"))
  local panel = healingPanel:recursiveGetChildById('secondPanel2')
  local selectedWidget = granListWidget:getFocusedChild()
  if not selectedWidget then
    return true
  end

  local sioPanel = healingPanel:recursiveGetChildById('granSioPanel')
  local enabled = sioPanel:recursiveGetChildById("enableSio" .. slotIndex) and sioPanel:recursiveGetChildById("enableSio" .. slotIndex):isChecked()
  local percent = panel:recursiveGetChildById("healPercent" .. slotIndex):getCurrentOption().text
  if self:getImageSource() == "/images/store/clean-button" then
    helperConfig.gransiohealing[slotIndex + 1].name = ""
    helperConfig.gransiohealing[slotIndex + 1].percent = 0
    helperConfig.gransiohealing[slotIndex + 1].enabled = false
    self:setCreature(nil)
    self:setImageSource("/images/store/bazaar-add-item")
    manageGranSioSettings(false, slotIndex)
  else
    if (selectedWidget:getText() == helperConfig.gransiohealing[1].name) or (selectedWidget:getText() == helperConfig.gransiohealing[2].name) then
      return true
    end
    helperConfig.gransiohealing[slotIndex + 1].name = selectedWidget:getText()
    helperConfig.gransiohealing[slotIndex + 1].percent = tonumber(percent:match("%d+"))
    helperConfig.gransiohealing[slotIndex + 1].enabled = enabled
    self:setCreature(selectedWidget.creature)
    self:setImageSource("/images/store/clean-button")
    manageGranSioSettings(true, slotIndex)
  end
end

function manageSioSettings(activate, index)
  local sioPanel = healingPanel:recursiveGetChildById('friendHealingPanel')
  sioPanel:recursiveGetChildById("healPercent" .. index):setEnabled(activate)
  sioPanel:recursiveGetChildById("enableSio" .. index):setEnabled(activate)
  if not activate then
    sioPanel:recursiveGetChildById("enableSio" .. index):setChecked(false)
  end
end

function manageGranSioSettings(activate, index)
  local granSioPanel = healingPanel:recursiveGetChildById('granSioPanel')
  granSioPanel:recursiveGetChildById("healPercent" .. index):setEnabled(activate)
  granSioPanel:recursiveGetChildById("enableSio" .. index):setEnabled(activate)
  if not activate then
    granSioPanel:recursiveGetChildById("enableSio" .. index):setChecked(false)
  end
end

function onEnableSio(button, checked)
  local slotIndex = tonumber(button:getId():match("%d+"))
  helperConfig.friendhealing[slotIndex + 1].enabled = checked
end

function onEnableGranSio(button, checked)
  local slotIndex = tonumber(button:getId():match("%d+"))
  helperConfig.gransiohealing[slotIndex + 1].enabled = checked
end

function onEnableTraining(buttonId, checked)
  if helperConfig.haste[1].enabled then
    toolsPanel:recursiveGetChildById("enableHaste0"):setChecked(false)
  end

  local slotIndex = tonumber(buttonId:match("%d+"))
  helperConfig.training[slotIndex + 1].enabled = checked
end

-- Bot functions
function updateHealingPercent(buttonId, newPercent)
  local buttonIndex = string.match(buttonId, "%d+")
  if not buttonIndex then
    return
  end

  buttonIndex = tonumber(buttonIndex)
  local config = helperConfig.spells[buttonIndex + 1]
  if string.find(buttonId, "add") then
    if config.percent + 1 > 99 then
      healingPanel:recursiveGetChildById("addPercentButton" .. buttonIndex):setEnabled(false)
      return
    end

    healingPanel:recursiveGetChildById("rmvPercentButton" .. buttonIndex):setEnabled(true)
    config.percent = config.percent + 1
    local label = healingPanel:recursiveGetChildById("spellPercentLabel" .. buttonIndex)
    label:setText(config.percent .. "%")
  elseif string.find(buttonId, "rmv") then
    if config.percent - 1 < 1 then
      healingPanel:recursiveGetChildById("rmvPercentButton" .. buttonIndex):setEnabled(false)
      return
    end

    healingPanel:recursiveGetChildById("addPercentButton" .. buttonIndex):setEnabled(true)
    config.percent = config.percent - 1
    local label = healingPanel:recursiveGetChildById("spellPercentLabel" .. buttonIndex)
    label:setText(config.percent .. "%")
  end

  cachedSpells = table.copy(helperConfig.spells)
  table.sort(cachedSpells, function(a, b) return a.percent < b.percent end)
end

function updateMagicShooterPercent(buttonId, newPercent)
  local buttonIndex = string.match(buttonId, "%d+")
  if not buttonIndex then
    return
  end

  local profile = getShooterProfile()

  buttonIndex = tonumber(buttonIndex)
  local config = profile.spells[buttonIndex + 1]
  local label = shooterPanel:recursiveGetChildById("spellPercentLabel" .. buttonIndex)

  if string.find(buttonId, "add") then
    if config.percent >= 99 then
      shooterPanel:recursiveGetChildById("addPercentButton" .. buttonIndex):setEnabled(false)
      return
    end

    config.percent = config.percent + 1
    label:setText(config.percent .. "%")

    if config.percent >= 99 then
      shooterPanel:recursiveGetChildById("addPercentButton" .. buttonIndex):setEnabled(false)
    end

    shooterPanel:recursiveGetChildById("rmvPercentButton" .. buttonIndex):setEnabled(true)

  elseif string.find(buttonId, "rmv") then
    if config.percent <= 1 then
      shooterPanel:recursiveGetChildById("rmvPercentButton" .. buttonIndex):setEnabled(false)
      return
    end

    config.percent = config.percent - 1
    label:setText(config.percent .. "%")

    if config.percent <= 1 then
      shooterPanel:recursiveGetChildById("rmvPercentButton" .. buttonIndex):setEnabled(false)
    end

    shooterPanel:recursiveGetChildById("addPercentButton" .. buttonIndex):setEnabled(true)
  end
end


function updateRuneShooterCreatures(name, index, creatures)
  local profile = getShooterProfile()
  profile.runes[index + 1].creatures = tonumber(creatures)
end

function updateRuneShooterPriority(index, priority)
  local profile = getShooterProfile()
  profile.runes[index + 1].priority = tonumber(priority)
end

function updatePotionPercent(buttonId, newPercent)
  local buttonIndex = string.match(buttonId, "%d+")
  if not buttonIndex then
    return
  end

  buttonIndex = tonumber(buttonIndex)
  local config = helperConfig.potions[buttonIndex + 1]
  if string.find(buttonId, "add") then
    if config.percent + 1 > 99 then
      healingPanel:recursiveGetChildById("addPotionPercentButton" .. buttonIndex):setEnabled(false)
      return
    end

    healingPanel:recursiveGetChildById("rmvPotionPercentButton" .. buttonIndex):setEnabled(true)
    config.percent = config.percent + 1
    local label = healingPanel:recursiveGetChildById("potionPercentLabel" .. buttonIndex)
    label:setText(config.percent .. "%")
  elseif string.find(buttonId, "rmv") then
    if config.percent - 1 < 1 then
      healingPanel:recursiveGetChildById("rmvPotionPercentButton" .. buttonIndex):setEnabled(false)
      return
    end

    healingPanel:recursiveGetChildById("addPotionPercentButton" .. buttonIndex):setEnabled(true)
    config.percent = config.percent - 1
    local label = healingPanel:recursiveGetChildById("potionPercentLabel" .. buttonIndex)
    label:setText(config.percent .. "%")
  end
end

function updateFriendHealingPercent(index, newPercent)
  helperConfig.friendhealing[index + 1].percent = tonumber(newPercent)
end

function updateGranSioPercent(index, newPercent)
  helperConfig.gransiohealing[index + 1].percent = tonumber(newPercent)
end

function castHealingSpell(spellId)
  local spell = Spells.getSpellByClientId(tonumber(spellId))
  if not spell or spell.id == 0 then
    return false
  end

  if (isSpellOnCooldown(spell)) then
    return false
  end

  if spell.soul > 0 then
    if player:getSoul() < spell.soul then
      return false
    end

    if spell.source and not hasItemInBackpack(spell.source) then
      return false
    end
  end

  g_game.doThing(false)
  g_game.talk(spell.words, true)
  g_game.doThing(true)
  return true
end

function checkHealthHealing()
  if not hotkeyHelperStatus then
    return false
  end

  local health, maxHealth = player:getHealth(), player:getMaxHealth()
  local healthPercent = (health / maxHealth) * 100

  local prioritizedPotions = {}
  for _, potion in pairs(helperConfig.potions) do
    if potion.priority < 2 then
      table.insert(prioritizedPotions, potion)
    end
  end
  table.sort(prioritizedPotions, function(a, b)
    if a.percent == b.percent then
      return a.priority < b.priority
    else
      return a.percent < b.percent
    end
  end)

  for _, potion in ipairs(prioritizedPotions) do
    if hasItemInBackpack(potion.id) and isHealthPotion(potion.id) and healthPercent <= potion.percent then
      usePotion(potion.id)
    end
  end

  local prioritizedSpells = {}
  for _, spell in pairs(helperConfig.spells) do
    table.insert(prioritizedSpells, spell)
  end

  table.sort(prioritizedSpells, function(a, b)
    if a.percent == b.percent then
      return a.id < b.id
    else
      return a.percent < b.percent
    end
  end)
  for _, spell in ipairs(prioritizedSpells) do
    repeat   -- envolve o corpo: break aqui = "continue" do laco
    if ignoredSpellsIds[spell.id] then
      break
    end

    if healthPercent <= spell.percent then
        castHealingSpell(spell.id)
    end

    until true   -- era ::skipSpell:: (Lua 5.1 nao tem goto)
  end
end

eventTable.checkHealthHealing.action = checkHealthHealing

function hasItemInBackpack(potionId)
  return player and type(player) == "userdata" and contarNoInventario(potionId) > 0
end

function checkManaHealing(mana, maxMana)
  local manaPercent = (mana / maxMana) * 100

  for i, potion in ipairs(helperConfig.potions) do
    if isManaPotion(potion.id) then
      helperConfig.potions[i].percent = tonumber(potion.percent) or 0
    end
  end

  local healthPotionPriority = false
  for _, potion in ipairs(helperConfig.potions) do
    local healthPercent = (player:getHealth() / player:getMaxHealth()) * 100
    if hasItemInBackpack(potion.id) and isHealthPotion(potion.id) and potion.priority ~= 2 and healthPercent <= potion.percent then
      healthPotionPriority = true
    end
  end

  if healthPotionPriority then
    return
  end

  local prioritizedManaPotions = {}
  for _, potion in ipairs(helperConfig.potions) do
    if isManaPotion(potion.id) or potion.priority == 2 then
      table.insert(prioritizedManaPotions, potion)
    end
  end
  table.sort(prioritizedManaPotions, function(a, b)
    return a.percent < b.percent
  end)

  for _, potion in ipairs(prioritizedManaPotions) do
    if hasItemInBackpack(potion.id) and manaPercent <= potion.percent then
      usePotion(potion.id)
      return
    end
  end
end

function useAutoSio(target)
  local spellId = 84
  local spell = Spells.getSpellByClientId(tonumber(spellId))
  if not spell or spell.id == 0 then
    return false
  end

  if not checkHealthPriority() then
    return
  end

  if (isSpellOnCooldown(spell)) then
    return false
  end

  g_game.doThing(false)
  g_game.talk(string.format("%s \"%s\"", spell.words, target:getName()), true)
  g_game.doThing(true)
end

function useAutoGranSio(target)
  local spellId = 242
  local spell = Spells.getSpellByClientId(spellId)
  if not spell or spell.id == 0 then
    return false
  end

  if not checkHealthPriority() then
    return
  end

  if (isSpellOnCooldown(spell)) then
    return false
  end

  g_game.doThing(false)
  g_game.talk(string.format("%s \"%s\"", spell.words, target:getName()), true)
  g_game.doThing(true)
end

function useAutoTioSio(target)
  local spellId = 297
  local spell = Spells.getSpellByClientId(spellId)
  if not spell or spell.id == 0 then
    return false
  end

  if not checkHealthPriority() then
    return
  end

  if (isSpellOnCooldown(spell)) then
    return false
  end

  g_game.doThing(false)
  g_game.talk(string.format("%s \"%s\"", spell.words, target:getName()), true)
  g_game.doThing(true)
end

function useAutoUH(target)
  local runeId = 3160
  local rune = Spells.getRuneSpellByItem(runeId)
  if not rune then
    return false
  end

  if not checkHealthPriority() then
    return
  end

  helperConfig.magicShooterOnHold = true

  if hasItemInBackpack(runeId) then
    g_game.doThing(false)
    g_game.useInventoryItemWith(runeId, target, 0, true)
    g_game.doThing(true)
  end

  helperConfig.magicShooterOnHold = false
end

-- toolMenu
function updateTrainingPercent(buttonId, newPercent)
  local buttonIndex = string.match(buttonId, "%d+")
  buttonIndex = tonumber(buttonIndex)
  local trainingConfig = helperConfig.training[buttonIndex + 1]
  if trainingConfig and trainingConfig.percent then
    trainingConfig.percent = tonumber(newPercent)
  end
end

function checkTrainingSpell(mana, maxMana)
  local trainingSpell = helperConfig.training[1]
  if not trainingSpell or not trainingSpell.enabled then
    return false
  end

  local manaPercent = (mana / maxMana) * 100
  if manaPercent < tonumber(trainingSpell.percent) then
    return false
  end

  castHealingSpell(trainingSpell.id)
end

function toggleAutoEat(checked)
  helperConfig.autoEatFood = checked
end

function toggleAutoHaste(checked)
  if helperConfig.training[1].enabled then
    toolsPanel:recursiveGetChildById("enableTraining0"):setChecked(false)
  end

  helperConfig.haste[1].enabled = checked
end

function toggleAutoHastePz(checked)
  helperConfig.haste[1].safecast = checked
end

function toogleChangeGold(checked)
  helperConfig.autoChangeGold = checked
end

function autoEatFood()
  if not g_game.isOnline() or not player or not helperConfig.autoEatFood then
    return
  end

  local cooldown = getSpellCooldown(foodConfig.id)
  if cooldown >= g_clock.millis() then
    return true
  end

  for _, id in pairs(infiniteFoodIds) do
    if contarNoInventario(id) > 0 then
      g_game.doThing(false)
      g_game.useInventoryItem(id)
      g_game.doThing(true)
      spellsCooldown[foodConfig.id] = g_clock.millis() + foodConfig.exhaustion
      return
    end
  end

  for _, id in pairs(foodIds) do
    if contarNoInventario(id) > 0 then
      g_game.doThing(false)
      g_game.useInventoryItem(id)
      g_game.doThing(true)
      spellsCooldown[foodConfig.id] = g_clock.millis() + foodConfig.exhaustion
      break
    end
  end
end

function autoChangeGold()
  if not g_game.isOnline() or not player or not helperConfig.autoChangeGold then
    return
  end

  g_game.doThing(false)
  Helper.changeGold()
  g_game.doThing(true)
end

function checkMana()
  if not g_game.isOnline() or not player or not hotkeyHelperStatus then return end
  if not player then
    return
  end

  local mana = player:getMana()
  local maxMana = player:getMaxMana()
  checkManaHealing(mana, maxMana)
  checkTrainingSpell(mana, maxMana)
end

eventTable.checkMana.action = checkMana

function routineChecks()
  if not hotkeyHelperStatus then return end
  if player then
    if player:getRegenerationTime() <= 500 then
      autoEatFood()
    end

    autoChangeGold()
  end
end

eventTable.routineChecks.action = routineChecks

function updateMagicShooterPriority(index, priority)
  local profile = getShooterProfile()
  profile.spells[index + 1].priority = tonumber(priority)
end

function updateMagicShooterCreatures(name, index, creatures)
  local profile = getShooterProfile()
  profile.spells[index + 1].creatures = tonumber(creatures)
end

function toggleSelfCast(index, checked)
  local profile = getShooterProfile()
  profile.spells[index + 1].selfCast = checked
end

function toggleForceCast(index, checked)
  local profile = getShooterProfile()
  profile.spells[index + 1].forceCast = checked
end

function toggleForceRuneCast(index, checked)
  local profile = getShooterProfile()
  profile.runes[index + 1].forceCast = checked
end

function isMagicShooterActive()
  return helperConfig.magicShooterEnabled
end

function toggleMagicShooter(widget, message)
  local shooterTracker = helperTracker:recursiveGetChildById("shooterStatus")
  if not widget then
    widget = shooterPanel:recursiveGetChildById("enableMagicShooter")
    widget:setChecked(not widget:isChecked())
  end

  helperConfig.magicShooterEnabled = widget:isChecked()
  modules.game_textmessage.displayGameMessage(message and message or string.format("RTCaster is %s.", (helperConfig.magicShooterEnabled and "enabled" or "disabled")))
  shooterTracker:setText(helperConfig.magicShooterEnabled and "Active" or "Inactive")
  shooterTracker:setColor(helperConfig.magicShooterEnabled and "#44ad25" or "#D33C3C")
end

function isAutoTargetActive()
  return helperConfig.autoTargetEnabled
end

function toggleAutoTarget(widget)
  local targetTracker = helperTracker:recursiveGetChildById("targetStatus")
  if not widget then
    widget = shooterPanel:recursiveGetChildById("enableAutoTarget")
    widget:setChecked(not widget:isChecked())
  end
  helperConfig.autoTargetEnabled = widget:isChecked()
  if not helperConfig.autoTargetEnabled and helperConfig.currentLockedTargetId > 0 then
    helperConfig.currentLockedTargetId = 0
    g_game.cancelAttack()
  end
  modules.game_textmessage.displayGameMessage(string.format("Auto Target is %s.", (helperConfig.autoTargetEnabled and "enabled" or "disabled")))
  targetTracker:setText(helperConfig.autoTargetEnabled and "Active" or "Inactive")
  targetTracker:setColor(helperConfig.autoTargetEnabled and "#44ad25" or "#D33C3C")
end

function toggleShooterPreset(widget, hideMessage)
  local option = ""
  if widget then
    option = widget:getCurrentOption().text
    local profile = helperConfig.shooterProfiles[option]
    if profile then
      loadShooterProfileByName(option)
    end
  elseif not widget then
    widget = presetsPanel:recursiveGetChildById("presets")
    local profiles = {}
    for name, config in pairs(helperConfig.shooterProfiles) do
      table.insert(profiles, name)
    end
    local amount = #profiles
    if amount == 0 then
      return
    end
    local i = 1
    for j, name in ipairs(profiles) do
      if name == helperConfig.selectedShooterProfile then
        i = j
        break
      end
    end
    local nextIndex = i % amount + 1
    option = profiles[nextIndex]
    if not option then
      option = profiles[1]
    end
    widget:setCurrentOption(option, true)
    loadShooterProfileByName(option)
  end
  if not hideMessage then
    modules.game_textmessage.displayGameMessage(string.format("RTCaster profile switched to %s.", option))
  end
end

function removeProfile()
  local confirmWindow = nil
  local presets = presetsPanel:recursiveGetChildById('presets')

  local cancel = function()
    if confirmWindow then
      confirmWindow:destroy()
    end
  end

  local confirm = function()
    if confirmWindow then
      confirmWindow:destroy()
    end
    if getShooterProfileCount() <= 1 then
      modules.game_textmessage.displayGameMessage(string.format("You can't delete your only preset."))
      return
    end
    local currentProfileName = helperConfig.selectedShooterProfile
    toggleShooterPreset(nil, true)
    helperConfig.shooterProfiles[currentProfileName] = nil
    presets:removeOption(currentProfileName)
    modules.game_textmessage.displayGameMessage(string.format("Preset %s deleted.", currentProfileName))
  end

  confirmWindow = displayGeneralBox('Delete Preset', string.format("Are you sure you want to delete preset %s?", helperConfig.selectedShooterProfile),
		{ { text=tr('Yes'), callback = confirm }, { text=tr('No'), callback = cancel }
	}, yesFunction, noFunction)
end

function updateAutoTargetMode(mode)
  local modeId = autoTargetModes[mode]
  if not modeId then
    return
  end
  helperConfig.autoTargetMode = modeId
  local profile = getShooterProfile()
  if profile then
    profile.autoTargetMode = modeId
  end
end

local function printArea(area)
  for _, row in ipairs(area) do
    local line = ""
    for _, value in ipairs(row) do
      line = line .. tostring(value) .. " "
    end
    print(line)
  end
  print("\n")
end

local function rotateArea(area, direction)
  local rotatedArea = {}

  local rows = #area
  local cols = #area[1]

  if direction == Directions.North then
      rotatedArea = area
  elseif direction == Directions.South then
      for y = 1, rows do
          rotatedArea[y] = {}
          for x = 1, cols do
              rotatedArea[y][x] = area[rows - y + 1][cols - x + 1]
          end
      end
  elseif direction == Directions.East then
      for x = 1, cols do
          rotatedArea[x] = {}
          for y = 1, rows do
              rotatedArea[x][y] = area[rows - y + 1][x]
          end
      end
  elseif direction == Directions.West then
      for x = 1, cols do
          rotatedArea[x] = {}
          for y = 1, rows do
              rotatedArea[x][y] = area[y][cols - x + 1]
          end
      end
  end

  return rotatedArea
end

local function findPlayerPosition(area)
  for y, row in ipairs(area) do
      for x, value in ipairs(row) do
          if value == 3 or value == 2 then
              return x, y
          end
      end
  end
  return nil, nil
end

function getRelativePosition(targetPos)
  local player = g_game.getLocalPlayer()
  if not player then return targetPos end
  local playerPos = player:getPosition()

  local relativePos = {x = targetPos.x, y = targetPos.y, z = targetPos.z}
	if playerPos.x < targetPos.x and playerPos.y < targetPos.y then
    relativePos.x = relativePos.x - 1;
    relativePos.y = relativePos.y - 1;
	elseif (playerPos.x < targetPos.x and playerPos.y > targetPos.y) or playerPos.x < targetPos.x then
    relativePos.x = relativePos.x - 1;
	elseif (playerPos.x > targetPos.x and playerPos.y < targetPos.y) or playerPos.y < targetPos.y then
    relativePos.y = relativePos.y - 1;
  end
  return relativePos
end

local function countAttackableCreatures(casterPos, direction, area, creatureList, ranged)
  if direction == Directions.SouthEast or direction == Directions.NorthEast then
    direction = Directions.East
  elseif direction == Directions.SouthWest or direction == Directions.NorthWest then
    direction = Directions.West
  end
  local area = rotateArea(area, direction)
  local creatures = 0
  local playerX, playerY = findPlayerPosition(area)
  if not playerX or not playerY then
      return 0
  end
  for yOffset, row in ipairs(area) do
      for xOffset, value in ipairs(row) do
          if value == 1 or (ranged and (value == 3 or value == 2)) then
              local position = {
                  x = casterPos.x + (xOffset - playerX),
                  y = casterPos.y + (yOffset - playerY),
                  z = casterPos.z
              }
              for _, creature in ipairs(creatureList) do
                  if positionCompare(creature.position, position) and (g_map.isSightClear(casterPos, creature.position)) then
                      creatures = creatures + 1
                      break
                  end
              end
          end
      end
  end
  return creatures
end

local function sortMagicShooterByPriority(list)
  table.sort(list, function(a, b)
    if a.config.priority and b.config.priority then
      return a.config.priority < b.config.priority
    else
      return false
    end
  end)

  local player = g_game.getLocalPlayer()
  if not player then return list end

  local harmonyCount = player:getHarmony()
  if harmonyCount >= 5 then
    local spenderIndex = nil
    for i, item in ipairs(list) do
      if item.spell and item.spell.spender then
        spenderIndex = i
        break
      end
    end

    if spenderIndex then
      local spenderSpell = table.remove(list, spenderIndex)
      table.insert(list, 1, spenderSpell)
    end
  end
  return list
end

local function findBestTarget(position, direction, area, creatureList, minCreatures)

  local bestTarget = nil
  local maxCreaturesHit = 0

  for _, creatureInfo in pairs(creatureList) do
    if isWithinReach(position, creatureInfo.position) and g_map.isSightClear(position, creatureInfo.position) then
      local creaturesHit = countAttackableCreatures(creatureInfo.position, direction, area, creatureList, true)
      if creaturesHit >= minCreatures then
        if creaturesHit > maxCreaturesHit then
          maxCreaturesHit = creaturesHit
          bestTarget = creatureInfo.creature
        end
      end
    end
  end

  return bestTarget, maxCreaturesHit
end

function isSpellOnCooldown(spell)
  if getSpellCooldown(spell.id) >= g_clock.millis() then
    return true
  end

  if type(spell.group) == "table" then
    for group, _ in pairs(spell.group) do
      if getGroupSpellCooldown(group) >= g_clock.millis() then
        return true
      end
    end
  else
    if getGroupSpellCooldown(spell.group) >= g_clock.millis() then
      return true
    end
  end

  return false
end

function checkMagicShooter()
  if not hotkeyHelperStatus then return end
  if not helperConfig.magicShooterEnabled then return end

  local profile = getShooterProfile()
  local myCharacter = g_game.getLocalPlayer()
  if not myCharacter then return end

  if myCharacter:isInProtectionZone() then
    local caster = enableButtons:recursiveGetChildById("enableMagicShooter")
    if caster then
      caster:setChecked(false)
      toggleMagicShooter(caster, "Entering in a Protection Zone!\nRTCaster disabled.")
      return
    end
  end

  local timer = g_ui.getActionTimer()
  if timer > afkTime then
    local widget = enableButtons:recursiveGetChildById("enableMagicShooter")
    if widget then
      widget:setChecked(false)
      toggleMagicShooter(widget, "RTCaster disabled! \nDue to no changes in your actions so far.")
      return
    end
    return
  end

  local following = g_game.getFollowingCreature()
  if following then
    local widget = enableButtons:recursiveGetChildById("enableMagicShooter")
    if widget then
      widget:setChecked(false)
      toggleMagicShooter(widget, "Follow detected!\nRTCaster disabled.")
      return
    end
  end

  local position, direction = myCharacter:getPosition(), myCharacter:getDirection()
  local creatureList = {}
  local creaturesAround = 0
  for i, creature in pairs(spectators) do
    if creature:getPosition().z == position.z and getDistanceBetween(position, creature:getPosition()) <= 6 then
      creaturesAround = creaturesAround + 1
    end
    table.insert(creatureList, {position = creature:getPosition(), creature = creature})
  end

  local unifiedList = {}

  for i, shooter in ipairs(profile.spells) do
    local spell = shooter.id ~= 0 and Spells.getSpellByClientId(shooter.id) or nil
    if spell then
      table.insert(unifiedList, {type = "spell", spell = spell, config = shooter})
    end
  end

  for i, runeConfig in ipairs(profile.runes) do
    local runeSpell = Spells.getRuneSpellByItem(runeConfig.id)
    if runeSpell then
      table.insert(unifiedList, {type = "rune", rune = runeSpell, config = runeConfig})
    end
  end

  unifiedList = sortMagicShooterByPriority(unifiedList)

  local percentageMana = (player:getMana() / player:getMaxMana()) * 100
  local harmonyCount = player:getHarmony()

  for _, entry in ipairs(unifiedList) do
    repeat   -- envolve o corpo: break aqui = "continue" do laco
    if autoTargetOnHold then
      break
    end

    local target = g_game.getAttackingCreature()
    local positionTarget = target and target:getPosition() or {x = 0xFFFF, y = 0xFFFF, z = 0xFF}

    if entry.type == "spell" then
      local castOnFoot = false
      local spell = entry.spell
      local config = entry.config
      local reachableCreatures = 0
      local targetable = (spell.range and spell.range > 0) or table.contains(bothCastTypeSpells, spell.id)

      if player:getMana() < spell.mana or (targetable and not target) then
        break
      elseif not table.contains(spell.vocations, translateVocation(myCharacter:getVocation())) then
        break
      elseif not playerHasSpell(myCharacter, spell.id) then
        break
      elseif spell.spender and harmonyCount < 5 then
        break
      end

      if config and percentageMana >= config.percent then
        if targetable and not config.selfCast then
          if not positionTarget or positionTarget.z ~= position.z or not target:canBeSeen() then
            break
          end
          local range = spell.range or 3

          if target and target:getCollisionSquare() > 1 then
            positionTarget = getRelativePosition(positionTarget)
          end

          if target and range >= getDistanceBetween(position, positionTarget) then
            if spell.area then
              reachableCreatures = countAttackableCreatures(positionTarget, 1, spell.area, creatureList, true)
            elseif not spell.area then
              reachableCreatures = 1
            end
          end
        elseif spell.area then
          reachableCreatures = countAttackableCreatures(position, direction, spell.area, creatureList, false)
          if table.contains(bothCastTypeSpells, spell.id) and reachableCreatures >= config.creatures then
            castOnFoot = true
          end
        end

        if reachableCreatures >= config.creatures then

          if not table.contains(bothCastTypeSpells, spell.id) and not config.forceCast and (targetable and creaturesAround > 1) then
            break
          end

          if (isSpellOnCooldown(spell)) then
            break
          end

          g_game.doThing(false)
          g_game.talk(spell.words, true, castOnFoot)
          g_game.doThing(true)

          -- --- precooldown
          onSpellCooldown(spell.id, 500)
          for group,_ in pairs(spell.group) do
            onSpellGroupCooldown(group, 500)
          end
        end
      end

    elseif entry.type == "rune" then
      if helperConfig.magicShooterOnHold then
        break
      end

      local runeSpell = entry.rune
      local config = entry.config
      local runeCount = contarNoInventario(config.id)
      if runeCount > 0 then
        local bestTarget = nil
        local maxCreaturesHit = 0
        if runeSpell.area then
          bestTarget, maxCreaturesHit = findBestTarget(position, direction, runeSpell.area, creatureList, config.creatures)
        elseif not runeSpell.area then
          bestTarget = target and (isWithinReach(position, positionTarget) and g_map.isSightClear(position, positionTarget)) and target or nil
        end
        if bestTarget then
          if not config.forceCast and (not runeSpell.area and creaturesAround > 1) then
            break
          end

          if isSpellOnCooldown(runeSpell) then
            break
          end

          g_game.doThing(false)
          g_game.useInventoryItemWith(config.id, bestTarget, 0, true)
          g_game.doThing(true)
          -- precooldown
          onSpellGroupCooldown(runeSpell.group, 500)
        end
      end
    end
    until true   -- era ::continue:: (Lua 5.1 nao tem goto)
  end
end

eventTable.checkMagicShooter.action = checkMagicShooter

local function disableAutoTarget()
  local widget = enableButtons:recursiveGetChildById("enableAutoTarget")
  if widget then
    widget:setChecked(false)
    toggleAutoTarget(widget)
  end
end

function checkAutoTarget()
  if not hotkeyHelperStatus then return end
  if not helperConfig.autoTargetEnabled then return end
  if autoTargetOnHold then return end

  local myCharacter = g_game.getLocalPlayer()
  if not myCharacter then return end

  if myCharacter:isInProtectionZone() or g_ui.getActionTimer() > afkTime then
    disableAutoTarget()
    return
  end

  local position = myCharacter:getPosition()

  -- Keep current locked target if alive and reachable
  if helperConfig.currentLockedTargetId ~= 0 then
    local lockedTarget = g_map.getCreatureById(helperConfig.currentLockedTargetId)
    if lockedTarget and not lockedTarget:isDead() and isWithinReach(position, lockedTarget:getPosition()) then
      return
    end
  end

  -- Build creature list from spectators
  local creatureList = {}
  for _, creature in pairs(spectators) do
    table.insert(creatureList, {position = creature:getPosition(), creature = creature})
  end

  -- Determine AoE area based on vocation
  local area = SpellAreas.AREA_CIRCLE3X3
  if translateVocation(myCharacter:getVocation()) == 7 then
    area = SpellAreas.AREA_CIRCLE2X2
  end

  -- Candidate trackers for each targeting strategy
  local candidates = {
    closest            = {id = nil, distance = math.huge},
    farthest           = {id = nil, distance = -1},
    lowestHealth       = {id = nil, health = math.huge},
    highestHealth      = {id = nil, health = -1},
    bestAoe            = {id = nil, creatures = 0},
    closestLowHealth   = {id = nil, distance = math.huge, health = math.huge},
    closestHighHealth  = {id = nil, distance = math.huge, health = -1},
    farthestLowHealth  = {id = nil, distance = -1, health = math.huge},
    farthestHighHealth = {id = nil, distance = -1, health = -1},
  }

  local maxCreaturesHit = 0

  for _, creatureData in pairs(creatureList) do
    local health = creatureData.creature:getHealthPercent()
    if health > 0
      and isWithinReach(position, creatureData.position)
      and g_map.isSightClear(position, creatureData.position) then
      local id = creatureData.creature:getId()
      local dist = getDistanceBetween(position, creatureData.position)

      if dist < candidates.closest.distance then
        candidates.closest = {id = id, distance = dist}
      end
      if dist > candidates.farthest.distance then
        candidates.farthest = {id = id, distance = dist}
      end
      if health < candidates.lowestHealth.health then
        candidates.lowestHealth = {id = id, health = health}
      end
      if health > candidates.highestHealth.health then
        candidates.highestHealth = {id = id, health = health}
      end

      if dist < candidates.closestLowHealth.distance
        or (dist == candidates.closestLowHealth.distance and health < candidates.closestLowHealth.health) then
        candidates.closestLowHealth = {id = id, distance = dist, health = health}
      end
      if dist < candidates.closestHighHealth.distance
        or (dist == candidates.closestHighHealth.distance and health > candidates.closestHighHealth.health) then
        candidates.closestHighHealth = {id = id, distance = dist, health = health}
      end
      if dist > candidates.farthestLowHealth.distance
        or (dist == candidates.farthestLowHealth.distance and health < candidates.farthestLowHealth.health) then
        candidates.farthestLowHealth = {id = id, distance = dist, health = health}
      end
      if dist > candidates.farthestHighHealth.distance
        or (dist == candidates.farthestHighHealth.distance and health > candidates.farthestHighHealth.health) then
        candidates.farthestHighHealth = {id = id, distance = dist, health = health}
      end

      local creaturesHit = countAttackableCreatures(creatureData.position, 1, area, creatureList, true)
      if creaturesHit > maxCreaturesHit then
        maxCreaturesHit = creaturesHit
        candidates.bestAoe = {id = id, creatures = creaturesHit}
      end
    end
  end

  -- Map target modes to their candidate
  local modeToCandidate = {
    [autoTargetModes["A"]] = candidates.closest,
    [autoTargetModes["B"]] = candidates.farthest,
    [autoTargetModes["C"]] = candidates.lowestHealth,
    [autoTargetModes["D"]] = candidates.highestHealth,
    [autoTargetModes["E"]] = candidates.bestAoe,
    [autoTargetModes["F"]] = candidates.closestLowHealth,
    [autoTargetModes["G"]] = candidates.closestHighHealth,
    [autoTargetModes["H"]] = candidates.farthestLowHealth,
    [autoTargetModes["I"]] = candidates.farthestHighHealth,
  }

  local selected = modeToCandidate[helperConfig.autoTargetMode]
  local target = selected and selected.id and g_map.getCreatureById(selected.id) or nil

  local currentTarget = g_game.getAttackingCreature()
  if target and not (currentTarget and currentTarget:getId() == target:getId()) then
    if g_game.getFollowingCreature() then
      g_game.cancelFollow()
    end
    g_game.doThing(false)
    g_game.attack(target)
    g_game.doThing(true)
  end
end


eventTable.checkAutoTarget.action = checkAutoTarget

function checkFriendHealing()
  if not hotkeyHelperStatus then return end
  local localPlayer = g_game.getLocalPlayer()
  if localPlayer and localPlayer:isPartyMember() then
    onFriendHealing(localPlayer)
  end
end

eventTable.checkFriendHealing.action = checkFriendHealing

local lastHaste = 0

function checkAutoHaste()
  if not hotkeyHelperStatus then return end

  local localPlayer = g_game.getLocalPlayer()
  if not localPlayer or helperConfig.haste[1].id == 0 then
    return true
  end

  if not helperConfig.haste[1].enabled then
    return true
  end

  if not helperConfig.haste[1].safecast and player:isInPz() then
    return true
  end

  local spellId = helperConfig.haste[1].id
  local spell = Spells.getSpellByClientId(spellId)
  if not spell or spell.id == 0 then
    return false
  end

  if not checkHealthPriority() then
    return
  end

  local currentMillis = g_clock.millis()
  local nextTime = lastHaste + (spell.duration or 30000)  -- nosso SpellInfo nao tem duration; 30s de padrao

  if currentMillis < nextTime then
    return
  end

  g_game.doThing(false)
  g_game.talk(spell.words, true)
  g_game.doThing(true)

  lastHaste = currentMillis
end

eventTable.checkAutoHaste.action = checkAutoHaste

function checkHealthPriority()
  if not hotkeyHelperStatus then return end
  for _, spell in ipairs(helperConfig.spells) do
    local healthPercent = (player:getHealth() / player:getMaxHealth()) * 100
    if spell.id ~= 0 and healthPercent <= tonumber(spell.percent) then
      return false
    end
  end
  return true
end

function toggleReconnect(checked)
  local currentCharacterName = g_game.getCharacterName()
  helperConfig.autoReconnect = checked
  if modules.client_login and modules.client_login.saveAutoReconnect then
    modules.client_login.saveAutoReconnect(currentCharacterName, checked)
  end
end

function onFriendHealing(localPlayer)
  if not hotkeyHelperStatus then return end

  local primaryHealing = helperConfig.friendhealing[1]
  local secondaryHealing = helperConfig.friendhealing[2]
  local gransioHealing1 = helperConfig.gransiohealing[1]
  local gransioHealing2 = helperConfig.gransiohealing[2]

  local position = localPlayer:getPosition()
  local partyMembers = (modules.game_party_list and modules.game_party_list.getUpcomingPartyMembers
    and modules.game_party_list.getUpcomingPartyMembers()) or {}

  table.sort(partyMembers, function(a, b)
    if a:getName() == primaryHealing.name then
      return true
    elseif b:getName() == primaryHealing.name then
      return false
    else
      return a:getName() < b:getName()
    end
  end)

  for _, member in ipairs(partyMembers) do
    repeat   -- envolve o corpo: break aqui = "continue" do laco
    if not member:isPlayer() then
      break
    end

    local memberHealth = member:getHealthPercent()
    local isInSight = g_map.isSightClear(position, member:getPosition()) and isWithinReach(position, member:getPosition())

    if not isInSight then
      break
    end

    if gransioHealing1.enabled and member:getName() == gransioHealing1.name and memberHealth <= gransioHealing1.percent then
      useAutoGranSio(member)
    end

    if gransioHealing2.enabled and member:getName() == gransioHealing2.name and memberHealth <= gransioHealing2.percent then
      useAutoGranSio(member)
    end

    if primaryHealing.enabled then
      if member:getName() == primaryHealing.name and memberHealth <= primaryHealing.percent and member:isPartyMember() then
        if translateVocation(localPlayer:getVocation()) == 5 then
          useAutoUH(member)
        elseif translateVocation(localPlayer:getVocation()) == 9 then
          useAutoTioSio(member)
        else
          useAutoSio(member)
        end
      end
    end

    if secondaryHealing.enabled then
      if member:getName() == secondaryHealing.name and memberHealth <= secondaryHealing.percent and member:isPartyMember() then
        if translateVocation(localPlayer:getVocation()) == 5 then
          useAutoUH(member)
        elseif translateVocation(localPlayer:getVocation()) == 9 then
          useAutoTioSio(member)
        else
          useAutoSio(member)
        end
      end
    end

    until true   -- era ::continue:: (Lua 5.1 nao tem goto)
  end
end


function reset()
  for i = 0, 2 do
    removeAction("spell", healingPanel:recursiveGetChildById("spellButton" .. i))
    removeAction("potion", healingPanel:recursiveGetChildById("potionButton" .. i))
    removeAction("shooter", shooterPanel:recursiveGetChildById("attackSpellButton" .. i))
    if i < 2 then
      removeAction("rune", runePanel:recursiveGetChildById("runeShooterButton" .. i))
    end
  end

  removeAction("training", toolsPanel:recursiveGetChildById("spellTrainingButton0"))
  removeAction("haste", toolsPanel:recursiveGetChildById("hasteButton0"))
end

function removeAction(type, button, keepInfo)
  local slotIndex = tonumber(button:getId():match("%d+"))
  if type == "spell" then
    helperConfig.spells[slotIndex + 1].id = 0
    helperConfig.spells[slotIndex + 1].percent = 80
    local button = healingPanel:recursiveGetChildById("spellButton" .. slotIndex)
    local percent = healingPanel:recursiveGetChildById("spellPercentLabel" .. slotIndex)
    button:setImageSource("/images/game/actionbar/actionbarslot")
    button:setImageClip("0 0 34 34")
    button:setBorderWidth(0)
    button:removeTooltip()
    percent:setText("80%")
  elseif type == "shooter" then
    if not keepInfo then
      local profile = getShooterProfile()
      profile.spells[slotIndex + 1].id = 0
      profile.spells[slotIndex + 1].percent = 80
      profile.spells[slotIndex + 1].creatures = 1
      profile.spells[slotIndex + 1].forceCast = false
      profile.spells[slotIndex + 1].selfCast = false
    end
    local button = shooterPanel:recursiveGetChildById("attackSpellButton" .. slotIndex)
    button:setImageSource("/images/game/actionbar/actionbarslot")
    button:setImageClip("0 0 34 34")
    button:setBorderWidth(0)
    button:removeTooltip()
    local percent = shooterPanel:recursiveGetChildById("spellPercentLabel" .. slotIndex)
    shooterPanel:recursiveGetChildById("rmvPercentButton" .. slotIndex):setEnabled(true)
    shooterPanel:recursiveGetChildById("addPercentButton" .. slotIndex):setEnabled(true)
    percent:setText("80%")
    local forceCast = shooterPanel:recursiveGetChildById("conditionSetting" .. slotIndex)
    forceCast:setChecked(false)
    forceCast:setVisible(false)
    local creaturesMin = shooterPanel:recursiveGetChildById("countMinCreature" .. slotIndex)
    creaturesMin:setCurrentOption("1+")
    creaturesMin:enable()
    local selfCast = shooterPanel:recursiveGetChildById("selfCast" .. slotIndex)
    if selfCast then
      selfCast:destroy()
    end
  elseif type == "potion" then
    if not helperConfig.potions[slotIndex + 1] then
      helperConfig.potions[slotIndex + 1] = {}
    end

    if helperConfig.potions[slotIndex + 1].id == 7642 or helperConfig.potions[slotIndex + 1].id == 23374 then
      helperConfig.potions[slotIndex + 1].priority = 0
      local priorityButton = healingPanel:recursiveGetChildById("priority" .. slotIndex)
      priorityButton:setImageSource("/images/skin/show-gui-help-grey")
      priorityButton:setTooltip("Uses a healing or mana potion when your health or\nmana reaches the defined percentage.\nPaladins can click on this button to change the potion priority:\n  - Icon: Blue (Mana Priority)\n  - Icon: Red  (Health Priority)")
    end

    helperConfig.potions[slotIndex + 1].id = 0
    helperConfig.potions[slotIndex + 1].percent = 50
    local button = healingPanel:recursiveGetChildById("potionButton" .. slotIndex)
    button:setImageSource("/images/game/actionbar/actionbarslot")
    local percent = healingPanel:recursiveGetChildById("potionPercentLabel" .. slotIndex)
    if button.potionItem then
      button.potionItem:destroy()
    end
    percent:setText("50%")
  elseif type == "rune" then
    if not keepInfo then
      local profile = getShooterProfile()
      if not profile.runes[slotIndex + 1] then
        profile.runes[slotIndex + 1] = {}
      end

      profile.runes[slotIndex + 1].id = 0
      profile.runes[slotIndex + 1].creatures = 1
      profile.runes[slotIndex + 1].forceCast = false
    end
    local button = runePanel:recursiveGetChildById("runeShooterButton" .. slotIndex)
    button:setImageSource("/images/game/actionbar/actionbarslot")
    button:removeTooltip()
    local creaturesMin = runePanel:recursiveGetChildById("countMinCreature" .. slotIndex)
    creaturesMin:setCurrentOption("1+")
    creaturesMin:enable()
    local forceCast = runePanel:recursiveGetChildById("conditionSetting" .. slotIndex)
    forceCast:setVisible(false)
    forceCast:setChecked(false)
    if button.runeItem then
      button.runeItem:destroy()
    end

  elseif type == "training" then
    helperConfig.training[slotIndex + 1].id = 0
    helperConfig.training[slotIndex + 1].percent = 0
    helperConfig.training[slotIndex + 1].enabled = false
    local button = toolsPanel:recursiveGetChildById("spellTrainingButton" .. slotIndex)
    local percentOption = toolsPanel:recursiveGetChildById("spellTrainingPercent" .. slotIndex)
    button:setImageSource("/images/game/actionbar/actionbarslot")
    button:setImageClip("0 0 34 34")
    button:setBorderWidth(0)
    button:removeTooltip()
    percentOption:setCurrentOption("100%")
    toolsPanel:recursiveGetChildById("enableTraining" .. slotIndex):setChecked(false)
  elseif type == "haste" then
    helperConfig.haste[slotIndex + 1].id = 0
    helperConfig.haste[slotIndex + 1].enabled = false
    helperConfig.haste[slotIndex + 1].safecast = false
    local button = toolsPanel:recursiveGetChildById("hasteButton" .. slotIndex)
    button:setImageSource("/images/game/actionbar/actionbarslot")
    button:setImageClip("0 0 34 34")
    button:setBorderWidth(0)
    button:removeTooltip()
    toolsPanel:recursiveGetChildById("enableHaste" .. slotIndex):setChecked(false)
    toolsPanel:recursiveGetChildById("castOnPz"):setChecked(false)
  elseif type == "exercise" then
    local box = toolsPanel:recursiveGetChildById("autoTrainingItem")
    box:setImageSource("/images/game/actionbar/actionbarslot")
    if button.potionItem then
      button.potionItem:destroy()
    end
  end
end

function loadProfileOptions()
  local profile = helperConfig.selectedShooterProfile
  local presets = presetsPanel:recursiveGetChildById('presets')
  if presets then
    if presets:getOptionsCount() > 0 then
      return
    end

    local profileNames = {}

    for profileName, _ in pairs(helperConfig.shooterProfiles) do
      table.insert(profileNames, profileName)
    end

    table.sort(profileNames)

    for _, profileName in ipairs(profileNames) do
      presets:addOption(profileName)
    end

    presets:setCurrentOption(profile)
    presets:updateCurrentOption(profile)
  end
end


function loadShooterProfileByName(profileName)
  helperConfig.selectedShooterProfile = profileName
  local profile = getShooterProfile()
  if not profile then
    return
  end

  local currentPresetLabel = helperTracker:recursiveGetChildById("currentPresetName")
  if currentPresetLabel then
    currentPresetLabel:setText(profileName)
  end

  if profile.autoTargetMode then
    helperConfig.autoTargetMode = profile.autoTargetMode
    local autoTargetMode = enableButtons:recursiveGetChildById("autoTargetMode")
    if autoTargetMode then
      for k, v in pairs(autoTargetModes) do
        if v == profile.autoTargetMode then
          autoTargetMode:setCurrentOption(k)
          break
        end
      end
    end
  end

  for k, v in pairs(profile.spells) do
    if v.id <= 0 then
      removeAction("shooter", shooterPanel:recursiveGetChildById("attackSpellButton" .. k - 1))
    else
      local button = shooterPanel:recursiveGetChildById("attackSpellButton" .. k - 1)
      local minCreatures = shooterPanel:recursiveGetChildById("countMinCreature" .. k - 1)
      local priority = shooterPanel:recursiveGetChildById("priority" .. k - 1)
      local forceCast = shooterPanel:recursiveGetChildById("conditionSetting" .. k - 1)
      local selfCast = shooterPanel:recursiveGetChildById("selfCast" .. k - 1)
      forceCast:setChecked(v.forceCast)
      priority:setCurrentOption(numberToOrdinal(v.priority))
      minCreatures:setCurrentOption(tostring(v.creatures) .. "+")
      local spell = Spells.getSpellDataById(v.id)
      if spell then
        local spellId = SpellIcons[spell.icon][1]
        local source = SpelllistSettings['Default'].iconsFolder
        local clip = Spells.getImageClipNormal(spellId, 'Default')
        button:setImageSource(source)
        button:setImageClip(clip)
        button:setBorderColorTop("#1b1b1b")
        button:setBorderColorLeft("#1b1b1b")
        button:setBorderColorRight("#757575")
        button:setBorderColorBottom("#757575")
        button:setBorderWidth(1)
        button:setSpellPreviewTooltipById(v.id, "Spell: " .. Spells.getSpellNameByWords(spell.words) .. "\nWords: " .. spell.words)
        if table.contains(bothCastTypeSpells, spell.id) then
          if not selfCast then
            selfCast = g_ui.createWidget('CheckBox', minCreatures:getParent())
            if selfCast then
              local style = {
                ["width"] = 12,
                ["anchors.top"] = "countMinCreature" .. k - 1 .. ".top",
                ["anchors.left"] = "countMinCreature" .. k - 1 .. ".right",
                ["margin-top"] = 7,
                ["margin-left"] = 5
              }
              selfCast:mergeStyle(style)
              selfCast:setId('selfCast' .. k - 1)
              selfCast:setTooltip('Cast on yourself')
              selfCast:setVisible(true)
              selfCast:setChecked(v.selfCast)
              selfCast.onCheckChange = function() toggleSelfCast(selfCast:getId():match("%d+"), selfCast:isChecked()) end
            end
          end
        else
          if forceCast then
            if selfCast then
              selfCast:destroy()
            end
            forceCast:setTooltip(tr('Cast if have +1 creatures'))
          end
        end
        if minCreatures and (spell.range > 0 or not spell.area) and not table.contains(bothCastTypeSpells, spell.id) then
          minCreatures:setCurrentOption("1+")
          minCreatures:disable()
          v.creatures = 1
          forceCast:setVisible(true)
        else
          minCreatures:setEnabled(true)
          minCreatures:setCurrentOption(tostring(v.creatures) .. "+")
          forceCast:setVisible(false)
          forceCast:setChecked(false)
        end
      end

      updateButton(button)
      local percentOption = shooterPanel:recursiveGetChildById("spellPercentLabel" .. k - 1)
      percentOption:setText(tostring(v.percent) .. "%")
      if v.percent <= 1 then
        shooterPanel:recursiveGetChildById("rmvPercentButton" .. k - 1):setEnabled(false)
      elseif v.percent >= 99 then
        shooterPanel:recursiveGetChildById("addPercentButton" .. k - 1):setEnabled(false)
      end
    end
  end
  for k, v in pairs(profile.runes) do
    if v.id <= 0 then
      removeAction("rune", runePanel:recursiveGetChildById("runeShooterButton" .. k - 1))
    else
      local button = runePanel:recursiveGetChildById("runeShooterButton" .. k - 1)
      if button.runeItem then
        button.runeItem:destroy()
      end
      local itemWidget = g_ui.createWidget('RuneItem', button)
      itemWidget:setItemId(v.id)
      itemWidget:setId('runeItem')
      local creaturesMin = runePanel:recursiveGetChildById("countMinCreature" .. k - 1)
      creaturesMin:setCurrentOption(tostring(v.creatures) .. "+")
      local forceCast = runePanel:recursiveGetChildById("conditionSetting" .. k - 1)
      forceCast:setVisible(false)
      forceCast:setChecked(v.forceCast)
      local rune = Spells.getRuneSpellByItem(v.id)
      if rune then
        if not rune.area then
          creaturesMin:disable()
          forceCast:setVisible(true)
        else
          creaturesMin:setEnabled(true)
          creaturesMin:setCurrentOption(tostring(v.creatures) .. "+")
          forceCast:setVisible(false)
          forceCast:setChecked(false)
        end
        button:setSpellPreviewTooltipById(rune.id, string.format(rune.name .. " %s", rune.area and "(Area Damage)" or "(Single Damage)"))

      end
      local priorityOption = runePanel:recursiveGetChildById("runePriority" .. k - 1)
      priorityOption:setCurrentOption(numberToOrdinal(v.priority))
    end
  end
end

function onLoadHelperData()
  for k, v in pairs(helperConfig.spells) do
    if v.id ~= 0 then
      local button = healingPanel:recursiveGetChildById("spellButton" .. k - 1)
      local spell = Spells.getSpellDataById(v.id)
      if spell then
        local spellId = SpellIcons[spell.icon][1]
        local source = SpelllistSettings['Default'].iconsFolder
        local clip = Spells.getImageClipNormal(spellId, 'Default')
        button:setImageSource(source)
        button:setImageClip(clip)
        button:setBorderColorTop("#1b1b1b")
        button:setBorderColorLeft("#1b1b1b")
        button:setBorderColorRight("#757575")
        button:setBorderColorBottom("#757575")
        button:setBorderWidth(1)
        button:setSpellPreviewTooltipById(v.id, "Spell: " .. Spells.getSpellNameByWords(spell.words) .. "\nWords: " .. spell.words)
      end
    end
    local percentOption = healingPanel:recursiveGetChildById("spellPercentLabel" .. k - 1)
    percentOption:setText(tostring(v.percent) .. "%")
  end

  for k, v in pairs(helperConfig.potions) do
    if v.id ~= 0 then
      local button = healingPanel:recursiveGetChildById("potionButton" .. k - 1)
      local itemWidget = g_ui.createWidget('PotionItem', button)
      itemWidget:setItemId(v.id)
      itemWidget:setId('potionItem')
      if v.id == 7642 or v.id == 23374 then
        local priorityButton = healingPanel:recursiveGetChildById("priority" .. k - 1)
        if v.priority == 1 then
          priorityButton:setImageSource("/images/skin/show-gui-help-red")
          priorityButton:setTooltip("This potion is healing health...")
          if priorityButton.setActionId then priorityButton:setActionId(1) end
          helperConfig.potions[k].priority = 1
        else
          priorityButton:setImageSource("/images/skin/show-gui-help-blue")
          priorityButton:setTooltip("This potion is healing mana...")
          if priorityButton.setActionId then priorityButton:setActionId(2) end
          helperConfig.potions[k].priority = 2
        end
      end
    end

    local percentOption = healingPanel:recursiveGetChildById("potionPercentLabel" .. k - 1)
    percentOption:setText(tostring(v.percent) .. "%")
  end

  for k, v in pairs(helperConfig.training) do
    if v.id ~= 0 then
      local button = toolsPanel:recursiveGetChildById("spellTrainingButton" .. k - 1)
      local spell = Spells.getSpellDataById(v.id)
      if spell then
        local spellId = SpellIcons[spell.icon][1]
        local source = SpelllistSettings['Default'].iconsFolder
        local clip = Spells.getImageClipNormal(spellId, 'Default')
        button:setImageSource(source)
        button:setImageClip(clip)
        button:setBorderColorTop("#1b1b1b")
        button:setBorderColorLeft("#1b1b1b")
        button:setBorderColorRight("#757575")
        button:setBorderColorBottom("#757575")
        button:setBorderWidth(1)
        button:setSpellPreviewTooltipById(v.id, "Spell: " .. Spells.getSpellNameByWords(spell.words) .. "\nWords: " .. spell.words)
      end
      local percentOption = toolsPanel:recursiveGetChildById("spellTrainingPercent" .. k - 1)
      percentOption:setCurrentOption(tostring(v.percent) .. "%")
      toolsPanel:recursiveGetChildById("enableTraining" .. k - 1):setChecked(v.enabled)
    end
  end

  for k, v in pairs(helperConfig.haste) do
    if v.id ~= 0 then
      local button = toolsPanel:recursiveGetChildById("hasteButton" .. k - 1)
      local spell = Spells.getSpellDataById(v.id)
      if spell then
        local spellId = SpellIcons[spell.icon][1]
        local source = SpelllistSettings['Default'].iconsFolder
        local clip = Spells.getImageClipNormal(spellId, 'Default')

        button:setImageSource(source)
        button:setImageClip(clip)
        button:setBorderColorTop("#1b1b1b")
        button:setBorderColorLeft("#1b1b1b")
        button:setBorderColorRight("#757575")
        button:setBorderColorBottom("#757575")
        button:setBorderWidth(1)
        button:setSpellPreviewTooltipById(v.id, "Spell: " .. Spells.getSpellNameByWords(spell.words) .. "\nWords: " .. spell.words)
      end
      toolsPanel:recursiveGetChildById("enableHaste" .. k - 1):setChecked(v.enabled)
      toolsPanel:recursiveGetChildById("castOnPz"):setChecked(v.safecast)
    end
  end
  loadShooterProfileByName(helperConfig.selectedShooterProfile)
  toolsPanel:recursiveGetChildById("eatFood"):setChecked(helperConfig.autoEatFood)
  toolsPanel:recursiveGetChildById("reconnect"):setChecked(helperConfig.autoReconnect)
  toolsPanel:recursiveGetChildById("changeGold"):setChecked(helperConfig.autoChangeGold)
  enableButtons:recursiveGetChildById("enableMagicShooter"):setChecked(helperConfig.magicShooterEnabled)
  enableButtons:recursiveGetChildById("enableAutoTarget"):setChecked(helperConfig.autoTargetEnabled)
  local autoTargetMode = enableButtons:recursiveGetChildById("autoTargetMode")
  for k, v in pairs(autoTargetModes) do
    if v == helperConfig.autoTargetMode then
      autoTargetMode:setCurrentOption(k)
      break
    end
  end
end

function saveSettings()
  local player = g_game.getLocalPlayer()
  if not player then
    return
  end

  if not LoadedPlayer:isLoaded() then return end

  local folder = "/characterdata/".. LoadedPlayer:getId() .."/helper.json"
	local status, result = pcall(function() return json.encode(helperConfig, 2) end)
	if not status then
		return onError("Error while saving helper profile settings. Data won't be saved. Details: " .. result)
	end

	if result:len() > 100 * 1024 * 1024 then
	  return onError("Something went wrong, file is above 100MB, won't be saved")
	end

	g_resources.writeFileContents(folder, result)
end

function isValidTrainingSpell(spellId)
  if spellId == 0 then
    return true
  end
  
  local spell = Spells.getSpellByClientId(spellId)
  if not spell then
    return false
  end
  
  local playerVocation = translateVocation(player:getVocation())
  local spells = SpellInfo['Default']
  
  for spellName, spellData in pairs(spells) do
    if spellData.id == spellId then
      -- Check if it's a valid training spell (group 2 or 3) and not in ignored list
      local groupIds = Spells.getGroupIds(spellData)
      local isValidGroup = table.contains(groupIds, 3) or table.contains(groupIds, 2)
      local isNotIgnored = not ignoredTrainingSpells[spellData.id]
      local isNotHaste = not table.contains(hasteWhiteList[playerVocation], spellData.id)
      
    end
  end
  
  return false
end

function loadSettings()
  local player = LoadedPlayer:getId()
  local folder = "/characterdata/".. player .."/helper.json"

  helperConfig = {
    spells = {
      { id = 0, percent = 80 },
      { id = 0, percent = 80 },
      { id = 0, percent = 80 }
    },
    potions = {
      { id = 0, percent = 50, priority = 0 },
      { id = 0, percent = 50, priority = 0},
      { id = 0, percent = 50, priority = 0 }
    },
    training = {
      {id = 0, percent = 0, enabled = false }
    },
    haste = {
      {id = 0, enabled = false, safecast = false }
    },
    friendhealing = {
      {name = "", percent = 0, enabled = false },
      {name = "", percent = 0, enabled = false }
    },
    gransiohealing = {
      {name = "", percent = 0, enabled = false },
      {name = "", percent = 0, enabled = false }
    },

    shooterProfiles = {
      ["Default"] = deepCopy(defaultShooterProfile)
    }, selectedShooterProfile = "Default",

    autoEatFood = false,
    autoReconnect = false,
    autoChangeGold = false,
    magicShooterEnabled = false,
    magicShooterOnHold = false,
    autoTargetEnabled = false,
    autoTargetMode = autoTargetModes["F"],
    currentLockedTargetId = 0
  }

  if g_resources.fileExists(folder) then
		local status, result = pcall(function()
			return json.decode(g_resources.readFileContents(folder))
		end)

		if not status then
			return false
		end

		helperConfig = result

    -- hot-fix para caso ja tenha carregado vazio
    if not result.spells then
      helperConfig.spells = {
        { id = 0, percent = 80 },
        { id = 0, percent = 80 },
        { id = 0, percent = 80 }
      }
    end
    if #helperConfig.spells < 3 then
      table.insert(helperConfig.spells, { id = 0, percent = 0 })
    end
    for _, k in pairs(helperConfig.spells) do
      if k.percent == 0 then
        k.percent = 80
      end
    end
    if not result.potions then
      helperConfig.potions = {
        { id = 0, percent = 50, priority = 0 },
        { id = 0, percent = 50, priority = 0 },
        { id = 0, percent = 50, priority = 0 }
      }
    end
    for _, k in pairs(helperConfig.potions) do
      if k.percent == 0 then
        k.percent = 50
      end

      if not k.priority then
        k.priority = 0
      end
    end
    if not result.training then
      helperConfig.training = {
        {id = 0, percent = 0, enabled = false }
      }
    else
      -- Validate training spell ID to prevent manual JSON editing
      for i, trainingSpell in ipairs(helperConfig.training) do
        if not isValidTrainingSpell(trainingSpell.id) then
          trainingSpell.id = 0
          trainingSpell.percent = 0
          trainingSpell.enabled = false
        end
      end
    end
    if not result.haste then
      helperConfig.haste = {
        {id = 0, enabled = false, safecast = false }
      }
    end
    if not result.friendhealing then
      helperConfig.friendhealing = {
        {name = "", percent = 0, enabled = false },
        {name = "", percent = 0, enabled = false }
      }
    end
    if not result.gransiohealing then
      helperConfig.gransiohealing = {
        {name = "", percent = 0, enabled = false },
        {name = "", percent = 0, enabled = false }
      }
    end
    if not result.shooterProfiles then
      result.selectedShooterProfile = "Default"
      result.shooterProfiles = {
        ["Default"] = defaultShooterProfile
      }
    end

    for profileName, profile in pairs(helperConfig.shooterProfiles) do
      if not profile.autoTargetMode then
        profile.autoTargetMode = autoTargetModes['F']
      end
    end

    if not result.autoEatFood then
      helperConfig.autoEatFood = false
    end
    if not result.autoReconnect then
      helperConfig.autoReconnect = false
    end
    if not result.autoChangeGold then
      helperConfig.autoChangeGold = false
    end
    if not result.magicShooterEnabled then
      helperConfig.magicShooterEnabled = false
    end
    if not result.magicShooterOnHold then
      helperConfig.magicShooterOnHold = false
    end
    if not result.autoTargetEnabled then
      helperConfig.autoTargetEnabled = false
    end
    if not result.autoTargetMode then
      helperConfig.autoTargetMode = autoTargetModes["F"]
    end
    if not result.currentLockedTargetId then
      helperConfig.currentLockedTargetId = 0
    end
		return true
	end
end

function checkExerciseEvent()
  local checkBox = toolsPanel:recursiveGetChildById("autoTrainingCheck")
  if not checkBox:isChecked() then
    return
  end

  local itemBox = toolsPanel:recursiveGetChildById("autoTrainingItem").potionItem
  if not itemBox or itemBox:getItemId() == 0 then
    return checkBox:setChecked(false)
  end

  local itemId = itemBox:getItemId()
  if itemId == 0 then
    return checkBox:setChecked(false)
  end

  if contarNoInventario(itemId) == 0 then
    return checkBox:setChecked(false)
  end

  local dummy = getExerciseDummy()
  if not dummy then
    modules.game_textmessage.displayGameMessage("No exercise dummy found.")
    checkBox:setChecked(false)
    return
  end

  g_game.doThing(false)
  g_game.useInventoryItemWith(itemId, dummy)
  g_game.doThing(true)
end

function getExerciseDummy()
  local playerPos = player:getPosition()
  local itemList = {}
  for _, id in pairs(exerciseDummies) do
    local items = g_map.findItemsById(id, 5)
    if items then
      for pos, ptr in pairs(items) do
        if pos.z == playerPos.z then
          itemList[#itemList + 1] = {position = pos, item = ptr}
        end
      end
    end
  end

  table.sort(itemList, function(a, b)
    return getDistanceBetween(playerPos, a.position) < getDistanceBetween(playerPos, b.position)
  end)

  for _, data in pairs(itemList) do
    if g_map.isSightClear(data.position, playerPos) then
      return data.item
    end
  end
  return nil
end

eventTable.checkExerciseEvent.action = checkExerciseEvent

function assignExerciseEvent(button)
  g_mouse.updateGrabber(mouseGrabberWidget, 'target')
  mouseGrabberWidget:grabMouse()
  helper:hide()
  g_mouse.pushCursor('target')
  mouseGrabberWidget.onMouseRelease = function(self, mousePosition, mouseButton)
      onAssignExercise(self, mousePosition, mouseButton, button)
  end
end

function onAssignExercise(self, mousePosition, mouseButton, button)
  g_mouse.updateGrabber(mouseGrabberWidget, 'target')
  mouseGrabberWidget:ungrabMouse()
  g_mouse.popCursor('target')
  mouseGrabberWidget.onMouseRelease = nil
  helper:show()

  local rootWidget = g_ui.getRootWidget()
  if not rootWidget then
    return true
  end

  local clickedWidget = rootWidget:recursiveGetChildByPos(mousePosition, false)
  if not clickedWidget then
    return true
  end

  local exerciseId = 0
  if clickedWidget:getClassName() == 'UIItem' and not clickedWidget:isVirtual() then
    local item = clickedWidget:getItem()
    if item then
      exerciseId = item:getId()
    end
  end

  if table.find(exercises, exerciseId) then
    button:setImageSource('/images/ui/item')
    if not button:getChildById('potionItem') then
      local itemWidget = g_ui.createWidget('PotionItem', button)
      if itemWidget then
          itemWidget:setId('potionItem')
      end
    end
    local itemWidget = button:getChildById('potionItem')
    if itemWidget then
      itemWidget:setItemId(exerciseId)
    end
  else
    modules.game_textmessage.displayFailureMessage(tr('Invalid exercise!'))
  end
end

function onCheckPotionPriority(button)
  local index = tonumber(button:getId():match("%d+"))
  if helperConfig.potions[index + 1].priority == 0 then
    return true
  end

  if button:getActionId() == 1 then
    button:setActionId(2)
    button:setImageSource("/images/skin/show-gui-help-blue")
    button:setTooltip("This potion is healing mana...")
    helperConfig.potions[index + 1].priority = 2
  else
    button:setActionId(1)
    button:setImageSource("/images/skin/show-gui-help-red")
    button:setTooltip("This potion is healing health...")
    helperConfig.potions[index + 1].priority = 1
  end
end

function botStatus()
  local helperStatus = helper.contentPanel:recursiveGetChildById("helperStatus")
  local helperStatusLabel = helper.contentPanel:recursiveGetChildById("helperStatusLabel")
  local helperTrackerStatus = helperTracker:recursiveGetChildById("helperStatus")

  hotkeyHelperStatus = not hotkeyHelperStatus

  if hotkeyHelperStatus then
    helperStatus:setImageSource("/images/store/icon-yes")
    helperStatusLabel:setText("Enabled")
    helperTrackerStatus:setText("Active")
    helperTrackerStatus:setColor("#44ad25")
    helperStatus:setTooltip(" - Helper Status: Enabled\n\nYou can Enable or Disable the helper using\nthe default hotkey (Pause Break).\n\nAlso you can change the hotkey on settings.")
    modules.game_textmessage.displayFailureMessage(tr('Helper Status: Enabled'))
  else
    helperStatus:setImageSource("/images/store/icon-no")
    helperTrackerStatus:setText("Inactive")
    helperStatusLabel:setText("Disabled")
    helperTrackerStatus:setColor("#D33C3C")
    helperStatus:setTooltip(" - Helper Status: Disabled\n\nYou can Enable or Disable the helper using\nthe default hotkey (Pause Break).\n\nAlso you can change the hotkey on settings.")
    modules.game_textmessage.displayFailureMessage(tr('Helper Status: Disabled'))
  end

  if not helperTracker.clickHandlersSetup then
    if helperTrackerStatus then
      helperTrackerStatus.onClick = function()
        botStatus()
      end
      helperTrackerStatus:setTooltip("Click to toggle Helper status")
    end

    local shooterStatusWidget = helperTracker:recursiveGetChildById("shooterStatus")
    if shooterStatusWidget then
      shooterStatusWidget.onClick = function()
        local widget = shooterPanel:recursiveGetChildById("enableMagicShooter")
        if widget then
          widget:setChecked(not widget:isChecked())
          toggleMagicShooter(widget)
        end
      end
      shooterStatusWidget:setTooltip("Click to toggle RTCaster")
    end

    local targetStatusWidget = helperTracker:recursiveGetChildById("targetStatus")
    if targetStatusWidget then
      targetStatusWidget.onClick = function()
        local widget = shooterPanel:recursiveGetChildById("enableAutoTarget")
        if widget then
          widget:setChecked(not widget:isChecked())
          toggleAutoTarget(widget)
        end
      end
      targetStatusWidget:setTooltip("Click to toggle Auto Target")
    end

    local currentPresetWidget = helperTracker:recursiveGetChildById("currentPresetName")
    if currentPresetWidget then
      currentPresetWidget.onClick = function()
        toggleShooterPreset()
      end
      currentPresetWidget:setTooltip("Click to cycle through shooter presets")
    end

    helperTracker.clickHandlersSetup = true
  end

  local shooterTracker = helperTracker:recursiveGetChildById("shooterStatus")
  if shooterTracker then
    shooterTracker:setText(helperConfig.magicShooterEnabled and "Active" or "Inactive")
    shooterTracker:setColor(helperConfig.magicShooterEnabled and "#44ad25" or "#D33C3C")
  end

  local targetTracker = helperTracker:recursiveGetChildById("targetStatus")
  if targetTracker then
    targetTracker:setText(helperConfig.autoTargetEnabled and "Active" or "Inactive")
    targetTracker:setColor(helperConfig.autoTargetEnabled and "#44ad25" or "#D33C3C")
  end

  local currentPresetLabel = helperTracker:recursiveGetChildById("currentPresetName")
  if currentPresetLabel then
    currentPresetLabel:setText(helperConfig.selectedShooterProfile)
    currentPresetLabel:setTooltip("Click to cycle through shooter presets")
  end
end

function toggleNextWindow()
  local widgetList = {
    "healingMenu",
    "toolsMenu",
    "shooterMenu"
  }

  local selectedIndex = nil
  for i, widget in ipairs(widgetList) do
    if widget == menuId then
      selectedIndex = i
      break
    end
  end

  if not selectedIndex then
    selectedIndex = 1
  end

  local nextWidgetId = (selectedIndex == #widgetList and 1 or selectedIndex + 1)
  menuId = widgetList[nextWidgetId]
  loadMenu(menuId)
end

function manageHotkeys(typo)
  helper:hide()
  local assignWindow = g_ui.createWidget('ActionAssignWindow', rootWidget)
  assignWindow:setText("Enable/Disable State")
  assignWindow:grabKeyboard()

  local currentHotkey = ""
  local chatMode = Options.isChatOnEnabled
  local currentBind = KeyBind:getKeyBind("Helper", typo)
  if currentBind then
    currentHotkey = currentBind:getFirstKey()
  end

  assignWindow.display:setText(currentHotkey)
  assignWindow.desc:setText("Assign or edit a hotkey to manage Target/Shooter state.")
  assignWindow:setHeight(190)
  g_client.setInputLockWidget(assignWindow)

  assignWindow.onKeyDown = function(assignWindow, keyCode, keyboardModifiers, keyText)
    local keyCombo = determineKeyComboDesc(keyCode, keyboardModifiers, keyText)
    local resetCombo = {"Shift", "Ctrl", "Alt"}
    if table.contains(resetCombo, keyCombo) then
      assignWindow.display:setText('')
      assignWindow.warning:setVisible(false)
      assignWindow.buttonOk:setEnabled(true)
      return true
    end

    assignWindow.display:setText(keyCombo)
    assignWindow.warning:setVisible(false)
    assignWindow.buttonOk:setEnabled(true)
    if KeyBinds:hotkeyIsUsed(keyCombo) or __ab('isHotkeyUsed', keyCombo, false) or __ab('isHotkeyUsed', keyCombo, true) then
      assignWindow.warning:setVisible(true)
      assignWindow.warning:setText("This hotkey is already in use and will be overwritten.")
    end

    if table.contains(blockedKeys, keyCombo) then
      assignWindow.warning:setVisible(true)
      assignWindow.warning:setText("This hotkey is already in use and cannot be overwritten.")
      assignWindow.buttonOk:setEnabled(false)
    end
    return true
  end

  assignWindow.buttonOk.onClick = function()
    local text = tostring(assignWindow.display:getText())
    if #text == 0 then
      if currentBind then
        Options.removeActionHotkey(chatMode and "chatOn" or "chatOff", currentBind.jsonName, false)
        KeyBinds:setupAndReset(Options.currentHotkeySetName, chatMode and "chatOn" or "chatOff")
      end
      g_client.setInputLockWidget(nil)
      assignWindow:destroy()
      return true
    end

    if KeyBinds:hotkeyIsUsed(text) and text ~= '' then
      local key = KeyBind:getKeyBindByHotkey(text)
      if key then
        g_keyboard.unbindKeyDown(text, nil)
        Options.removeActionHotkey(chatMode and "chatOn" or "chatOff", key.jsonName)
      end
    end

    if __ab('isHotkeyUsedByChat', text, chatMode and "chatOn" or "chatOff") then
      local usedButton = __ab('getUsedHotkeyButton', text)
      if usedButton then
        Options.removeHotkey(usedButton:getId())
        g_keyboard.unbindKeyPress(text, nil, m_interface.getRootPanel())
        g_keyboard.unbindKeyDown(text, nil, m_interface.getRootPanel())
        usedButton.cache.hotkey = nil
        __ab('updateButton', usedButton)
      end
    end

    m_settings.CustomHotkeys.checkAndRemoveUsedHotkey(text, chatMode)
    if currentBind then
      Options.updateGeneralHotkey(chatMode and "chatOn" or "chatOff", currentBind.jsonName, text)
      KeyBinds:setupAndReset(Options.currentHotkeySetName, chatMode and "chatOn" or "chatOff")
      currentBind:setFirstKey(text)
      currentBind.firstKey = text
    end

    assignWindow:destroy()
    g_client.setInputLockWidget(nil)
  end

  assignWindow.buttonClear.onClick = function()
    if currentBind then
      Options.removeActionHotkey(chatMode and "chatOn" or "chatOff", currentBind.jsonName, false)
      KeyBinds:setupAndReset(Options.currentHotkeySetName, chatMode and "chatOn" or "chatOff")
    end

    assignWindow:destroy()
    g_client.setInputLockWidget(nil)
  end

  assignWindow.onDestroy = function(widget) helper:show(true) end
end

function onDropSpell(widget, spellWords)
  local spellData = Spells.getSpellDataByWords(spellWords)
  if not spellData then
    return
  end

  local isHealingPanel = string.match(widget:getId(), "^spellButton%d*")
  local isTrainingPanel = string.match(widget:getId(), "^spellTrainingButton")
  local isHastePanel = string.match(widget:getId(), "^hasteButton")
  local isAttackPanel = string.match(widget:getId(), "^attackSpellButton%d*")
  local profile = getShooterProfile()

  if isHealingPanel then
    onSetupDropSpell(widget, spellData, {2}, helperConfig.spells)
  elseif isTrainingPanel or isHastePanel then
    onSetupDropSupport(widget, spellData, isHastePanel)
  elseif isAttackPanel then
    onSetupDropSpell(widget, spellData, {1, 4, 8}, profile.spells)
  end
end

function onSetupDropSpell(button, spellData, groups, tableToAssign)
  local groupIds = Spells.getGroupIds(spellData)
  local function containsAnyGroup(groups, targetGroups)
      for _, group in ipairs(targetGroups) do
          if table.contains(groups, group) then
              return true
          end
      end
      return false
  end

  local spellId = SpellIcons[spellData.icon][1]
  local playerVocation = translateVocation(player:getVocation())
  local profile = getShooterProfile()

  if containsAnyGroup(groupIds, groups) and table.contains(spellData.vocations, playerVocation) and not ignoredSpellsIds[spellId] then
    local source = SpelllistSettings['Default'].iconsFolder
    local clip = Spells.getImageClipNormal(spellId, 'Default')
    local spell = Spells.getSpellByClientId(tonumber(spellId))

    button:setImageSource(source)
    button:setImageClip(clip)
    button:setBorderColorTop("#1b1b1b")
    button:setBorderColorLeft("#1b1b1b")
    button:setBorderColorRight("#757575")
    button:setBorderColorBottom("#757575")
    button:setBorderWidth(1)
    button:setSpellPreviewTooltipById(tonumber(spellData.id), "Spell: " .. spellData.name .. "\nWords: " .. spellData.words)

    local slotID = tonumber(button:getId():match("%d+"))
    if button:getId():find("attackSpellButton") then
      profile.spells[slotID + 1].id = tonumber(spellData.id)
    else
      tableToAssign[slotID + 1].id = tonumber(spellData.id)
    end

    if button:getId():find("attackSpellButton") and spell then
      local creaturesMin = shooterPanel:recursiveGetChildById("countMinCreature" .. slotID)
      local forceCast = shooterPanel:recursiveGetChildById("conditionSetting" .. slotID)
      local selfCast = shooterPanel:recursiveGetChildById("selfCast" .. slotID)
      if table.contains(bothCastTypeSpells, spell.id) then -- divine grenade self cast
        if not selfCast then
          selfCast = g_ui.createWidget('CheckBox', creaturesMin:getParent())
          local style = {
            ["width"] = 12,
            ["anchors.top"] = "countMinCreature" .. slotID .. ".top",
            ["anchors.left"] = "countMinCreature" .. slotID .. ".right",
            ["margin-top"] = 7,
            ["margin-left"] = 5
          }
          selfCast:mergeStyle(style)
          selfCast:setId('selfCast' .. slotID)
          selfCast:setTooltip('Cast on yourself')
          selfCast:setVisible(true)
          selfCast.onCheckChange = function() toggleSelfCast(selfCast:getId():match("%d+"), selfCast:isChecked()) end
        end
      else
        if forceCast then
          if selfCast then
            selfCast:destroy()
          end
          forceCast:setTooltip(tr('Cast if have +1 creatures'))
        end
      end

      if selfCast and not table.contains(bothCastTypeSpells, spell.id) then
        profile.spells[slotID + 1].selfCast = false
        selfCast:destroy()
      end

      if (spell.range > 0 or not spell.area) and not table.contains(bothCastTypeSpells, spell.id) then
        profile.spells[slotID + 1].creatures = 1
        creaturesMin:setCurrentOption("1+")
        creaturesMin:disable()
        if forceCast then
          forceCast:setChecked(profile.spells[slotID + 1].forceCast)
          forceCast:setVisible(true)
        end
      else
        creaturesMin:enable()
        if forceCast then
          forceCast:setChecked(false)
          forceCast:setVisible(false)
          profile.spells[slotID + 1].forceCast = false
        end
      end
    end
  end
end

function onSetupDropSupport(widget, spellData, hasteSpell)
  local playerVocation = translateVocation(player:getVocation())
  if hasteSpell and not table.contains(hasteWhiteList[playerVocation], spellData.id) then
    return
  end

  if not hasteSpell and not (table.contains(Spells.getGroupIds(spellData), 3) or table.contains(Spells.getGroupIds(spellData), 2)) then
    return
  end

  if not hasteSpell and table.contains(hasteWhiteList[playerVocation], spellData.id) then
    return
  end

  local spellId = SpellIcons[spellData.icon][1]
  if table.contains(spellData.vocations, playerVocation) and not ignoredTrainingSpells[spellData.id] then
    local source = SpelllistSettings['Default'].iconsFolder
    local clip = Spells.getImageClipNormal(spellId, 'Default')

    widget:setImageSource(source)
    widget:setImageClip(clip)
    widget:setBorderColorTop("#1b1b1b")
    widget:setBorderColorLeft("#1b1b1b")
    widget:setBorderColorRight("#757575")
    widget:setBorderColorBottom("#757575")
    widget:setBorderWidth(1)
    widget:setSpellPreviewTooltipById(tonumber(spellData.id), "Spell: " .. spellData.name .. "\nWords: " .. spellData.words)

    local slotID = tonumber(widget:getId():match("%d+"))
    if hasteSpell then
      helperConfig.haste[1].id = tonumber(spellData.id)
    else
      helperConfig.training[1].id = tonumber(spellData.id)
      if helperConfig.training[1].percent == 0 then
        helperConfig.training[1].percent = 100
        updateTrainingPercent('spellTrainingButton0', helperConfig.training[1].percent)
      end
    end
  end
end

function onSearchTextChange(text)
  local spellList = window:recursiveGetChildById('spellList')
  for _, child in pairs(spellList:getChildren()) do
      local name = child:getText():lower()
      if name:find(text:lower()) or text == '' or #text < 3 then
          child:setVisible(true)
      else
          child:setVisible(false)
      end
  end
end

function onClearSearchText()
  local search = window:recursiveGetChildById('searchText')
  search:setText('')
end

function toggleHelperTracker()
	if helperTracker:isVisible() then
		helperTracker:close()
		helperTracker:setParent(nil)
	else
		helperTracker:open()
		if m_interface.addToPanels(helperTracker) then
			helperTracker:getParent():moveChildToIndex(helperTracker, #helperTracker:getParent():getChildren())
		end
	end
end

function showTerms()
  if helperConfig.terms then
    show()
  else
    createHelperRules()
    helperRules:show()
    helperRules:focus()
  end
end

function closeTerms()
  helperRules:hide()
end

function createHelperRules()
  local rulesTextList = helperRules:recursiveGetChildById('rules')
  if rulesTextList then
    rulesTextList:destroyChildren()

    local longText = "\n           Extended Terms of Conditions for Helper Services\n\n" ..
                      " These Terms of Service establish the conditions under which D FATO GAMES LTDA provides 'Helper' and 'Additional Services' for the online RPG game 'RubinOT.' This document complements the 'RubinOT Service Agreement,' which all users must accept when creating an account.\n\n" ..

                      "2 - Cheating\n\n" ..
                      "2.H - Automations in RTC.\n If the player is using the RTC client and the RTCaster function to attack monsters and/or cast spells is active, they will undergo a standard check by our team. If the player absence is confirmed, a ban will be applied to the player and their account."

    local label = g_ui.createWidget('UILabel', rulesTextList)
    label:setText(longText)
    label:setColor('#c0c0c0')
    label:setFont('verdana-11px-rounded')
    label:setTextWrap(true)
    label:setTextAutoResize(true)
    label:setMarginRight(10)
    label:setMarginLeft(10)
    label:setBackgroundColor('#414141')
  end
end

function onHelperTermCondition(widgetId, value)
  helperRules:recursiveGetChildById('next'):setEnabled(value)
end

function onHelperTermConditionNext()
  helperRules:hide()
  show()
  helperConfig.terms = true
end

function hasAcceptedTerms()
  return helperConfig.terms
end

function move(panel, height, index, minimized, locked)
  helperTracker:setParent(panel)
  helperTracker:open()
  helperTracker:setHeight(height)

  if minimized then
    helperTracker:minimize()
  end
  if locked then
    helperTracker:lock(true)
  end
  if modules.game_sidebuttons and modules.game_sidebuttons.setButtonVisible then
    modules.game_sidebuttons.setButtonVisible("helperDialog", true)
  end
  return helperTracker
end


-- BLINDAGEM ----------------------------------------------------------------
-- Erro dentro do init de um modulo do load-later e FATAL: o client nao abre,
-- para num dialogo. Ja aconteceu duas vezes com este modulo (goto do Lua 5.2,
-- e depois um estilo herdado de base ainda nao registrada). Como o helper e
-- um extra, ele nao pode ter esse poder: se falhar, falha sozinho.
function init()
  local ok, err = pcall(initReal)
  if not ok then
    g_logger.error("[helper] init falhou, modulo desativado: " .. tostring(err))
    pcall(function()
      if helperButton then helperButton:destroy(); helperButton = nil end
    end)
  end
end

function terminate()
  local ok, err = pcall(terminateReal)
  if not ok then
    g_logger.error("[helper] terminate falhou: " .. tostring(err))
  end
end
