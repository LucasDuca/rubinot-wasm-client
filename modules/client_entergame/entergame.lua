EnterGame = { }

-- private variables
local loadBox
local enterGame
local enterGameButton
local clientBox
local protocolLogin
local server = nil
local versionsFound = false

local customServerSelectorPanel
local serverSelectorPanel
local serverSelector
local clientVersionSelector
local serverHostTextEdit
local rememberPasswordBox
local exitProxyBox
local useEmacBox
local protos = {"740", "760", "772", "792", "800", "810", "854", "860", "870", "910", "961", "1000", "1077", "1090", "1096", "1098", "1099", "1100", "1200", "1220"}

local checkedByUpdater = {}
local waitingForHttpResults = 0
local captchaPollEvent = nil

-- Contas salvas DESTE navegador, para o menu do botao ao lado do campo Account.
--
-- Antes a lista vinha de uma tabela global `Accounts` assada no init.lua de cada
-- build. Isso tinha dois problemas: era a MESMA lista para todo visitante (as
-- contas do dono apareciam no menu de qualquer um) e, pior, ficava em texto puro
-- dentro do otclient.data publico -- da para extrair com um Range de poucos bytes,
-- sem baixar o pacote e sem credencial nenhuma. Nenhum login de site conserta
-- isso, porque o .data precisa ficar publico e cacheavel.
--
-- Agora cada pessoa constroi a propria lista: marcar "remember" no login guarda
-- a conta aqui, no g_settings, que vive no write dir persistido em IndexedDB
-- (IDBFS) -- isolado por origem e por perfil de navegador. Nada disso sobe para
-- o servidor nem entra no pacote.
local SAVED_ACCOUNTS_KEY = 'saved-accounts'
local MAX_SAVED_ACCOUNTS = 12

-- Cada entrada e um blob unico com conta e senha juntas, para elas nunca saírem
-- de sincronia (duas listas paralelas indexadas dariam par trocado se uma fosse
-- gravada e a outra nao). g_crypt e ofuscacao, nao criptografia -- protege de
-- leitura casual do config.otml, nao de quem tem acesso a maquina.
local function loadSavedAccounts()
  local out = {}
  local raw = g_settings.getList(SAVED_ACCOUNTS_KEY)
  if type(raw) ~= 'table' then return out end
  for _, item in ipairs(raw) do
    local ok, plain = pcall(function() return g_crypt.decrypt(item) end)
    if ok and type(plain) == 'string' and #plain > 0 then
      local name, password = plain:match('^([^\n]*)\n?(.*)$')
      if name and #name > 0 then
        table.insert(out, { name = name, password = password or '' })
      end
    end
  end
  return out
end

local function storeSavedAccounts(list)
  local enc = {}
  for i, item in ipairs(list) do
    if i > MAX_SAVED_ACCOUNTS then break end
    table.insert(enc, g_crypt.encrypt(item.name .. '\n' .. (item.password or '')))
  end
  g_settings.setList(SAVED_ACCOUNTS_KEY, enc)
  g_settings.save()
end

-- Mais recente primeiro, sem repetir. A senha so entra se o usuario pediu para
-- lembrar -- e por isso que quem chama e o ramo do checkbox marcado.
local function rememberAccount(name, password)
  if type(name) ~= 'string' or #name == 0 then return end
  local kept = { { name = name, password = password or '' } }
  for _, other in ipairs(loadSavedAccounts()) do
    if other.name ~= name and #kept < MAX_SAVED_ACCOUNTS then
      table.insert(kept, other)
    end
  end
  storeSavedAccounts(kept)
end

local function forgetAccount(name)
  local kept = {}
  for _, other in ipairs(loadSavedAccounts()) do
    if other.name ~= name then table.insert(kept, other) end
  end
  storeSavedAccounts(kept)
end

-- private functions
local function onProtocolError(protocol, message, errorCode)
  if errorCode then
    return EnterGame.onError(message)
  end
  return EnterGame.onLoginError(message)
end

local function onSessionKey(protocol, sessionKey)
  G.sessionKey = sessionKey
end

local function onCharacterList(protocol, characters, account, otui)
  if rememberPasswordBox:isChecked() then
    local account = g_crypt.encrypt(G.account)
    local password = g_crypt.encrypt(G.password)

    g_settings.set('account', account)
    g_settings.set('password', password)

    -- Marcar "remember" tambem alimenta o menu do botao ao lado do campo
    -- Account: e assim que a lista de cada pessoa e construida, ja que ela
    -- deixou de vir assada no pacote.
    rememberAccount(G.account, G.password)
  else
    EnterGame.clearAccountFields()
  end

  for _, characterInfo in pairs(characters) do
    if characterInfo.previewState and characterInfo.previewState ~= PreviewState.Default then
      characterInfo.worldName = characterInfo.worldName .. ', Preview'
    end
  end

  if loadBox then
    loadBox:destroy()
    loadBox = nil
  end
    
  CharacterList.create(characters, account, otui)
  CharacterList.show()

  g_settings.save()
end

local function onUpdateNeeded(protocol, signature)
  return EnterGame.onError(tr('Your client needs updating, try redownloading it.'))
end

local function onProxyList(protocol, proxies)
  for _, proxy in ipairs(proxies) do
    g_proxy.addProxy(proxy["host"], proxy["port"], proxy["priority"])
  end
end

local function parseFeatures(features)
  for feature_id, value in pairs(features) do
      -- O servidor de login do RubinOT manda GameBotProtection (99) ligada. Com
      -- ela o Game::checkBotProtection cancela TODA chamada de acao que venha do
      -- Lua fora de um evento de input -- ou seja, todo attack/move/use do bot.
      -- Era isso que deixava cavebot e DucaBot sem atacar e sem catar loot
      -- (793 "caught a lua call to a bot protected game function" num log so).
      -- Este client e do proprio usuario e roda o bot dele; a trava nao se aplica.
      if tonumber(feature_id) == GameBotProtection then
        g_game.disableFeature(feature_id)
      elseif value == "1" or value == "true" or value == true then
        g_game.enableFeature(feature_id)
      else
        g_game.disableFeature(feature_id)
      end
  end
end

local function validateThings(things)
  local incorrectThings = ""
  local missingFiles = false
  local versionForMissingFiles = 0
  if things ~= nil then
    local thingsNode = {}
    for thingtype, thingdata in pairs(things) do
      thingsNode[thingtype] = thingdata[1]
      if not g_resources.fileExists("/things/" .. thingdata[1]) then
        incorrectThings = incorrectThings .. "Missing file: " .. thingdata[1] .. "\n"
        missingFiles = true
        versionForMissingFiles = thingdata[1]:split("/")[1]
      else
        local localChecksum = g_resources.fileChecksum("/things/" .. thingdata[1]):lower()
        if localChecksum ~= thingdata[2]:lower() and #thingdata[2] > 1 then
          if g_resources.isLoadedFromArchive() then -- ignore checksum if it's test/debug version
            incorrectThings = incorrectThings .. "Invalid checksum of file: " .. thingdata[1] .. " (is " .. localChecksum .. ", should be " .. thingdata[2]:lower() .. ")\n"
          end
        end
      end
    end
    g_settings.setNode("things", thingsNode)
  else
    g_settings.setNode("things", {})
  end
  if missingFiles then
    incorrectThings = incorrectThings .. "\nYou should open data/things and create directory " .. versionForMissingFiles .. 
    ".\nIn this directory (data/things/" .. versionForMissingFiles .. ") you should put missing\nfiles (Tibia.dat and Tibia.spr/Tibia.cwm) " ..
    "from correct Tibia version."
  end
  return incorrectThings
end

local function onTibia12HTTPResult(session, playdata)
  local characters = {}
  local worlds = {}
  local account = {
    status = 0,
    subStatus = 0,
    premDays = 0
  }
  if session["status"] ~= "active" then
    account.status = 1
  end
  if session["ispremium"] then
    account.subStatus = 1 -- premium
  end
  if session["premiumuntil"] > g_clock.seconds() then
    account.subStatus = math.floor((session["premiumuntil"] - g_clock.seconds()) / 86400)
  end
    
  local things = {
    data = {G.clientVersion .. "/Tibia.dat", ""},
    sprites = {G.clientVersion .. "/Tibia.cwm", ""},
  }

  local incorrectThings = validateThings(things)
  if #incorrectThings > 0 then
    things = {
      data = {G.clientVersion .. "/Tibia.dat", ""},
      sprites = {G.clientVersion .. "/Tibia.spr", ""},
    }  
    incorrectThings = validateThings(things)
  end
  
  if #incorrectThings > 0 then
    g_logger.error(incorrectThings)
    if Updater and not checkedByUpdater[G.clientVersion] then
      checkedByUpdater[G.clientVersion] = true
      return Updater.check({
        version = G.clientVersion,
        host = G.host
      })
    else
      return EnterGame.onError(incorrectThings)
    end
  end
  
  onSessionKey(nil, session["sessionkey"])
  
  for _, world in pairs(playdata["worlds"]) do
    worlds[world.id] = {
      name = world.name,
      port = world.externalportunprotected or world.externalportprotected or world.externalport,
      address = world.externaladdressunprotected or world.externaladdressprotected or world.externaladdress
    }
  end
  
  for _, character in pairs(playdata["characters"]) do
    local world = worlds[character.worldid]
    if world then
      table.insert(characters, {
        name = character.name,
        worldName = world.name,
        worldIp = world.address,
        worldPort = world.port
      })
    end
  end
  
  -- proxies
  if g_proxy then
    g_proxy.clear()
    if playdata["proxies"] then
      for i, proxy in ipairs(playdata["proxies"]) do
        g_proxy.addProxy(proxy["host"], tonumber(proxy["port"]), tonumber(proxy["priority"]))
      end
    end
  end
  
  g_game.setCustomProtocolVersion(0)
  g_game.chooseRsa(G.host)
  g_game.setClientVersion(G.clientVersion)
  g_game.setProtocolVersion(g_game.getClientProtocolVersion(G.clientVersion))
  g_game.setCustomOs(-1) -- disable
  if not g_game.getFeature(GameExtendedOpcode) then
    g_game.setCustomOs(5) -- set os to windows if opcodes are disabled
  end
  
  onCharacterList(nil, characters, account, nil)  
end

local function onHTTPResult(data, err)
  if waitingForHttpResults == 0 then
    return
  end
  
  waitingForHttpResults = waitingForHttpResults - 1
  if err and waitingForHttpResults > 0 then
    return -- ignore, wait for other requests
  end

  if err then
    return EnterGame.onError(err)
  end
  waitingForHttpResults = 0 
  if data['error'] and data['error']:len() > 0 then
    return EnterGame.onLoginError(data['error'])
  elseif data['errorMessage'] and data['errorMessage']:len() > 0 then
    return EnterGame.onLoginError(data['errorMessage'])
  end
  
  if type(data["session"]) == "table" and type(data["playdata"]) == "table" then
    return onTibia12HTTPResult(data["session"], data["playdata"])
  end  
  
  local characters = data["characters"]
  local account = data["account"]
  local session = data["session"]
 
  local version = data["version"]
  local things = data["things"]
  local customProtocol = data["customProtocol"]

  local features = data["features"]
  local settings = data["settings"]
  local rsa = data["rsa"]
  local proxies = data["proxies"]

  local incorrectThings = validateThings(things)
  if #incorrectThings > 0 then
    g_logger.info(incorrectThings)
    return EnterGame.onError(incorrectThings)
  end
  
  -- custom protocol
  g_game.setCustomProtocolVersion(0)
  if customProtocol ~= nil then
    customProtocol = tonumber(customProtocol)
    if customProtocol ~= nil and customProtocol > 0 then
      g_game.setCustomProtocolVersion(customProtocol)
    end
  end
  
  -- force player settings
  if settings ~= nil then
    for option, value in pairs(settings) do
      modules.client_options.setOption(option, value, true)
    end
  end
    
  -- version
  G.clientVersion = version
  g_game.setClientVersion(version)
  g_game.setProtocolVersion(g_game.getClientProtocolVersion(version))  
  g_game.setCustomOs(-1) -- disable
  
  if rsa ~= nil then
    g_game.setRsa(rsa)
  end

  if features ~= nil then
    parseFeatures(features)
  end

  if session ~= nil and session:len() > 0 then
    onSessionKey(nil, session)
  end
  
  -- proxies
  if g_proxy then
    g_proxy.clear()
    if proxies then
      for i, proxy in ipairs(proxies) do
        g_proxy.addProxy(proxy["host"], tonumber(proxy["port"]), tonumber(proxy["priority"]))
      end
    end
  end
  
  onCharacterList(nil, characters, account, nil)  
end


-- public functions
function EnterGame.init()
  if USE_NEW_ENERGAME then return end
  enterGame = g_ui.displayUI('entergame')
  
  serverSelectorPanel = enterGame:getChildById('serverSelectorPanel')
  customServerSelectorPanel = enterGame:getChildById('customServerSelectorPanel')
  
  serverSelector = serverSelectorPanel:getChildById('serverSelector')
  rememberPasswordBox = enterGame:getChildById('rememberPasswordBox')
  exitProxyBox = enterGame:getChildById('exitProxyBox')
  useEmacBox = enterGame:getChildById('useEmacBox')
  serverHostTextEdit = customServerSelectorPanel:getChildById('serverHostTextEdit')
  clientVersionSelector = customServerSelectorPanel:getChildById('clientVersionSelector')
  
  if Servers ~= nil then 
    for name,server in pairs(Servers) do
      serverSelector:addOption(name)
    end
  end
  if serverSelector:getOptionsCount() == 0 or ALLOW_CUSTOM_SERVERS then
    serverSelector:addOption(tr("Another"))    
  end  
  for i,proto in pairs(protos) do
    clientVersionSelector:addOption(proto)
  end

  if serverSelector:getOptionsCount() == 1 then
    enterGame:setHeight(enterGame:getHeight() - serverSelectorPanel:getHeight())
    serverSelectorPanel:setOn(false)
  end
  
  local account = g_crypt.decrypt(g_settings.get('account'))
  local password = g_crypt.decrypt(g_settings.get('password'))
  local server = g_settings.get('server')
  local host = g_settings.get('host')
  local clientVersion = g_settings.get('client-version')

  if serverSelector:isOption(server) then
    serverSelector:setCurrentOption(server, false)
    if Servers == nil or Servers[server] == nil then
      serverHostTextEdit:setText(host)
    end
    clientVersionSelector:setOption(clientVersion)
  else
    server = ""
    host = ""
    -- DucaOT: pre-fill the form with our server defaults the first time
    -- the user opens the client (no saved settings yet).
    if not host or host == "" then
      serverHostTextEdit:setText("ducaot.com.br:7171")
    end
    clientVersionSelector:setOption("860")
  end
  
  -- AUTOLOGIN vindo da tela de status do proxy. O shell.html troca o token de
  -- uso unico pela credencial e grava aqui; lemos e APAGAMOS na hora, para a
  -- senha nao ficar em disco/MEMFS mais que o necessario. Se o arquivo nao
  -- existir (o caso normal), nada muda.
  if g_resources.fileExists('/autologin.json') then
    local ok, txt = pcall(function() return g_resources.readFileContents('/autologin.json') end)
    pcall(function() g_resources.deleteFile('/autologin.json') end)
    if ok and txt and #txt > 0 then
      local conta = txt:match('"conta"%s*:%s*"(.-)"')
      local senha = txt:match('"senha"%s*:%s*"(.-)"')
      if conta and #conta > 0 then
        account = conta
        password = senha or ''
        print('[autologin] formulario preenchido com a conta ' .. conta)
      end
    end
  end

  enterGame:getChildById('accountPasswordTextEdit'):setText(password)
  enterGame:getChildById('accountNameTextEdit'):setText(account)
  rememberPasswordBox:setChecked(#account > 0)

  -- Saida por proxy: nasce MARCADA (getBoolean com default true ja grava a
  -- chave na primeira vez) e depois manda a escolha salva. A mesma chave e
  -- lida do lado C++ em Connection::connect para montar a URL do WebSocket,
  -- entao nao ha um segundo default que possa divergir daqui.
  if exitProxyBox then
    exitProxyBox:setChecked(g_settings.getBoolean('exit-proxy', true))
  end
  if useEmacBox then
    useEmacBox:setChecked(g_settings.getBoolean('use-emac', true))
  end


  g_keyboard.bindKeyDown('Ctrl+G', EnterGame.openWindow)

  if g_game.isOnline() then
    return EnterGame.hide()
  end

  scheduleEvent(function()
    EnterGame.show()
  end, 100)
end

function EnterGame.terminate()
  if not enterGame then return end
  g_keyboard.unbindKeyDown('Ctrl+G')
  
  enterGame:destroy()
  if loadBox then
    loadBox:destroy()
    loadBox = nil
  end
  if protocolLogin then
    protocolLogin:cancelLogin()
    protocolLogin = nil
  end
  EnterGame = nil
end

function EnterGame.show()
  if not enterGame then return end
  enterGame:show()
  enterGame:raise()
  enterGame:focus()
  enterGame:getChildById('accountNameTextEdit'):focus()
end

function EnterGame.hide()
  if not enterGame then return end
  enterGame:hide()
end

-- Re-login COMPLETO com as credenciais lembradas (decriptadas de settings, como
-- o EnterGame.init faz na abertura). Serve para recuperar do 0x28
-- (onGameLoginToken): a lista de personagem reusa a session key velha e o
-- servidor responde 0x28 de novo, entao so o login inteiro faz a validacao
-- reCAPTCHA do RubinOT voltar (o POST devolve a URL recaptcha/standalone e o
-- handleErrorWithUrl abre o popup). Devolve true se tinha credencial para tentar.
function EnterGame.reloginRemembered()
  if not enterGame then return false end
  -- 1) Pega a credencial ANTES de deslogar (settings encriptado, como o init faz;
  --    fallback pros campos). g_crypt.decrypt(nil) estoura, entao protejo com ''.
  local account, password = '', ''
  pcall(function() account = g_crypt.decrypt(g_settings.get('account') or '') or '' end)
  pcall(function() password = g_crypt.decrypt(g_settings.get('password') or '') or '' end)
  if #account == 0 then
    account = enterGame:getChildById('accountNameTextEdit'):getText() or ''
    password = enterGame:getChildById('accountPasswordTextEdit'):getText() or ''
  end
  if #account == 0 then
    pcall(function() g_logger.error('[RELOGIN] SEM credencial salva/campo -- caindo no dialogo manual') end)
    return false
  end
  -- 2) Desloga (fecha o ws). No WASM o fechamento e assincrono, entao NAO chamo
  --    doLogin aqui: ele veria isOnline()=true e abortaria com "Cannot login
  --    while already in game" (foi o bug medido: ws fechou, tela preta, e o
  --    relogin nunca aconteceu). Defiro o doLogin e so disparo quando REALMENTE
  --    offline (poll com teto), pra o POST sair e a URL do reCAPTCHA voltar.
  pcall(function() g_logger.error('[RELOGIN] credencial ok ('..#account..' chars); deslogando e agendando doLogin') end)
  if g_game.isOnline() then pcall(function() g_game.forceLogout() end) end
  local tentativas = 0
  local function tentar()
    if not enterGame then return end
    tentativas = tentativas + 1
    if g_game.isOnline() then
      if g_game.forceLogout then pcall(function() g_game.forceLogout() end) end
      if tentativas < 40 then scheduleEvent(tentar, 150) end
      return
    end
    pcall(function() g_logger.error('[RELOGIN] offline apos '..tentativas..' tick(s) -- chamando doLogin') end)
    pcall(function() EnterGame.doLogin(account, password) end)
  end
  scheduleEvent(tentar, 200)
  return true
end

function EnterGame.openWindow()
  if g_game.isOnline() then
    CharacterList.show()
  elseif not g_game.isLogging() and not CharacterList.isVisible() then
    EnterGame.show()
  end
end

function EnterGame.clearAccountFields()
  enterGame:getChildById('accountNameTextEdit'):clearText()
  enterGame:getChildById('accountPasswordTextEdit'):clearText()
  enterGame:getChildById('accountTokenTextEdit'):clearText()
  enterGame:getChildById('accountNameTextEdit'):focus()
  g_settings.remove('account')
  g_settings.remove('password')
end

-- Menu do botao ao lado do campo Account. A lista e a DESTE navegador (ver
-- loadSavedAccounts la em cima): entra quem foi salvo com "remember" marcado.
-- Isto so PREENCHE os campos -- digitar outra conta na mao continua normal.
local function menuPositionOf(button)
  local pos = button:getPosition()
  pos.y = pos.y + button:getHeight()
  return pos
end

function EnterGame.showAccountList()
  local field = enterGame:getChildById('accountNameTextEdit')
  local passwordField = enterGame:getChildById('accountPasswordTextEdit')
  local button = enterGame:getChildById('accountNamePickButton')
  local accounts = loadSavedAccounts()
  local menu = g_ui.createWidget('PopupMenu')

  if #accounts > 0 then
    for _, entry in ipairs(accounts) do
      menu:addOption(entry.name, function()
        field:setText(entry.name)
        -- A senha e sempre reescrita, mesmo vazia: sem isto, trocar de conta
        -- deixaria no campo a senha da conta anterior.
        passwordField:setText(entry.password or '')
        if rememberPasswordBox then
          rememberPasswordBox:setChecked(true)
        end
        field:focus()
      end)
    end
    menu:addSeparator()
    menu:addOption(tr('Clear'), function()
      field:clearText()
      field:focus()
    end)
    menu:addOption(tr('Forget an account') .. '...', function()
      local sub = g_ui.createWidget('PopupMenu')
      for _, entry in ipairs(accounts) do
        sub:addOption(entry.name, function() forgetAccount(entry.name) end)
      end
      sub:display(menuPositionOf(button))
    end)
  else
    menu:addOption(tr('No saved accounts'), function() end)
  end

  menu:display(menuPositionOf(button))
end

-- Grava a escolha do checkbox de proxy assim que o usuario clica, e nao so no
-- login: se ele marcar/desmarcar e fechar a aba, a escolha tem que sobreviver.
-- O g_settings vive no write dir, persistido em IndexedDB (IDBFS) no build WASM.
function EnterGame.onExitProxyChange(widget)
  g_settings.set('exit-proxy', widget:isChecked())
  g_settings.save()
end

function EnterGame.onUseEmacChange(widget)
  g_settings.set('use-emac', widget:isChecked())
  g_settings.save()
end

function EnterGame.onServerChange()
  server = serverSelector:getText()
  if server == tr("Another") then
    if not customServerSelectorPanel:isOn() then
      serverHostTextEdit:setText("")
      customServerSelectorPanel:setOn(true)  
      enterGame:setHeight(enterGame:getHeight() + customServerSelectorPanel:getHeight())
    end
  elseif customServerSelectorPanel:isOn() then
    enterGame:setHeight(enterGame:getHeight() - customServerSelectorPanel:getHeight())
    customServerSelectorPanel:setOn(false)
  end
  if Servers and Servers[server] ~= nil then
    if type(Servers[server]) == "table" then
      serverHostTextEdit:setText(Servers[server][1])
    else
      serverHostTextEdit:setText(Servers[server])
    end
  end
end

function EnterGame.doLogin(account, password, token, host)
  EnterGame.stopCaptchaPoll()
  if g_game.isOnline() then
    local errorBox = displayErrorBox(tr('Login Error'), tr('Cannot login while already in game.'))
    connect(errorBox, { onOk = EnterGame.show })
    return
  end
  
  G.account = account or enterGame:getChildById('accountNameTextEdit'):getText()
  G.password = password or enterGame:getChildById('accountPasswordTextEdit'):getText()
  G.authenticatorToken = token or enterGame:getChildById('accountTokenTextEdit'):getText()
  G.stayLogged = true
  G.server = serverSelector:getText():trim()
  G.host = host or serverHostTextEdit:getText()
  -- A named server's Servers[] entry is the source of truth for its host /
  -- login URL. The host text field can hold a stale default (e.g. a classic
  -- "ip:port" leftover), which would wrongly route an HTTP-login server (like
  -- RubinOT/Cellenium) through the classic ProtocolLogin path.
  if not host and Servers and G.server and Servers[G.server] then
    G.host = Servers[G.server]
  end
  G.clientVersion = tonumber(clientVersionSelector:getText())
 
  if not rememberPasswordBox:isChecked() then
    g_settings.set('account', G.account)
    g_settings.set('password', G.password)  
  end
  g_settings.set('host', G.host)
  g_settings.set('server', G.server)
  g_settings.set('client-version', G.clientVersion)
  -- Reafirma a escolha do proxy antes de conectar: o Connection::connect (C++)
  -- le esta MESMA chave para montar a query da URL do WebSocket, e o login
  -- pode acontecer por Enter/atalho sem o onCheckChange ter rodado nesta sessao.
  if exitProxyBox then
    g_settings.set('exit-proxy', exitProxyBox:isChecked())
  end
  if useEmacBox then
    g_settings.set('use-emac', useEmacBox:isChecked())
  end
  g_settings.save()

  local server_params = G.host:split(":")
  if G.host:lower():find("http") ~= nil then
    if #server_params >= 4 then
      G.host = server_params[1] .. ":" .. server_params[2] .. ":" .. server_params[3] 
      G.clientVersion = tonumber(server_params[4])
    elseif #server_params >= 3 then
      if tostring(tonumber(server_params[3])) == server_params[3] then
        G.host = server_params[1] .. ":" .. server_params[2] 
        G.clientVersion = tonumber(server_params[3])
      end
    end
    return EnterGame.doLoginHttp()      
  end
  
  local server_ip = server_params[1]
  local server_port = 7171
  if #server_params >= 2 then
    server_port = tonumber(server_params[2])
  end
  if #server_params >= 3 then
    G.clientVersion = tonumber(server_params[3])
  end
  if type(server_ip) ~= 'string' or server_ip:len() <= 3 or not server_port or not G.clientVersion then
    return EnterGame.onError("Invalid server, it should be in format IP:PORT or it should be http url to login script")  
  end
  
  local things = {
    data = {G.clientVersion .. "/Tibia.dat", ""},
    sprites = {G.clientVersion .. "/Tibia.cwm", ""},
  }
  
  local incorrectThings = validateThings(things)
  if #incorrectThings > 0 then
    things = {
      data = {G.clientVersion .. "/Tibia.dat", ""},
      sprites = {G.clientVersion .. "/Tibia.spr", ""},
    }  
    incorrectThings = validateThings(things)
  end
  if #incorrectThings > 0 then
    g_logger.error(incorrectThings)
    if Updater and not checkedByUpdater[G.clientVersion] then
      checkedByUpdater[G.clientVersion] = true
      return Updater.check({
        version = G.clientVersion,
        host = G.host
      })
    else
      return EnterGame.onError(incorrectThings)
    end
  end

  protocolLogin = ProtocolLogin.create()
  protocolLogin.onLoginError = onProtocolError
  protocolLogin.onSessionKey = onSessionKey
  protocolLogin.onCharacterList = onCharacterList
  protocolLogin.onUpdateNeeded = onUpdateNeeded
  protocolLogin.onProxyList = onProxyList

  EnterGame.hide()
  loadBox = displayCancelBox(tr('Please wait'), tr('Connecting to login server...'))
  connect(loadBox, { onCancel = function(msgbox)
                                  loadBox = nil
                                  protocolLogin:cancelLogin()
                                  EnterGame.show()
                                end })

  if G.clientVersion == 1000 then -- some people don't understand that tibia 10 uses 1100 protocol
    G.clientVersion = 1100
  end
  -- if you have custom rsa or protocol edit it here
  g_game.setClientVersion(G.clientVersion)
  g_game.setProtocolVersion(g_game.getClientProtocolVersion(G.clientVersion))
  g_game.setCustomProtocolVersion(0)
  g_game.setCustomOs(-1) -- disable
  g_game.chooseRsa(G.host)
  if #server_params <= 3 and not g_game.getFeature(GameExtendedOpcode) then
    g_game.setCustomOs(2) -- set os to windows if opcodes are disabled
  end

  -- extra features from init.lua
  for i = 4, #server_params do
    g_game.enableFeature(tonumber(server_params[i]))
  end
  
  -- proxies
  if g_proxy then
    g_proxy.clear()
  end
  
  if modules.game_things.isLoaded() then
    g_logger.info("Connecting to: " .. server_ip .. ":" .. server_port)
    protocolLogin:login(server_ip, server_port, G.account, G.password, G.authenticatorToken, G.stayLogged)
  else
    loadBox:destroy()
    loadBox = nil
    EnterGame.show()
  end
end

function EnterGame.doLoginHttp()
  if G.host == nil or G.host:len() < 10 then
    return EnterGame.onError("Invalid server url: " .. G.host)    
  end

  loadBox = displayCancelBox(tr('Please wait'), tr('Connecting to login server...'))
  connect(loadBox, { onCancel = function(msgbox)
                                  loadBox = nil
                                  EnterGame.show()
                                end })                                
                              
  local data = {
    type = "login",
    account = G.account,
    accountname = G.account,
    email = G.account,
    password = G.password,
    accountpassword = G.password,
    token = G.authenticatorToken,
    version = APP_VERSION,
    -- UUID novo a cada login. G.UUID e persistido em 'report-uuid' (client.lua:37)
    -- e o startup() so roda uma vez, entao dois logins na mesma aba mandariam o
    -- mesmo identificador para o login server. Aqui gera um por tentativa.
    uid = g_crypt.genUUID(),
    stayloggedin = true
  }
  
  -- Sinaliza ao proxy LOCAL se o login tambem deve sair pelo proxy de saida.
  -- Sem isto o login sai pelo IP desta maquina mesmo com o checkbox marcado --
  -- e como o IP do login era o mesmo para TODAS as portas, um bloqueio dele
  -- ("IP address blocked for 30 minutes") derrubava todos os personagens juntos.
  --
  -- Por que query string e nao cabecalho nem campo no corpo:
  --   corpo     -> o proxy repassa o JSON VERBATIM ao servidor de login, entao
  --                um campo nosso viraria anomalia no log deles;
  --   cabecalho -> HTTP.postJSON nao aceita cabecalho, e no build WASM eles sao
  --                literais dentro de um EM_ASM (framework/http/http.cpp);
  --   query     -> e a convencao que a conexao de JOGO ja usa (Connection::connect
  --                monta ?proxy=1&char=&world= em connection.cpp).
  -- Le do g_settings e nao do checkbox: e a MESMA chave que o C++ le para a
  -- conexao de jogo, e doLogin acabou de regrava-la ali em cima. Fonte unica,
  -- sem um segundo default que possa divergir da UI.
  -- Manda sempre 1 OU 0, nunca omite: para o proxy, campo ausente significa
  -- "client antigo", que e diferente de "o usuario desmarcou".
  local function withProxyFlag(url)
    -- So na rota do nosso proxy local. A tabela Servers pode apontar para o
    -- login server de terceiros, e a query vazaria para la.
    if not url:find("__login__", 1, true) then return url end
    local on = g_settings.getBoolean('exit-proxy', true)
    return url .. (url:find("?", 1, true) and "&" or "?") .. "proxy=" .. (on and "1" or "0")
  end

  local server = serverSelector:getText()
  if Servers and Servers[server] ~= nil then
    if type(Servers[server]) == "table" then
      local urls = Servers[server]
      waitingForHttpResults = #urls
      for _, url in ipairs(urls) do
        HTTP.postJSON(withProxyFlag(url), data, onHTTPResult)
      end
    else
      waitingForHttpResults = 1
      HTTP.postJSON(withProxyFlag(G.host), data, onHTTPResult)
    end
  end
  EnterGame.hide()
end

function EnterGame.onError(err)
  if loadBox then
    loadBox:destroy()
    loadBox = nil
  end
  local errorBox = displayErrorBox(tr('Login Error'), err)
  errorBox.onOk = EnterGame.show
end

-- Alguns erros de login nao sao erro de verdade: o servidor manda uma URL para
-- o jogador completar uma validacao no navegador (ex.: o reCAPTCHA do RubinOT,
-- .../webservices/recaptcha/standalone?account=NNN).
--
-- A validacao abre SOZINHA, sem dialogo: como o login parte de um clique do
-- jogador, o navegador ainda considera "gesto do usuario" por alguns segundos e
-- deixa o window.open passar. Embutir num iframe nao e possivel -- a pagina
-- manda X-Frame-Options: DENY.
--
-- So quando o popup e mesmo bloqueado a gente cai no dialogo, que ai serve para
-- dar o clique que o navegador exige.
function EnterGame.extractUrl(text)
  if type(text) ~= 'string' then return nil end
  local url = text:match('(https?://[%w%-%._~:/%?#%[%]@!%$&\'%(%)%*%+,;=%%]+)')
  -- A classe aceita '.' ',' ';' ')' etc, entao a pontuacao que FECHA a frase
  -- entra na captura: "...visite https://rubinot.com/." vira uma URL terminada
  -- em ponto. Hoje e quase inofensivo (o navegador normaliza "/." para "/"),
  -- mas numa URL com query o ponto entraria no VALOR -- "account=123." corrompe
  -- o parametro em silencio.
  if url then url = url:gsub('[%.,;:%)%]!%?]+$', '') end
  return url
end

function EnterGame.stopCaptchaPoll()
  if captchaPollEvent then
    removeEvent(captchaPollEvent)
    captchaPollEvent = nil
  end
end

function EnterGame.startCaptchaPoll()
  EnterGame.stopCaptchaPoll()
  local attempts = 0
  local MAX = 36

  local function poll()
    attempts = attempts + 1
    if attempts > MAX then
      pcall(function() g_logger.error('[CAPTCHA-POLL] timeout apos 3 min') end)
      EnterGame.stopCaptchaPoll()
      if loadBox then loadBox:destroy(); loadBox = nil end
      EnterGame.show()
      return
    end
    if g_game.isOnline() or g_game.isLogging() then
      pcall(function() g_logger.error('[CAPTCHA-POLL] ja online/logando, parando poll') end)
      EnterGame.stopCaptchaPoll()
      return
    end

    pcall(function() g_logger.error('[CAPTCHA-POLL] #' .. attempts .. '/' .. MAX) end)

    local data = { type = "check_captcha", account = G.account, accountname = G.account }
    local url = G.host or ''
    if url:find('__login__', 1, true) then
      local on = g_settings.getBoolean('exit-proxy', true)
      url = url .. (url:find('?', 1, true) and '&' or '?') .. 'proxy=' .. (on and '1' or '0')
    end

    HTTP.postJSON(url, data, function(result, err)
      if not captchaPollEvent then return end
      if err then
        captchaPollEvent = scheduleEvent(poll, 5000)
        return
      end
      if result and result['message'] == 'failed' then
        captchaPollEvent = scheduleEvent(poll, 5000)
        return
      end
      pcall(function() g_logger.error('[CAPTCHA-POLL] resolvido! re-login automatico') end)
      EnterGame.stopCaptchaPoll()
      if loadBox then loadBox:destroy(); loadBox = nil end
      EnterGame.doLogin(G.account, G.password, G.authenticatorToken)
    end)
  end

  captchaPollEvent = scheduleEvent(poll, 3000)
end

function EnterGame.handleErrorWithUrl(err)
  local url = EnterGame.extractUrl(err)
  if not url then return false end

  -- SO E VALIDACAO O QUE APONTA PARA A ROTA DE VALIDACAO.
  --
  -- Antes, qualquer erro de login que trouxesse uma URL -- qualquer uma -- era
  -- tratado como captcha: a mensagem REAL do servidor era descartada e trocada
  -- pela nossa frase inventada. O efeito pratico e que o jogador (e nos) ficava
  -- cego para o que o RubinOT tinha dito de fato.
  --
  -- E dava para saber que nao era captcha so pela forma da mensagem: no
  -- protocolo deles captcha e errorCode 10 e o errorMessage e a URL CRUA, sem
  -- prosa. Uma frase terminando em link e outra coisa -- aviso de update,
  -- bloqueio de IP, manutencao. Essas tem de chegar inteiras.
  if not (url:find('recaptcha') or url:find('session%-login') or url:find('standalone')) then
    return false
  end

  local opened = false
  pcall(function() opened = g_platform.openUrl(url, true) end)   -- true = janela, nao aba

  EnterGame.startCaptchaPoll()

  local function showWaiting()
    loadBox = displayCancelBox(tr('Captcha'), tr('Complete the captcha in the opened window.') .. '\n' .. tr('Checking automatically every 5 seconds...'))
    connect(loadBox, { onCancel = function()
      loadBox:destroy()
      loadBox = nil
      EnterGame.stopCaptchaPoll()
      EnterGame.show()
    end })
  end

  if opened then
    showWaiting()
    return true
  end

  local msg = err .. '\n\n' ..
              tr('The server requires a validation in the browser') .. ':\n\n' .. url ..
              '\n\n' .. tr('Your browser blocked the window. Allow pop-ups for this page to skip this dialog.')
  local box = displayErrorBox(tr('Login Error'), msg)
  box.onOk = function()
    pcall(function() g_platform.openUrl(url, true) end)
    showWaiting()
  end
  return true
end

function EnterGame.onLoginError(err)
  -- Registrar SEMPRE o texto cru, antes de qualquer tratamento. Sem isto, um
  -- erro que a gente reescreve some do log tambem, e o diagnostico depende de o
  -- jogador ter lido a caixa e reproduzido de cabeca.
  pcall(function() g_logger.error('[LOGIN] erro do servidor: ' .. tostring(err)) end)
  if loadBox then
    loadBox:destroy()
    loadBox = nil
  end
  if EnterGame.handleErrorWithUrl(err) then return end
  local errorBox = displayErrorBox(tr('Login Error'), err)
  errorBox.onOk = EnterGame.show
  if err:lower():find("invalid") or err:lower():find("not correct") or err:lower():find("or password") then
    EnterGame.clearAccountFields()
  end
end
