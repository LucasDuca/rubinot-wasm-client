minimapWidget = nil
minimapButton = nil
minimapWindow = nil
fullmapView = false
loaded = false
oldZoom = nil
oldPos = nil

-- No desktop o mapa era gravado no logout (offline) e no terminate(). No browser
-- NAO existe nenhum dos dois: F5, fechar a aba e queda de WebSocket matam o
-- modulo WASM sem passar por onGameEnd nem por terminate. Era por isso que a
-- exploracao evaporava -- nao era o armazenamento que falhava, e que nunca havia
-- arquivo para salvar. O timer e o unico gatilho confiavel: chamar de volta pro
-- WASM de dentro de um pagehide nao serve, porque com ASYNCIFY=1 o modulo pode
-- estar suspenso entre unwind e rewind.
SAVE_INTERVAL = 120 * 1000
saveEvent = nil

function init()
  minimapWindow = g_ui.loadUI('minimap', modules.game_interface.getRightPanel())
  minimapWindow:setContentMinimumHeight(64)

  if not minimapWindow.forceOpen then
    minimapButton = modules.client_topmenu.addRightGameToggleButton('minimapButton', 
      tr('Minimap') .. ' (Ctrl+M)', '/images/topbuttons/minimap', toggle)
    minimapButton:setOn(true)
  end

  minimapWidget = minimapWindow:recursiveGetChildById('minimap')

  local gameRootPanel = modules.game_interface.getRootPanel()
  g_keyboard.bindKeyPress('Alt+Left', function() minimapWidget:move(1,0) end, gameRootPanel)
  g_keyboard.bindKeyPress('Alt+Right', function() minimapWidget:move(-1,0) end, gameRootPanel)
  g_keyboard.bindKeyPress('Alt+Up', function() minimapWidget:move(0,1) end, gameRootPanel)
  g_keyboard.bindKeyPress('Alt+Down', function() minimapWidget:move(0,-1) end, gameRootPanel)
  g_keyboard.bindKeyDown('Ctrl+M', toggle)
  g_keyboard.bindKeyDown('Ctrl+Shift+M', toggleFullMap)

  minimapWindow:setup()

  connect(g_game, {
    onGameStart = online,
    onGameEnd = offline,
  })

  connect(LocalPlayer, {
    onPositionChange = updateCameraPosition
  })

  if g_game.isOnline() then
    online()
  end
end

function terminate()
  if saveEvent then removeEvent(saveEvent) saveEvent = nil end
  if g_game.isOnline() then
    saveMap()
  end

  disconnect(g_game, {
    onGameStart = online,
    onGameEnd = offline,
  })

  disconnect(LocalPlayer, {
    onPositionChange = updateCameraPosition
  })

  local gameRootPanel = modules.game_interface.getRootPanel()
  g_keyboard.unbindKeyPress('Alt+Left', gameRootPanel)
  g_keyboard.unbindKeyPress('Alt+Right', gameRootPanel)
  g_keyboard.unbindKeyPress('Alt+Up', gameRootPanel)
  g_keyboard.unbindKeyPress('Alt+Down', gameRootPanel)
  g_keyboard.unbindKeyDown('Ctrl+M')
  g_keyboard.unbindKeyDown('Ctrl+Shift+M')

  minimapWindow:destroy()
  if minimapButton then
    minimapButton:destroy()
  end
end

function toggle()
  if not minimapButton then return end
  if minimapButton:isOn() then
    minimapWindow:close()
    minimapButton:setOn(false)
  else
    minimapWindow:open()
    minimapButton:setOn(true)
  end
end

function onMiniWindowClose()
  if minimapButton then
    minimapButton:setOn(false)
  end
end

function online()
  loadMap()
  updateCameraPosition()
  if saveEvent then removeEvent(saveEvent) end
  saveEvent = cycleEvent(autoSaveMap, SAVE_INTERVAL)
end

function offline()
  if saveEvent then removeEvent(saveEvent) saveEvent = nil end
  saveMap()
end

function loadMap()
  local clientVersion = g_game.getClientVersion()

  g_minimap.clean()
  loaded = false

  -- TRES CAMADAS, da MAIOR para a MENOR precedencia. loadOtmm agora faz UNIAO
  -- tile a tile (minimap.cpp), entao a camada seguinte so preenche BURACO da
  -- anterior -- nunca substitui bloco inteiro, que era o bug antigo.
  --
  --  1. playerFile  : write dir (IDBFS). O que ESTE navegador observou ao vivo.
  --                   Carregado com readOnlyBase implicitamente FALSE = continua
  --                   cumulativo e autossuficiente, exatamente como hoje. E o que
  --                   garante que nenhuma falha do proxy possa perder dado.
  --  2. masterFile  : master compartilhado, baixado do proxy pelo shell.html e
  --                   escrito na raiz do MEMFS (o PHYSFS monta '/' como work dir,
  --                   resourcemanager.cpp:186-200). E o que faz o char da porta
  --                   8779 ver o que o char da 8778 explorou.
  --  3. packageFile : mapa do mundo que veio no bundle. Menor precedencia porque
  --                   e conversao offline dos assets (37% de ocupacao agregada,
  --                   mediana 12,2% por bloco): observacao ao vivo deve vencer.
  --
  -- 2 e 3 entram com readOnlyBase = TRUE: aparecem na tela mas NAO voltam para o
  -- disco no proximo saveOtmm. E o que torna o autosave barato.
  --
  -- O branch legado '/minimap.otmm' foi REMOVIDO de proposito: fileExists passa por
  -- resolvePath (resourcemanager.cpp:571-576), que quando o arquivo nao existe na
  -- raiz tenta os prefixos /mods, /data, /modules. Num perfil novo
  -- fileExists('/minimap.otmm') era SEMPRE true e resolvia para /data/minimap.otmm,
  -- fazendo o pacote ser carregado duas vezes -- a primeira sem readOnlyBase.
  local playerFile  = '/minimap' .. clientVersion .. '.otmm'
  local masterFile  = '/minimap_master.otmm'
  local packageFile = '/data/minimap.otmm'

  if g_resources.fileExists(playerFile) then
    loaded = g_minimap.loadOtmm(playerFile) or loaded
  end
  if g_resources.fileExists(masterFile) then
    loaded = g_minimap.loadOtmm(masterFile, true) or loaded
  end
  if g_resources.fileExists(packageFile) then
    loaded = g_minimap.loadOtmm(packageFile, true) or loaded
  end

  if not loaded then
    print("Minimap couldn't be loaded, file missing?")
  end
  minimapWidget:load()
end

function saveMap()
  local clientVersion = g_game.getClientVersion()
  local minimapFile = '/minimap' .. clientVersion .. '.otmm' 
  g_minimap.saveOtmm(minimapFile)
  minimapWidget:save()
  -- minimapWidget:save() so escreve o node 'Minimap' em MEMORIA
  -- (gamelib/ui/uiminimap.lua:80). Sem este flush as marcas e o zoom do minimapa
  -- tambem morrem no F5.
  g_settings.save()
end

-- Gatilho do cycleEvent. Sai cedo quando NADA mudou: o saveOtmm e zlib sincrono
-- na thread do jogo, e sem esta guarda ele rodaria a cada 2 min mesmo com o
-- jogador parado ou andando em area 100% conhecida (que e a maior parte do tempo
-- de uma conta madura).
function autoSaveMap()
  if not g_game.isOnline() then return end
  if g_minimap.getDirtyTiles() <= 0 then return end
  saveMap()
end

function updateCameraPosition()
  local player = g_game.getLocalPlayer()
  if not player then return end
  local pos = player:getPosition()
  if not pos then return end
  if not minimapWidget:isDragging() then
    if not fullmapView then
      minimapWidget:setCameraPosition(player:getPosition())
    end
    minimapWidget:setCrossPosition(player:getPosition())
  end
end

function toggleFullMap()
  if not fullmapView then
    fullmapView = true
    minimapWindow:hide()
    minimapWidget:setParent(modules.game_interface.getRootPanel())
    minimapWidget:fill('parent')
    minimapWidget:setAlternativeWidgetsVisible(true)
  else
    fullmapView = false
    minimapWidget:setParent(minimapWindow:getChildById('contentsPanel'))
    minimapWidget:fill('parent')
    minimapWindow:show()
    minimapWidget:setAlternativeWidgetsVisible(false)
  end

  local zoom = oldZoom or 0
  local pos = oldPos or minimapWidget:getCameraPosition()
  oldZoom = minimapWidget:getZoom()
  oldPos = minimapWidget:getCameraPosition()
  minimapWidget:setZoom(zoom)
  minimapWidget:setCameraPosition(pos)
end
