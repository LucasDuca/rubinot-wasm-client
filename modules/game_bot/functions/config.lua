--[[
Config - create, load and save config file (.json / .cfg)
Used by cavebot and other things
]]--

local context = G.botContext
context.Config = {}
local Config = context.Config

Config.exist = function(dir)
  return g_resources.directoryExists(context.configDir .. "/" .. dir)
end

Config.create = function(dir)
  g_resources.makeDir(context.configDir .. "/" .. dir)
  return Config.exist(dir)
end

Config.list = function(dir)
  if not Config.exist(dir) then
    if not Config.create(dir) then
      return contex.error("Can't create config dir: " .. context.configDir .. "/" .. dir)
    end
  end
  local list = g_resources.listDirectoryFiles(context.configDir .. "/" .. dir)
  local correctList = {}
  for k,v in ipairs(list) do -- filter files
    local nv = v:gsub(".json", ""):gsub(".cfg", "") 
    if nv ~= v then
      table.insert(correctList, nv)
    end
  end
  return correctList
end

-- load config from string insteaf of file
Config.parse = function(data)
  local status, result = pcall(function()
    if data:len() < 2 then return {} end
    return json.decode(data)
  end)
  if status and type(result) == 'table' then 
    return result
  end
  local status, result = pcall(function()
    return table.decodeStringPairList(data)
  end)  
  if status and type(result) == 'table' then 
    return result
  end
  return context.error("Invalid config format")
end

Config.load = function(dir, name)
  local file = context.configDir .. "/" .. dir .. "/" .. name .. ".json"  
  if g_resources.fileExists(file) then -- load json
      local status, result = pcall(function()
        local data = g_resources.readFileContents(file)
        if data:len() < 2 then return {} end
        return json.decode(data)
      end)
      if not status then
        context.error("Invalid json config (" .. name .. "): " .. result)
        return {}
      end
      return result
  end 
  file = context.configDir .. "/" .. dir .. "/" .. name .. ".cfg"
  if g_resources.fileExists(file) then -- load cfg
    local status, result = pcall(function()
      return table.decodeStringPairList(g_resources.readFileContents(file))
    end)
    if not status then
      context.error("Invalid cfg config (" .. name .. "): " .. result)
      return {}
    end
    return result
  end   
  return context.error("Config " .. file .. " doesn't exist")
end

Config.loadRaw = function(dir, name)
  local file = context.configDir .. "/" .. dir .. "/" .. name .. ".json"
  if g_resources.fileExists(file) then -- load json
    return g_resources.readFileContents(file)
  end 
  file = context.configDir .. "/" .. dir .. "/" .. name .. ".cfg"
  if g_resources.fileExists(file) then -- load cfg
    return g_resources.readFileContents(file)
  end   
  return context.error("Config " .. file .. " doesn't exist")
end

Config.save = function(dir, name, value, forcedExtension)
  if not Config.exist(dir) then
    if not Config.create(dir) then
      return contex.error("Can't create config dir: " .. context.configDir .. "/" .. dir)
    end
  end
  if type(value) ~= 'table' then
    return context.error("Invalid config value type: " .. type(value) .. ", should be table")  
  end
  local file = context.configDir .. "/" .. dir .. "/" .. name
  local texto, ext
  if (table.isStringPairList(value) and forcedExtension ~= "json") or forcedExtension == "cfg" then -- cfg
    texto, ext = table.encodeStringPairList(value), ".cfg"
  else
    texto, ext = json.encode(value, 2), ".json"
  end
  g_resources.writeFileContents(file .. ext, texto)

  -- GANCHO DE COMPARTILHAMENTO. Este e o ponto UNICO por onde passa toda
  -- gravacao de config de cavebot e targetbot, entao e aqui que o envio ao
  -- acervo do proxy tem de ficar -- em vez de um botao que o jogador precisa
  -- lembrar de apertar em cada porta.
  --
  -- O gancho e opcional e envolvido em pcall de proposito: se o vBot/configs_share
  -- nao estiver carregado, ou o proxy estiver fora, salvar config LOCAL continua
  -- funcionando exatamente como antes. Compartilhar e um extra, nunca um
  -- requisito para o bot operar.
  --
  -- O GANCHO MORA NO CONTEXTO DO BOT, NAO NO _G -- e era ai que ele se perdia.
  -- Este arquivo e carregado por dofiles("functions") (executor.lua), e dofiles
  -- e um global do C++ que roda o script no ambiente global do cliente. Ja o
  -- configs_share.lua e carregado com load(texto, arq, nil, context), entao o
  -- "ConfigsShare = ConfigsShare or {}" dele grava em context.ConfigsShare.
  -- Resultado: um "ConfigsShare" solto AQUI procura em _G e acha nil para
  -- sempre. Medido em producao: 131 POST /__botconfigs__/listar (o lado que
  -- roda dentro do context, e funciona) contra ZERO POST /__botconfigs__/salvar
  -- em todo o historico de log, inclusive rotacionado. Nunca enviou nada.
  --
  -- Por isso a busca e em context primeiro. O _G fica como segunda opcao para o
  -- caso de alguem passar a definir o gancho fora do sandbox.
  local share = context.ConfigsShare or ConfigsShare
  if share and share.aoSalvar then
    pcall(function() share.aoSalvar(dir, name, texto) end)
  end
  return true
end

Config.remove = function(dir, name)
  local file = context.configDir .. "/" .. dir .. "/" .. name .. ".json"
  local ret = false
  if g_resources.fileExists(file) then
    g_resources.deleteFile(file)    
    ret = true
  end 
  file = context.configDir .. "/" .. dir .. "/" .. name .. ".cfg"
  if g_resources.fileExists(file) then
    g_resources.deleteFile(file)    
    ret = true
  end     
  return ret
end

-- setup is used for BotConfig widget
-- not done yet
Config.setup = function(dir, widget, configExtension, callback)  
  if type(dir) ~= 'string' or dir:len() == 0 then
    return context.error("Invalid config dir")
  end
  if not Config.exist(dir) and not Config.create(dir) then
    return context.error("Can't create config dir: " .. dir)
  end
  if type(context.storage._configs) ~= "table" then
    context.storage._configs = {}
  end
  if type(context.storage._configs[dir]) ~= "table" then
    context.storage._configs[dir] = {
      enabled = false,
      selected = ""
    }
  else
    widget.switch:setOn(context.storage._configs[dir].enabled)
  end
  
  local isRefreshing = false
  local refresh = function()
    isRefreshing = true
    local configs = Config.list(dir)
    local configIndex = 1
    widget.list:clear()
    for v,k in ipairs(configs) do 
      widget.list:addOption(k)
      if k == context.storage._configs[dir].selected then
        configIndex = v
      end
    end
    local data = nil
    if #configs > 0 then
      widget.list:setCurrentIndex(configIndex)
      context.storage._configs[dir].selected = widget.list:getCurrentOption().text
      data = Config.load(dir, configs[configIndex])
    else
      context.storage._configs[dir].selected = nil
    end
    context.storage._configs[dir].enabled = widget.switch:isOn()
    isRefreshing = false    
    callback(context.storage._configs[dir].selected, widget.switch:isOn(), data)
  end
  
  widget.list.onOptionChange = function(widget)
    if not isRefreshing then
      context.storage._configs[dir].selected = widget:getCurrentOption().text
      refresh()
    end
  end
  
  widget.switch.onClick = function()
    widget.switch:setOn(not widget.switch:isOn())
    refresh()
  end
  
  widget.add.onClick = function()
    context.UI.SinglelineEditorWindow("config_name", {title="Enter config name"}, function(name)
      name = name:gsub("%s+", "_")
      if name:len() == 0 or name:len() >= 30 or name:find("/") or name:find("\\") then
        return context.error("Invalid config name")
      end
      local file = context.configDir .. "/" .. dir .. "/" .. name .. "." .. configExtension
      if g_resources.fileExists(file) then
        return context.error("Config " .. name .. " already exist")
      end
      if configExtension == "json" then
        g_resources.writeFileContents(file, json.encode({}))
      else
        g_resources.writeFileContents(file, "")      
      end
      context.storage._configs[dir].selected = name
      widget.switch:setOn(false)
      refresh()
    end)
  end
  
  widget.edit.onClick = function()
    local name = context.storage._configs[dir].selected
    if not name then return end
    context.UI.MultilineEditorWindow(Config.loadRaw(dir, name), {title="Config editor - " .. name .. " in " .. dir}, function(newValue)
        local data = Config.parse(newValue)
        Config.save(dir, name, data, configExtension)
        refresh()
      end)
  end
  
  -- RENOMEAR. Nao existia: o "Edit" abre o CONTEUDO e o "Remove" apaga, entao
  -- trocar o nome de uma cave exigia criar outra e copiar tudo na mao.
  --
  -- O ponteiro tem de ir junto. storage._configs[dir].selected guarda o nome do
  -- config ativo; renomear so o arquivo deixaria o bot apontando para um nome
  -- que nao existe mais. Isso ja mordeu nesta sessao, num rename feito fora do
  -- client.
  widget.rename.onClick = function()
    local name = context.storage._configs[dir].selected
    if not name then return end
    context.UI.SinglelineEditorWindow(name, {title = "Novo nome para '" .. name .. "'"}, function(novo)
      novo = novo:gsub("%s+", "_")
      if novo:len() == 0 or novo:len() >= 30 or novo:find("/") or novo:find("\\") then
        return context.error("Nome invalido")
      end
      if novo == name then return end

      local destino = context.configDir .. "/" .. dir .. "/" .. novo .. "." .. configExtension
      if g_resources.fileExists(destino) then
        return context.error("Ja existe um config chamado " .. novo)
      end

      -- Le o CRU e grava no destino ANTES de apagar a origem: se a escrita
      -- falhar, o config antigo continua inteiro.
      local conteudo = Config.loadRaw(dir, name)
      if type(conteudo) ~= "string" then
        return context.error("Nao consegui ler o config " .. name)
      end
      if not g_resources.writeFileContents(destino, conteudo) then
        return context.error("Nao consegui gravar " .. destino)
      end

      Config.remove(dir, name)
      context.storage._configs[dir].selected = novo   -- o ponteiro, junto
      refresh()
      context.info("Config renomeado: " .. name .. " -> " .. novo)
    end)
  end

  widget.remove.onClick = function()
    local name = context.storage._configs[dir].selected
    if not name then return end
    context.UI.ConfirmationWindow("Config removal", "Do you want to remove config " .. name .. " from " .. dir .. "?", function()
      Config.remove(dir, name)
      widget.switch:setOn(false)
      refresh()
    end)
  end
  
  refresh()

  return {
    isOn = function()
      return widget.switch:isOn()
    end,
    isOff = function()
      return not widget.switch:isOn()    
    end,
    setOn = function(val)
      if val == false then
        if widget.switch:isOn() then
          widget.switch:onClick()
        end
        return
      end
      if not widget.switch:isOn() then
        widget.switch:onClick()
      end
    end,
    setOff = function(val)
      if val == false then
        if not widget.switch:isOn() then
          widget.switch:onClick()
        end
        return
      end
      if widget.switch:isOn() then
        widget.switch:onClick()
      end
    end,
    save = function(data)
      Config.save(dir, context.storage._configs[dir].selected, data, configExtension)
    end,
    refresh = refresh,
    reload = refresh,
    getActiveConfigName = function()
      return context.storage._configs[dir].selected      
    end    
  }
end