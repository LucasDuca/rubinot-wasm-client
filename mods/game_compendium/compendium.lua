-- game_compendium: porte para o OTClientV8-WASM (interpretador Lua 5.1, NAO LuaJIT).
--
-- O fonte de maio ja era sintaticamente compativel com Lua 5.1 (nao usa goto,
-- ::label::, continue, operador // nem os operadores bit a bit & | ~ << >>),
-- entao o corpo das funcoes permanece identico. As unicas mudancas do porte sao:
--   1) shim local de g_client.setInputLockWidget -- g_client e do client oficial
--      e nao existe neste fork (mesmo caso ja resolvido em game_dailyreward e
--      game_helper);
--   2) init()/terminate() blindados em pcall, mais guardas de nil, para que uma
--      falha de load (por exemplo o estilo NewMainWindow do .otui nao estar
--      definido neste fork) nunca derrube o client.

local compendiumWindow

-- g_client.setInputLockWidget prende o input num widget modal. Este fork nao tem
-- g_client, mas tem grabKeyboard/ungrabKeyboard -- mesma aproximacao adotada em
-- mods/game_dailyreward/dailyreward.lua e mods/game_helper/helper.lua. O
-- fallback por g_ui.resetKeyboardReceiver importa: se o widget for destruido
-- antes de soltar, o ungrab falha e o teclado ficaria preso num ponteiro morto.
-- Local de proposito: sombreia o nome so dentro deste arquivo, sem criar um
-- global que possa colidir com outro modulo.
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

-- Chamada pelo @onEscape e pelo botao Close do compendium.otui via
-- modules.game_compendium.hide(). Guarda de nil para o caso de o init ter
-- falhado e a janela nunca ter sido criada.
function hide()
  if not compendiumWindow then return end
  compendiumWindow:hide()
  g_client.setInputLockWidget(nil)
end

function show()
  if not compendiumWindow then return end
  compendiumWindow:show(true)
  compendiumWindow:focus()
  g_client.setInputLockWidget(compendiumWindow)
end

function toggle()
  if not compendiumWindow then return end
  if compendiumWindow:isVisible() then hide() else show() end
end

compendiumButton = nil

function init()
  -- Blindagem: se displayUI estourar (estilo/imagem ausente no fork), o erro
  -- fica registrado no log em vez de abortar o carregamento do client.
  local ok, err = pcall(function()
    compendiumWindow = g_ui.displayUI('compendium')
    hide()
    -- Botao no menu (client_topmenu do fork; mesmo padrao do game_helper).
    if modules.client_topmenu then
      compendiumButton = modules.client_topmenu.addRightGameToggleButton(
        'compendiumButton', tr('Compendium'), '/images/topbuttons/motd', toggle)
    end
  end)
  if not ok then
    if g_logger and g_logger.error then
      g_logger.error('[game_compendium] init falhou: ' .. tostring(err))
    end
  end
end

function terminate()
  pcall(function() g_client.setInputLockWidget(nil) end)
  pcall(function() if compendiumButton then compendiumButton:destroy() compendiumButton = nil end end)
  if compendiumWindow then
    compendiumWindow:destroy()
    compendiumWindow = nil
  end
end
