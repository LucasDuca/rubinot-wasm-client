-- Shim de compatibilidade do game_sidebuttons.
--
-- No client oficial do RubinOT, game_sidebuttons e um HUB: cria a grade de
-- botoes laterais e faz o dispatch de cada um para modules.game_X. Este fork
-- (OTClientV8) nao tem esse hub -- ele usa client_topmenu.addRightGameToggleButton
-- (ver mods/game_helper). Portar o hub inteiro traria acoplamento com dezenas
-- de mods que ainda nao existem aqui.
--
-- Em vez disso, este modulo so oferece a API que os mods portados chamam
-- (setButtonVisible / isButtonVisible / getButtonById) por cima de um registro
-- de botoes. Cada mod cria o proprio botao via registerButton (que encaminha
-- ao client_topmenu) -- ou direto pelo client_topmenu, como o helper faz. Se o
-- botao nao existir, os metodos viram no-op seguro em vez de indexar nil e
-- derrubar o mod.

local buttons = {}  -- id -> botao do client_topmenu

function init() end

function terminate()
  for _, b in pairs(buttons) do
    pcall(function() if b and b.destroy then b:destroy() end end)
  end
  buttons = {}
end

-- Cria (ou reaproveita) um botao lateral encaminhando ao client_topmenu.
-- Retorna o widget do botao. onClick = callback(toggle) do mod.
function registerButton(id, tooltip, image, callback)
  if buttons[id] then return buttons[id] end
  if not modules.client_topmenu then return nil end
  local ok, b = pcall(function()
    return modules.client_topmenu.addRightGameToggleButton(id, tooltip or id, image, callback)
  end)
  if ok and b then
    buttons[id] = b
    return b
  end
  return nil
end

function unregisterButton(id)
  local b = buttons[id]
  if b then
    pcall(function() b:destroy() end)
    buttons[id] = nil
  end
end

function getButtonById(id)
  return buttons[id]
end

-- Os mods chamam isto para marcar o proprio botao como aberto/fechado. Sem
-- botao registrado (feature ainda sem UI), e um no-op silencioso.
function setButtonVisible(id, state)
  local b = buttons[id]
  if b and b.setChecked then
    pcall(function() b:setChecked(state and true or false) end)
  end
end

function isButtonVisible(id)
  local b = buttons[id]
  if b and b.isChecked then
    local ok, r = pcall(function() return b:isChecked() end)
    return ok and r or false
  end
  return false
end
