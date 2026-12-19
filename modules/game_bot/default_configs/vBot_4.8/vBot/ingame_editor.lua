setDefaultTab("Tools")
-- ---------------------------------------------------------------------------
-- Ingame script editor -- VARIOS scripts, COMPARTILHADOS entre portas e chars.
--
-- O texto mora no PROXY, em C:/dev/global-scripts, um arquivo .lua por script.
-- O proxy e UM processo servindo 8778/8779/8780, entao o acervo ja e o mesmo
-- para todos. (O storage local nao serve: e IDBFS, isolado por origem, e cada
-- porta e uma origem diferente.)
--
-- POR QUE AS LINHAS SAO CRIADAS DE FORMA SINCRONA, A PARTIR DE UM CACHE
--
-- A primeira versao criava as linhas dentro do callback do proxy. Nao desenha,
-- e as sondas mostraram exatamente por que: a linha nasce com h=20, vis=true,
-- filha do painel certo -- e LARGURA NEGATIVA. Medindo o painel, ele proprio
-- responde getWidth() = -9. Os ~40 widgets que ja estao la foram dimensionados
-- na passada de layout do carregamento; quem chega depois nao entra nela.
-- PAINEL:updateLayout() nao resolve, e setWidth() no filho tambem nao (o
-- layout do painel manda mais).
--
-- Entao nada aqui e criado fora do fluxo sincrono. A lista de NOMES fica em
-- storage.gsCache, as linhas sao montadas com ela durante o carregamento -- na
-- mesma passada dos outros widgets -- e o proxy e consultado depois so para
-- ATUALIZAR o cache. Se a lista mudou, um reload() unico reconstroi o painel
-- ja com os nomes novos. Converge em uma recarga e nunca fica em laco, porque
-- na segunda passada o cache ja bate.
--
-- storage e por porta, mas isso aqui e so cache de NOMES: o conteudo dos
-- scripts continua unico, no proxy. Cache defasado se corrige sozinho.
--
-- TRANSPORTE: g_http.post e so ele. No WASM get/download/ws tem o corpo dentro
-- de "#ifndef __EMSCRIPTEN__" e caem num io_service que ninguem bombeia. O post
-- tem caminho proprio com fetch() via EM_ASM (framework/http/http.cpp:134).
-- O proxy responde SEMPRE 200 com erro no corpo: no WASM um 400 chegaria aqui
-- como SUCESSO.
-- ---------------------------------------------------------------------------

local ROTA = "/__globalscripts__/"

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

UI.Label("Ingame script editor (compartilhado):")

UI.Button("+ novo script", function()
  UI.SinglelineEditorWindow("", {
      title = "Nome do script",
      description = "Sem barras. Ex: auto_loot"
    }, function(nome)
    if type(nome) ~= "string" or nome:len() == 0 then return end
    pedir("salvar", { nome = nome, codigo = "-- " .. nome .. "\n" }, function(_, err)
      if err then return warn("[scripts] nao criou '" .. nome .. "': " .. err) end
      info("[scripts] criado: " .. nome)
      reload()
    end)
  end)
end)

-- ------------------------------------------------------------------ SINCRONO
-- As linhas, montadas do cache. Tudo aqui roda durante o carregamento.
local cache = storage.gsCache
if type(cache) ~= "table" then cache = {} end

-- Quais scripts estao LIGADOS. Fica no storage LOCAL de proposito: o TEXTO do
-- script e compartilhado (mora no proxy), mas "este personagem roda este
-- script" e decisao por char -- voce quer um script no knight e nao no druid.
-- Ausente = ligado, para nao mudar o comportamento de quem ja tem scripts.
local ativos = storage.gsAtivos
if type(ativos) ~= "table" then ativos = {} end
storage.gsAtivos = ativos

if #cache == 0 then
  UI.Label("(lista vazia -- se voce tem scripts, recarregue)")
end

for _, nome in ipairs(cache) do
  local linha = UI.createWidget('ScriptRowPanel')
  linha:setHeight(20)
  local ligado = ativos[nome] ~= false
  linha.nome:setText(nome)
  linha.nome:setOn(ligado)

  -- Clicar liga/desliga. Precisa de reload(): script ja executado nao tem como
  -- ser "des-executado" -- as macros e widgets que ele criou ja existem. O
  -- reload reconstroi o config, e na passada seguinte ele simplesmente nao roda.
  linha.nome.onClick = function()
    ativos[nome] = not ligado
    storage.gsAtivos = ativos
    reload()
  end

  linha.editar.onClick = function()
    pedir("carregar", { nome = nome }, function(r, e)
      if e then return warn("[scripts] nao carregou '" .. nome .. "': " .. e) end
      UI.MultilineEditorWindow(r.codigo or "", {
          title = nome,
          description = "Vale em todos os personagens e portas"
        }, function(texto)
        pedir("salvar", { nome = nome, codigo = texto }, function(_, e2)
          if e2 then return warn("[scripts] nao salvou '" .. nome .. "': " .. e2) end
          info("[scripts] salvo: " .. nome)
          reload()
        end)
      end)
    end)
  end

  linha.remover.onClick = function()
    UI.ConfirmationWindow("Remover script", "Remover '" .. nome .. "'?", function()
      pedir("apagar", { nome = nome }, function(_, e)
        if e then return warn("[scripts] nao removeu '" .. nome .. "': " .. e) end
        info("[scripts] removido: " .. nome)
        reload()
      end)
    end)
  end

  -- Executa SO SE LIGADO. Isso NAO cria widget, entao pode ser assincrono.
  if ligado then
  pedir("carregar", { nome = nome }, function(r, e)
    if e then return warn("[scripts] nao executou '" .. nome .. "': " .. e) end
    local codigo = r.codigo or ""
    if codigo:len() < 3 then return end
    local ok2, resultado = pcall(function() assert(load(codigo, nome))() end)
    if not ok2 then
      warn("[scripts] erro em '" .. nome .. "':\n" .. tostring(resultado))
    end
  end)
  end   -- fecha o "if ligado then"
end     -- fecha o "for _, nome in ipairs(cache)"

UI.Separator()

-- ----------------------------------------------------------------- ASSINCRONO
-- So atualiza o cache. Nenhum widget e criado aqui -- e essa a regra que
-- mantem o painel inteiro funcionando.
pedir("listar", {}, function(res, err)
  if err then return warn("[scripts] nao listou o acervo: " .. err) end

  local novos = {}
  for _, s in ipairs(res.scripts or {}) do table.insert(novos, s.nome) end

  local mudou = (#novos ~= #cache)
  if not mudou then
    for i = 1, #novos do
      if novos[i] ~= cache[i] then mudou = true break end
    end
  end

  storage.gsCache = novos
  if mudou then
    info("[scripts] lista mudou (" .. #novos .. ") -- recarregando o painel")
    reload()
  end
end)

-- MIGRACAO do editor antigo: se ainda houver texto no storage local, ele
-- continua rodando e aparece um botao para mover a mao. Nao migro sozinho
-- porque cada porta tem um storage diferente e eu jogaria tres textos
-- diferentes por cima uns dos outros no mesmo acervo.
if type(storage.ingame_hotkeys) == "string" and storage.ingame_hotkeys:len() > 3 then
  UI.Label("! script antigo local ainda ativo")
  UI.Button("ver script antigo (mover p/ acervo)", function()
    UI.MultilineEditorWindow(storage.ingame_hotkeys, {
        title = "Script antigo (so nesta porta)",
        description = "Copie o texto, crie um script novo acima e cole la. Depois apague daqui."
      }, function(texto)
      storage.ingame_hotkeys = texto
      reload()
    end)
  end)
  local okAntigo, resultado = pcall(function()
    assert(load(storage.ingame_hotkeys, "ingame_editor_antigo"))()
  end)
  if not okAntigo then
    warn("[scripts] erro no script antigo:\n" .. tostring(resultado))
  end
end
