-- Exportar / importar TODAS as configuracoes do vBot 4.8 como ARQUIVO.
-- Este e um client web: nao existe "salvar em C:\pasta". Exportar dispara o
-- download do navegador; importar abre o seletor de arquivo dele.
--
-- O que entra no arquivo: tudo que estiver em /bot/<config>, recursivamente --
-- os scripts (.lua/.otui), storage/profile_N.json (macros ligados, listas,
-- todo o estado do UI), cavebot_configs (waypoints), targetbot_configs e
-- vBot_configs/profile_N/{HealBot,AttackBot,Supplies}.json.
-- O que NAO entra: as opcoes do CLIENT (qual config esta ativo, qual profile,
-- layout de janela, hotkeys) -- essas vivem em g_settings, nao em /bot/.
setDefaultTab("Tools")

local botModule = modules.game_bot
local cfgName = (configDir:gsub("^/bot/", ""))

UI.Separator()
UI.Label("Configuracoes (arquivo):")

UI.Button("Exportar tudo", function()
  -- Nome previsivel e SEM Date.now() no lado C++: a data vem daqui pronta.
  local fileName = cfgName:gsub("%s+", "_") .. "-" .. os.date("%Y-%m-%d_%H-%M") .. ".otbot"
  -- O storage do bot vive em memoria enquanto ele roda. Sem este save o arquivo
  -- sairia com o profile_N.json da ultima gravacao, nao com o estado atual.
  saveConfig()
  -- Idem para HealBot/AttackBot/Supplies: eles gravam a cada mudanca de UI, mas
  -- forcar aqui garante que o .otbot bate com o que esta na tela.
  if type(vBotConfigSave) == "function" then
    vBotConfigSave("heal")
    vBotConfigSave("atk")
    vBotConfigSave("supply")
  end
  local ok, res = botModule.exportConfigToFile(cfgName, fileName)
  if ok then
    info("Config exportada: " .. fileName .. " (" .. math.floor(res / 1024) .. " KB)")
  else
    warn("Falha ao exportar: " .. tostring(res))
  end
end)

UI.Button("Importar de arquivo", function()
  if not g_platform.browserPickFile then
    return warn("Build sem seletor de arquivo (so no client web)")
  end
  if not g_platform.browserPickFile(".otbot,.zip") then
    return warn("O navegador bloqueou o seletor. Clique no botao de novo.")
  end
  info("Escolha o arquivo .otbot na janela do navegador...")

  -- Polling curto: nenhuma funcao C exportada, nenhum callback atravessando a
  -- fronteira JS -> wasm. O estado fica no lado JS e e lido a cada 250ms.
  local waited = 0
  local function poll()
    local state = g_platform.browserPickFileState()
    if state == 1 then -- ainda esperando o usuario / a leitura
      waited = waited + 250
      if waited > 120000 then
        return warn("Tempo esgotado esperando o arquivo.")
      end
      return schedule(250, poll)
    end
    if state ~= 2 then
      return warn("Nenhum arquivo foi lido.")
    end

    local archive = g_platform.browserTakePickedFile()
    -- Valida ANTES de perguntar qualquer coisa: arquivo invalido nem chega a
    -- mostrar o dialogo, e a config atual continua intacta.
    local files, err = botModule.validateConfigArchive(archive)
    if not files then
      return warn("Arquivo invalido: " .. tostring(err))
    end
    local n = 0
    for _ in pairs(files) do
      n = n + 1
    end

    UI.ConfirmationWindow("Importar configuracoes",
      "Substituir TODAS as configuracoes de " .. cfgName .. " pelos " .. n ..
      " arquivos do .otbot?\nO que estiver salvo agora sera perdido.", function()
        local ok, err2 = botModule.importConfigFromArchive(cfgName, archive)
        if not ok then
          return warn("Falha ao importar: " .. tostring(err2))
        end
        -- reload() = refresh() do bot.lua: destroi este executor e recarrega a
        -- config do disco. NADA pode rodar depois desta linha.
        reload()
      end)
  end
  schedule(250, poll)
end)

UI.Separator()
