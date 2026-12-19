-- PERFIL POR PERSONAGEM
--
-- Os ARQUIVOS de script (cave, target, global scripts) sao compartilhados por
-- todos -- disso cuida o configs_share. O que este modulo guarda e o ESTADO:
-- qual cave estava selecionado, qual target, quais scripts globais ligados, e
-- os ajustes das abas (HP, extras, etc).
--
-- E por PERSONAGEM, nao por porta. O storage do bot vive no IDBFS, que o
-- navegador isola POR ORIGEM -- e cada porta e uma origem. Entao, sem isto, o
-- mesmo char aberto na 8779 nao enxergava o que ficou configurado na 8778. O
-- perfil fica no proxy (C:/dev/bot-perfis/<nome>.json), que e unico para todas
-- as portas, e a chave e o nome do personagem.
--
-- Gravacao: por comparacao periodica, nao por gancho em cada botao. Um gancho
-- por controle exigiria mexer em toda aba do vBot e ainda assim deixaria de
-- fora o que fosse adicionado depois. Aqui um macro tira uma "foto" do estado
-- a cada 2 s e so envia quando ela muda -- pega qualquer alteracao, inclusive
-- as feitas por script.

local ROTA = "/__perfil__/"

-- Chaves que compoem o perfil. Sao as que definem "o que estava valendo":
-- selecao de cave/target vem de storage._configs, o resto e estado de aba.
local CHAVES = {
  "gsAtivos",       -- scripts globais ligados/desligados (editor compartilhado)
  "caveBot", "bestHeal", "bestHit", "extras", "foodItems", "moneyItems",
  "autoEquip", "cavebotSell", "autoTradeMessage", "ingame_hotkeys",
}

local DIRS = { "cavebot_configs", "targetbot_configs" }

local function pedir(acao, corpo, cb)
  corpo = corpo or {}
  corpo.acao = acao          -- Http::post recusa corpo vazio (http.cpp:127)
  local ok, err = pcall(function()
    HTTP.postJSON(ROTA .. acao, corpo, function(res, e)
      if e then return cb(nil, tostring(e)) end
      if type(res) ~= "table" then return cb(nil, "resposta invalida do proxy") end
      if res.erro then return cb(nil, tostring(res.erro)) end
      cb(res, nil)
    end)
  end)
  if not ok then cb(nil, "postJSON falhou: " .. tostring(err)) end
end

local function nomeDoPersonagem()
  local p = g_game.getLocalPlayer()
  if not p then return nil end
  local n = p:getName()
  if type(n) ~= "string" or n:len() == 0 then return nil end
  return n
end

-- Foto do estado atual. Ordenada e estavel para poder comparar por texto.
local function foto()
  local d = { configs = {}, estado = {} }
  local cfgs = storage._configs
  if type(cfgs) == "table" then
    for _, dir in ipairs(DIRS) do
      local c = cfgs[dir]
      if type(c) == "table" then
        d.configs[dir] = { selected = c.selected or "", enabled = c.enabled and true or false }
      end
    end
  end
  for _, k in ipairs(CHAVES) do
    if storage[k] ~= nil then d.estado[k] = storage[k] end
  end
  -- Campos planos para a pagina /bot mostrar sem precisar entender o formato
  -- interno do vBot.
  local cave = d.configs["cavebot_configs"]   or {}
  local alvo = d.configs["targetbot_configs"] or {}
  d.cave   = cave.selected or ""
  d.target = alvo.selected or ""
  d.scriptsAtivos = type(storage.gsAtivos) == "table" and storage.gsAtivos or {}
  return d
end

-- Aplica o perfil vindo do proxy por cima do storage local.
local function aplicar(d)
  if type(d) ~= "table" then return end
  if type(d.configs) == "table" then
    if type(storage._configs) ~= "table" then storage._configs = {} end
    for _, dir in ipairs(DIRS) do
      local c = d.configs[dir]
      if type(c) == "table" then
        if type(storage._configs[dir]) ~= "table" then storage._configs[dir] = {} end
        storage._configs[dir].selected = c.selected or ""
        storage._configs[dir].enabled  = c.enabled and true or false
      end
    end
  end
  if type(d.estado) == "table" then
    for _, k in ipairs(CHAVES) do
      if d.estado[k] ~= nil then storage[k] = d.estado[k] end
    end
  end
end

local ultimaFoto = nil
local carregado  = false

-- ------------------------------------------------------------------ CARREGAR
-- Uma vez, assim que o personagem existir. O nome so fica disponivel depois do
-- login, por isso a checagem dentro do macro em vez de na carga do modulo.
local function carregar()
  local nome = nomeDoPersonagem()
  if not nome then return end
  carregado = true                       -- marca antes: evita repetir se falhar
  pedir("carregar", { personagem = nome }, function(res, err)
    if err then
      warn("[perfil] nao carregou (" .. err .. ") -- seguindo com o estado local")
      ultimaFoto = json.encode(foto())
      return
    end
    if res.novo then
      info("[perfil] " .. nome .. ": primeiro login, gravando o estado atual")
    else
      aplicar(res.dados)
      info("[perfil] " .. nome .. ": estado restaurado")
    end
    ultimaFoto = json.encode(foto())
  end)
end

-- -------------------------------------------------------------------- GRAVAR
local enviando = false
local function gravar()
  if enviando then return end
  local nome = nomeDoPersonagem()
  if not nome then return end
  local atual = json.encode(foto())
  if atual == ultimaFoto then return end  -- nada mudou
  enviando = true
  pedir("salvar", { personagem = nome, dados = foto() }, function(res, err)
    enviando = false
    if err then
      warn("[perfil] nao gravou: " .. err)
      return
    end
    ultimaFoto = atual
  end)
end

-- SEM NOME de proposito. Em functions/main.lua, macro com nome vira botao na
-- interface e so liga se storage._macros[nome] == true -- ou seja, nasce
-- DESLIGADO esperando o usuario clicar. Macro sem nome recebe
-- "enabled = true" direto. Isto aqui e sincronia de fundo, nao um recurso que
-- se liga e desliga, entao tem de rodar sempre. Foi por isso que na primeira
-- versao a pasta de perfis ficou vazia: o macro existia e nunca executou.
macro(2000, function()
  if not g_game.isOnline() then return end
  if not carregado then return carregar() end
  gravar()
end)
