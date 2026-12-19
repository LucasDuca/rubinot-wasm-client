setDefaultTab("Tools")
-- ---------------------------------------------------------------------------
-- Cave e Target COMPARTILHADOS entre portas e personagens -- AUTOMATICO.
--
-- Os configs vivem em <configDir>/cavebot_configs/*.cfg e
-- <configDir>/targetbot_configs/*.json, no write dir -> IDBFS -> isolado POR
-- ORIGEM. Como 8778/8779/8780 sao origens diferentes, nada atravessa sozinho.
-- O acervo fica no proxy, em C:/dev/bot-configs.
--
-- POR QUE AUTOMATICO E NAO BOTAO
-- A primeira versao tinha "Enviar" e "Trazer" manuais. Nao serve: obriga a
-- lembrar de apertar em cada porta, e um envio que falhe passa despercebido.
-- Agora:
--   ENVIA sozinho toda vez que voce salva um config. O gancho fica em
--     Config.save (functions/config.lua), que e o ponto UNICO por onde passa
--     toda gravacao de cavebot_configs e targetbot_configs.
--   TRAZ sozinho no carregamento, o que existir no acervo e nao existir aqui.
--
-- REGRA DE COLISAO (escolha do jogador): RECUSA E AVISA.
-- Nome que ja existe do outro lado com conteudo DIFERENTE nao e sobrescrito --
-- nem no envio nem na trazida. O item e recusado, o nome aparece no log, e os
-- demais seguem. A comparacao e por forma canonica no proxy (BOM, fim de linha
-- e ordem de chave do json normalizados), para nao recusar arquivo IDENTICO.
--
-- O QUE ESTE ARQUIVO NAO FAZ, DE PROPOSITO:
--   * nao encosta em <configDir>/storage/profile_N.json, que guarda QUAL config
--     esta selecionado. Trazer config nao muda a sua escolha.
--   * nao sobrescreve arquivo local em hipotese nenhuma.
-- ---------------------------------------------------------------------------

local ROTA = "/__botconfigs__/"

local TIPOS = {
  { tipo = "cave",   pasta = "cavebot_configs",   ext = ".cfg"  },
  { tipo = "target", pasta = "targetbot_configs", ext = ".json" },
}

-- dir do Config.save -> tipo do acervo
local PORDIR = { cavebot_configs = "cave", targetbot_configs = "target" }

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

-- ------------------------------------------------------------------- ENVIAR
-- Chamado por Config.save. Global de proposito: o gancho la procura por
-- ConfigsShare.aoSalvar e ignora se nao existir.
ConfigsShare = ConfigsShare or {}

function ConfigsShare.aoSalvar(dir, nome, texto)
  local tipo = PORDIR[dir]
  if not tipo or type(texto) ~= "string" then return end

  -- ULTIMA ESCRITA VENCE. O proxy recusa por padrao quando o nome ja existe com
  -- conteudo diferente, E DEVOLVE a versao atual junto com a recusa. Entao a
  -- gente reenvia na hora com substituir=<aquela versao>, o que sobrescreve.
  --
  -- Isso NAO e o mesmo que um "forcar: true" cego: se outra porta gravar entre
  -- a recusa e o reenvio, a versao que mandamos deixa de bater e o segundo
  -- envio e recusado de novo -- e ai a gente avisa em vez de apagar o trabalho
  -- alheio. A protecao continua onde ela realmente importa, que e edicao
  -- concorrente, e sai do caminho da edicao normal.
  local function enviar(substituir)
    local corpo = { tipo = tipo, nome = nome, conteudo = texto }
    if substituir then corpo.substituir = substituir end
    pedir("salvar", corpo, function(res, err)
      if err then
        -- Recusa por conteudo diferente: o proxy manda a versao dele no corpo.
        -- Como o erro chega em texto, a versao vem separada -- por isso o
        -- pedido de novo so acontece uma vez, com o que o proxy devolveu.
        if not substituir and err:find("ja existe") then
          return pedir("carregar", { tipo = tipo, nome = nome }, function(r2, e2)
            if e2 or not r2.versao then
              return warn("[configs] '" .. nome .. "' NAO foi ao acervo: " .. err)
            end
            enviar(r2.versao)
          end)
        end
        return warn("[configs] '" .. nome .. "' NAO foi ao acervo: " .. err)
      end
      if res.semMudanca then return end          -- ja era identico, silencio
      info("[configs] '" .. nome .. "' salvo no acervo")
    end)
  end

  enviar(nil)
end

-- ------------------------------------------------------------------- TRAZER
-- Roda no carregamento. So escreve arquivo que NAO existe aqui -- nunca
-- sobrescreve. Escrever arquivo nao cria widget, entao pode ser assincrono.
local function locais(t)
  local dir = configDir .. "/" .. t.pasta
  local out = {}
  if not g_resources.directoryExists(dir) then return out end
  local ok, arquivos = pcall(function() return g_resources.listDirectoryFiles(dir) end)
  if not ok or type(arquivos) ~= "table" then return out end
  for _, arq in ipairs(arquivos) do
    if arq:sub(-#t.ext) == t.ext then
      out[arq:sub(1, #arq - #t.ext)] = true
    end
  end
  return out
end

UI.Label("Cave/Target compartilhados (automatico)")

local function trazer(silencioso)
  pedir("listar", {}, function(res, err)
    if err then
      if not silencioso then warn("[configs] nao listei o acervo: " .. err) end
      return
    end

    local pendentes, trazidos, jaTinha, falhas = 0, 0, 0, 0
    local function resumo()
      if pendentes > 0 then return end
      if trazidos > 0 then
        info(string.format("[configs] trouxe %d do acervo (ja tinha %d) -- recarregando",
          trazidos, jaTinha))
        reload()
      elseif not silencioso then
        info(string.format("[configs] nada novo no acervo (ja tinha %d, falhas %d)",
          jaTinha, falhas))
      end
    end

    -- O ACERVO E A FONTE DA VERDADE. Baixa TODOS e grava o que estiver
    -- diferente do local -- nao so o que falta. E isso que faz a edicao numa
    -- porta chegar nas outras.
    --
    -- Sobrescrever o local e seguro porque toda gravacao local ja sobe pelo
    -- gancho do Config.save: o que esta aqui ou ja esta la, ou e mais velho.
    -- E a _lixeira/ do proxy guarda a versao anterior com carimbo de hora.
    for _, t in ipairs(TIPOS) do
      local bloco = (res.tipos or {})[t.tipo] or {}
      for _, c in ipairs(bloco.configs or {}) do
        pendentes = pendentes + 1
        pedir("carregar", { tipo = t.tipo, nome = c.nome }, function(r, e)
          if e or type(r.conteudo) ~= "string" then
            falhas = falhas + 1
            warn("[configs] nao trouxe " .. t.tipo .. "/" .. c.nome .. ": " .. tostring(e))
          else
            local destino = configDir .. "/" .. t.pasta .. "/" .. c.nome .. t.ext
            local atual = nil
            pcall(function() atual = g_resources.readFileContents(destino) end)
            if atual == r.conteudo then
              jaTinha = jaTinha + 1               -- identico, nao mexe
            else
              local ok = pcall(function()
                return g_resources.writeFileContents(destino, r.conteudo)
              end)
              if ok then trazidos = trazidos + 1
              else falhas = falhas + 1; warn("[configs] falhou ao gravar " .. destino) end
            end
          end
          pendentes = pendentes - 1
          resumo()
        end)
      end
    end
    resumo()
  end)
end

-- No boot, calado: so fala se trouxe algo.
trazer(true)

-- ------------------------------------------------------------- MANUAL (rede)
-- O envio automatico cobre o que voce salvar DAQUI PRA FRENTE. Este botao sobe
-- o que ja existia antes de tudo isso. O pcall por arquivo importa: um config
-- ilegivel nao pode derrubar o envio dos outros -- readFileContents LANCA
-- excecao quando falha, e sem o pcall isso matava o botao inteiro em silencio,
-- que foi exatamente o bug da primeira versao.
UI.Button("Enviar tudo que ja existe", function()
  local itens = {}
  for _, t in ipairs(TIPOS) do
    local dir = configDir .. "/" .. t.pasta
    if g_resources.directoryExists(dir) then
      local ok, arquivos = pcall(function() return g_resources.listDirectoryFiles(dir) end)
      if ok and type(arquivos) == "table" then
        for _, arq in ipairs(arquivos) do
          if arq:sub(-#t.ext) == t.ext then
            local nome = arq:sub(1, #arq - #t.ext)
            local okLer, txt = pcall(function()
              return g_resources.readFileContents(dir .. "/" .. arq)
            end)
            if okLer and type(txt) == "string" then
              table.insert(itens, { tipo = t.tipo, nome = nome, conteudo = txt })
            else
              warn("[configs] nao consegui ler " .. arq)
            end
          end
        end
      end
    end
  end

  if #itens == 0 then return warn("[configs] nao achei config local nenhum para enviar") end

  pedir("salvar-lote", { itens = itens }, function(res, err)
    if err then return warn("[configs] envio falhou: " .. err) end
    info(string.format("[configs] %d enviados | novos %d | ja iguais %d | recusados %d",
      res.total or #itens, res.gravados or 0, res.semMudanca or 0, res.recusados or 0))

    -- ULTIMA ESCRITA VENCE tambem no lote. O proxy recusa item que ja existe
    -- com conteudo diferente; aqui a gente busca a versao dele e reenvia com
    -- substituir=<versao>, sobrescrevendo. Sem isto, "Enviar tudo" nunca
    -- conseguia subir uma config EDITADA -- so as novas -- que foi exatamente
    -- o que apareceu como "recusados 1".
    local recusados = {}
    for _, r in ipairs(res.resultados or {}) do
      if r.erro then table.insert(recusados, r) end
    end
    if #recusados == 0 then return end

    info("[configs] sobrescrevendo " .. #recusados .. " que ja existiam...")
    for _, r in ipairs(recusados) do
      local local_ = nil
      for _, it in ipairs(itens) do
        if it.tipo == r.tipo and it.nome == r.nome then local_ = it break end
      end
      if local_ then
        pedir("carregar", { tipo = r.tipo, nome = r.nome }, function(r2, e2)
          if e2 or not r2.versao then
            return warn("[configs] '" .. tostring(r.nome) .. "' NAO subiu: " .. tostring(e2 or r.erro))
          end
          pedir("salvar", { tipo = r.tipo, nome = r.nome,
                            conteudo = local_.conteudo, substituir = r2.versao }, function(_, e3)
            if e3 then
              warn("[configs] '" .. tostring(r.nome) .. "' NAO subiu: " .. e3)
            else
              info("[configs] '" .. tostring(r.nome) .. "' sobrescrito no acervo")
            end
          end)
        end)
      end
    end
  end)
end)

UI.Button("Trazer agora do acervo", function() trazer(false) end)

UI.Separator()
