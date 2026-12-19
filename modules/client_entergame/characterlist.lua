CharacterList = { }

-- private variables
local charactersWindow
local loadBox
local characterList
local errorBox
local waitingWindow
local autoReconnectButton
local updateWaitEvent
local resendWaitEvent
local loginEvent
local autoReconnectEvent
local lastLogout = 0
local lastTokenRelogin = 0
local sessionReloginPending = false

-- private functions
local function tryLogin(charInfo, tries)
  tries = tries or 1

  if tries > 50 then
    return
  end

  if g_game.isOnline() then
    if tries == 1 then
      g_game.safeLogout()
    end
    loginEvent = scheduleEvent(function() tryLogin(charInfo, tries+1) end, 100)
    return
  end

  CharacterList.hide()
  g_game.loginWorld(G.account, G.password, charInfo.worldName, charInfo.worldHost, charInfo.worldPort, charInfo.characterName, G.authenticatorToken, G.sessionKey)
  g_logger.info("Login to " .. charInfo.worldHost .. ":" .. charInfo.worldPort)
  -- [CAIXA-ORFA] sem isto, um segundo tryLogin SOBRESCREVE loadBox e a caixa
  -- anterior fica orfa: continua filha do rootWidget, desenhada por cima do
  -- jogo, e destroyLoadBox so alcanca a referencia atual -- ninguem mais
  -- consegue fecha-la. E o 'preso em Connecting to game server'.
  if loadBox then pcall(function() loadBox:destroy() end) loadBox = nil end
  loadBox = displayCancelBox(tr('Please wait'), tr('Connecting to game server...'))
  connect(loadBox, { onCancel = function()
                                  loadBox = nil
                                  -- [CAIXA-ORFA] Game::cancelLogin nao checa isOnline: manda logout e
                                  -- processDisconnect. Numa caixa que ficou para tras, o Cancel nao
                                  -- cancelava login nenhum -- DERRUBAVA o personagem que ja estava
                                  -- jogando atras dela. Era por isso que cancelar piorava.
                                  if g_game.isOnline() then
                                    pcall(function() g_logger.error('[CAIXA-ORFA] Cancel numa caixa de login ja concluida -- ignorado (antes derrubava o personagem)') end)
                                    return
                                  end
                                  g_game.cancelLogin()
                                  CharacterList.show()
                                end })

  -- save last used character
  g_settings.set('last-used-character', charInfo.characterName)
  g_settings.set('last-used-world', charInfo.worldName)
end

local function updateWait(timeStart, timeEnd)
  if waitingWindow then
    local time = g_clock.seconds()
    if time <= timeEnd then
      local percent = ((time - timeStart) / (timeEnd - timeStart)) * 100
      local timeStr = string.format("%.0f", timeEnd - time)

      local progressBar = waitingWindow:getChildById('progressBar')
      progressBar:setPercent(percent)

      local label = waitingWindow:getChildById('timeLabel')
      label:setText(tr('Trying to reconnect in %s seconds.', timeStr))

      updateWaitEvent = scheduleEvent(function() updateWait(timeStart, timeEnd) end, 1000 * progressBar:getPercentPixels() / 100 * (timeEnd - timeStart))
      return true
    end
  end

  if updateWaitEvent then
    updateWaitEvent:cancel()
    updateWaitEvent = nil
  end
end

local function resendWait()
  if waitingWindow then
    waitingWindow:destroy()
    waitingWindow = nil

    if updateWaitEvent then
      updateWaitEvent:cancel()
      updateWaitEvent = nil
    end

    if charactersWindow then
      local selected = characterList:getFocusedChild()
      if selected then
        local charInfo = { worldHost = selected.worldHost,
                           worldPort = selected.worldPort,
                           worldName = selected.worldName,
                           characterName = selected.characterName }
        tryLogin(charInfo)
      end
    end
  end
end

local function onLoginWait(message, time)
  CharacterList.destroyLoadBox()

  waitingWindow = g_ui.displayUI('waitinglist')

  local label = waitingWindow:getChildById('infoLabel')
  label:setText(message)

  updateWaitEvent = scheduleEvent(function() updateWait(g_clock.seconds(), g_clock.seconds() + time) end, 0)
  resendWaitEvent = scheduleEvent(resendWait, time * 1000)
end

function onGameLoginError(message)
  CharacterList.destroyLoadBox()

  -- Mesma ideia do EnterGame.handleErrorWithUrl: quando o "erro" e na verdade
  -- uma validacao a fazer no navegador (reCAPTCHA), abre a URL no clique do Ok
  -- em vez de so mostrar o texto. E nao reconecta sozinho, senao o jogador
  -- perde a janela antes de completar a validacao.
  -- MESMA REGRA DA TELA DE LOGIN: so e validacao o que aponta para a ROTA de
  -- validacao.
  --
  -- Esta e a SEGUNDA copia do tratamento (a outra esta em entergame.lua) e
  -- ficou de fora quando corrigi a primeira -- por isso o popup do rubinot.com
  -- voltava exatamente aqui, ao escolher o personagem. Um erro comum que traga
  -- link (bloqueio de IP, aviso de update) tem de chegar INTEIRO ao jogador, em
  -- vez de virar "o servidor exige validacao no navegador".
  -- Registrar o texto cru ANTES de qualquer tratamento: sem isto um erro que a
  -- gente reescreve some do log tambem.
  pcall(function() g_logger.error('[LOGIN] erro do servidor (personagem): ' .. tostring(message)) end)
  local url = EnterGame and EnterGame.extractUrl and EnterGame.extractUrl(message)
  if url and not (url:find('recaptcha') or url:find('session%-login') or url:find('standalone')) then
    url = nil
  end
  if url then
    local opened = false
    pcall(function() opened = g_platform.openUrl(url, true) end)
    if EnterGame and EnterGame.startCaptchaPoll then
      pcall(function() EnterGame.startCaptchaPoll() end)
    end
    local function showWaiting()
      CharacterList.destroyLoadBox()
      errorBox = displayCancelBox(tr('Captcha'), tr('Complete the captcha in the opened window.') .. '\n' .. tr('Checking automatically every 5 seconds...'))
      connect(errorBox, { onCancel = function()
        errorBox = nil
        if EnterGame and EnterGame.stopCaptchaPoll then
          pcall(function() EnterGame.stopCaptchaPoll() end)
        end
        CharacterList.showAgain()
      end })
    end
    if opened then
      showWaiting()
      return
    end
    errorBox = displayErrorBox(tr("Login Error"),
      message .. '\n\n' ..
      tr('The server requires a validation in the browser') .. ':\n\n' .. url ..
      '\n\n' .. tr('Your browser blocked the window. Allow pop-ups for this page to skip this dialog.'))
    errorBox.onOk = function()
      errorBox = nil
      pcall(function() g_platform.openUrl(url, true) end)
      showWaiting()
    end
    return
  end

  errorBox = displayErrorBox(tr("Login Error"), message)
  errorBox.onOk = function()
    errorBox = nil
    CharacterList.showAgain()
  end
  scheduleAutoReconnect()
end

function onGameLoginToken(unknown)
  CharacterList.destroyLoadBox()
  -- 0x28: a session key em cache expirou. Antes era um beco sem saida (so o
  -- texto) e o bot ficava preso: a lista de personagem reusa a key velha e o
  -- servidor responde 0x28 de novo, entao a validacao reCAPTCHA do RubinOT so
  -- volta pelo LOGIN COMPLETO. Aqui refaço o login inteiro com as credenciais
  -- lembradas -- o POST devolve uma sessao nova (reconecta) ou a URL
  -- recaptcha/standalone, e o handleErrorWithUrl abre o popup de validacao (o
  -- que o usuario esperava). Throttle de 8s para nao entrar em loop
  -- 0x28 -> relogin -> 0x28 quando o captcha ainda nao foi resolvido.
  pcall(function() g_logger.error('[LOGIN] 0x18 GameServerLoginToken pedido -- refazendo login completo para revalidar (reCAPTCHA)') end)
  local agora = g_clock.millis()
  if EnterGame and EnterGame.reloginRemembered and (agora - lastTokenRelogin) > 8000 then
    lastTokenRelogin = agora
    local ok, tentou = pcall(function() return EnterGame.reloginRemembered() end)
    if ok and tentou then return end
  end
  errorBox = displayErrorBox(tr("Two-Factor Authentification"), 'A new authentification token is required.\nPlease login again.')
  errorBox.onOk = function()
    errorBox = nil
    EnterGame.show()
  end
end

function onGameConnectionError(message, code)
  CharacterList.destroyLoadBox()
  if (not g_game.isOnline() or code ~= 2) and not errorBox then -- code 2 is normal disconnect, end of file
    local text = translateNetworkError(code, g_game.getProtocolGame() and g_game.getProtocolGame():isConnecting(), message)
    errorBox = displayErrorBox(tr("Connection Error"), text)
    errorBox.onOk = function()
      errorBox = nil
      CharacterList.showAgain()
    end
  end
  scheduleAutoReconnect()
end

function onGameUpdateNeeded(signature)
  CharacterList.destroyLoadBox()
  errorBox = displayErrorBox(tr("Update needed"), tr('Enter with your account again to update your client.'))
  errorBox.onOk = function()
    errorBox = nil
    CharacterList.showAgain()
  end  
end

function onSessionEnd(motivo)
  if motivo == 4 then
    sessionReloginPending = true
    pcall(function() g_logger.error('[SESSAO-RELOGIN] motivo=4 recebido, agendando relogin seamless') end)
  end
end

function onGameEnd()
  if sessionReloginPending then
    scheduleEvent(function()
      if g_game.isOnline() then return end
      sessionReloginPending = false
      if EnterGame and EnterGame.reloginRemembered then
        pcall(function() g_logger.error('[SESSAO-RELOGIN] executando relogin HTTP completo') end)
        G.sessionReloginAutoEnter = true
        local ok, tentou = pcall(function() return EnterGame.reloginRemembered() end)
        if ok and tentou then return end
        G.sessionReloginAutoEnter = nil
      end
      CharacterList.showAgain()
    end, 500)
    return
  end
  scheduleAutoReconnect()
  CharacterList.showAgain()
end

function onLogout()
  lastLogout = g_clock.millis()
end

function scheduleAutoReconnect()
  if lastLogout + 2000 > g_clock.millis() then
    return
  end
  if autoReconnectEvent then
    removeEvent(autoReconnectEvent)    
  end
  autoReconnectEvent = scheduleEvent(executeAutoReconnect, 2500)
end

function executeAutoReconnect()  
  if not autoReconnectButton or not autoReconnectButton:isOn() or g_game.isOnline() then
    return
  end
  if errorBox then
    errorBox:destroy()
    errorBox = nil
  end
  CharacterList.doLogin()
end

-- public functions
function CharacterList.init()
  if USE_NEW_ENERGAME then return end
  connect(g_game, { onLoginError = onGameLoginError })
  connect(g_game, { onLoginToken = onGameLoginToken })
  connect(g_game, { onUpdateNeeded = onGameUpdateNeeded })
  connect(g_game, { onConnectionError = onGameConnectionError })
  connect(g_game, { onGameStart = CharacterList.destroyLoadBox })
  connect(g_game, { onLoginWait = onLoginWait })
  connect(g_game, { onGameEnd = onGameEnd })
  connect(g_game, { onLogout = onLogout })
  connect(g_game, { onSessionEnd = onSessionEnd })

  if G.characters then
    CharacterList.create(G.characters, G.characterAccount)
  end
end

function CharacterList.terminate()
 if USE_NEW_ENERGAME then return end
  disconnect(g_game, { onLoginError = onGameLoginError })
  disconnect(g_game, { onLoginToken = onGameLoginToken })
  disconnect(g_game, { onUpdateNeeded = onGameUpdateNeeded })
  disconnect(g_game, { onConnectionError = onGameConnectionError })
  disconnect(g_game, { onGameStart = CharacterList.destroyLoadBox })
  disconnect(g_game, { onLoginWait = onLoginWait })
  disconnect(g_game, { onGameEnd = onGameEnd })
  disconnect(g_game, { onLogout = onLogout })
  disconnect(g_game, { onSessionEnd = onSessionEnd })

  if charactersWindow then
    characterList = nil
    charactersWindow:destroy()
    charactersWindow = nil
  end

  if loadBox then
    g_game.cancelLogin()
    loadBox:destroy()
    loadBox = nil
  end

  if waitingWindow then
    waitingWindow:destroy()
    waitingWindow = nil
  end

  if updateWaitEvent then
    removeEvent(updateWaitEvent)
    updateWaitEvent = nil
  end

  if resendWaitEvent then
    removeEvent(resendWaitEvent)
    resendWaitEvent = nil
  end

  if loginEvent then
    removeEvent(loginEvent)
    loginEvent = nil
  end

  CharacterList = nil
end

function CharacterList.create(characters, account, otui)
  if not otui then otui = 'characterlist' end
  if charactersWindow then
    charactersWindow:destroy()
  end

  charactersWindow = g_ui.displayUI(otui)
  characterList = charactersWindow:getChildById('characters')
  autoReconnectButton = charactersWindow:getChildById('autoReconnect')

  -- characters
  G.characters = characters
  G.characterAccount = account

  characterList:destroyChildren()
  local accountStatusLabel = charactersWindow:getChildById('accountStatusLabel')
  local focusLabel
  for i,characterInfo in ipairs(characters) do
    local widget = g_ui.createWidget('CharacterWidget', characterList)
    for key,value in pairs(characterInfo) do
      local subWidget = widget:getChildById(key)
      if subWidget then
        if key == 'outfit' then -- it's an exception
          subWidget:setOutfit(value)
        else
          local text = value
          if subWidget.baseText and subWidget.baseTranslate then
            text = tr(subWidget.baseText, text)
          elseif subWidget.baseText then
            text = string.format(subWidget.baseText, text)
          end
          subWidget:setText(text)
        end
      end
    end

    -- these are used by login
    widget.characterName = characterInfo.name
    widget.worldName = characterInfo.worldName
    widget.worldHost = characterInfo.worldIp
    widget.worldPort = characterInfo.worldPort

    connect(widget, { onDoubleClick = function () CharacterList.doLogin() return true end } )

    if i == 1 or (g_settings.get('last-used-character') == widget.characterName and g_settings.get('last-used-world') == widget.worldName) then
      focusLabel = widget
    end
  end

  if focusLabel then
    characterList:focusChild(focusLabel, KeyboardFocusReason)
    addEvent(function() characterList:ensureChildVisible(focusLabel) end)
  end
  
  characterList.onChildFocusChange = function()
    removeEvent(autoReconnectEvent)
    autoReconnectEvent = nil
  end

  -- account
  local status = ''
  if account.status == AccountStatus.Frozen then
    status = tr(' (Frozen)')
  elseif account.status == AccountStatus.Suspended then
    status = tr(' (Suspended)')
  end

  if account.subStatus == SubscriptionStatus.Free and account.premDays < 1 then
    accountStatusLabel:setText(('%s%s'):format(tr('Free Account'), status))
  else
    if account.premDays == 0 or account.premDays == 65535 then
      accountStatusLabel:setText(('%s%s'):format(tr('Gratis Premium Account'), status))
    else
      accountStatusLabel:setText(('%s%s'):format(tr('Premium Account (%s) days left', account.premDays), status))
    end
  end

  if account.premDays > 0 and account.premDays <= 7 then
    accountStatusLabel:setOn(true)
  else
    accountStatusLabel:setOn(false)
  end
  
  autoReconnectButton.onClick = function(widget)
    local autoReconnect = not g_settings.getBoolean('autoReconnect', true)
    autoReconnectButton:setOn(autoReconnect)
    g_settings.set('autoReconnect', autoReconnect)
  end

  if G.sessionReloginAutoEnter and focusLabel then
    G.sessionReloginAutoEnter = nil
    pcall(function() g_logger.error('[SESSAO-RELOGIN] auto-enter no personagem: ' .. (focusLabel.characterName or '?')) end)
    charactersWindow:hide()
    addEvent(function() CharacterList.doLogin() end)
  end
end

function CharacterList.destroy()
  CharacterList.hide(true)

  if charactersWindow then
    characterList = nil
    charactersWindow:destroy()
    charactersWindow = nil
  end
end

function CharacterList.show()
  if loadBox or errorBox or not charactersWindow then return end
  charactersWindow:show()
  charactersWindow:raise()
  charactersWindow:focus()
  
  local autoReconnect = g_settings.getBoolean('autoReconnect', true)
  autoReconnectButton:setOn(autoReconnect)
end

function CharacterList.hide(showLogin)
  removeEvent(autoReconnectEvent)
  autoReconnectEvent = nil

  showLogin = showLogin or false
  charactersWindow:hide()

  if showLogin and EnterGame and not g_game.isOnline() then
    EnterGame.show()
  end
end

function CharacterList.showAgain()
  if characterList and characterList:hasChildren() then
    CharacterList.show()
  end
end

function CharacterList.isVisible()
  if charactersWindow and charactersWindow:isVisible() then
    return true
  end
  return false
end

function CharacterList.doLogin()
  removeEvent(autoReconnectEvent)
  autoReconnectEvent = nil

  local selected = characterList:getFocusedChild()
  if selected then
    local charInfo = { worldHost = selected.worldHost,
                       worldPort = selected.worldPort,
                       worldName = selected.worldName,
                       characterName = selected.characterName }
    charactersWindow:hide()
    if loginEvent then
      removeEvent(loginEvent)
      loginEvent = nil
    end
    tryLogin(charInfo)
  else
    displayErrorBox(tr('Error'), tr('You must select a character to login!'))
  end
end

function CharacterList.destroyLoadBox()
  if loadBox then
    loadBox:destroy()
    loadBox = nil
  end
end

function CharacterList.cancelWait()
  if waitingWindow then
    waitingWindow:destroy()
    waitingWindow = nil
  end

  if updateWaitEvent then
    removeEvent(updateWaitEvent)
    updateWaitEvent = nil
  end

  if resendWaitEvent then
    removeEvent(resendWaitEvent)
    resendWaitEvent = nil
  end

  CharacterList.destroyLoadBox()
  CharacterList.showAgain()
end
