-- load all otui files, order doesn't matter
local configName = modules.game_bot.contentsPanel.config:getCurrentOption().text

local configFiles = g_resources.listDirectoryFiles("/bot/" .. configName .. "/vBot", true, false)
for i, file in ipairs(configFiles) do
  local ext = file:split(".")
  if ext[#ext]:lower() == "ui" or ext[#ext]:lower() == "otui" then
    g_ui.importStyle(file)
  end
end

local function loadScript(name)
  return dofile("/vBot/" .. name .. ".lua")
end

-- here you can set manually order of scripts
-- libraries should be loaded first
local luaFiles = {
  "main",
  "items",
  "vlib",
  "new_cavebot_lib",
  "configs", -- do not change this and above
  "extras",
  "cavebot",
  "playerlist",
  "BotServer",
  "alarms",
  "Conditions",
  "Equipper",
  "pushmax",
  "combo",
  "HealBot",
  "new_healer",
  "AttackBot", -- last of major modules
  "ingame_editor",
  "Dropper",
  "Containers",
  "quiver_manager",
  "quiver_label",
  "tools",
  "antiRs",
  "depot_withdraw",
  "eat_food",
  "equip",
  "exeta",
  "analyzer",
  "spy_level",
  "supplies",
  "depositer_config",
  "npc_talk",
  "xeno_menu",
  "hold_target",
  "cavebot_control_panel",
  "config_transfer", -- exportar/importar todas as configs como arquivo (aba Tools)
  "market_scan", -- varrer o market e mandar os precos ao proxy (aba Tools)
  "configs_share", -- enviar/trazer configs de cave e target do acervo (aba Tools)
  "perfil" -- estado por PERSONAGEM (cave/target selecionados, scripts ligados)
}

-- Rede de seguranca: sem o pcall por modulo, UM erro em qualquer script mata
-- todos os seguintes da lista. Foi o que produziu o painel mutilado: "cavebot"
-- e o 7o item, e tudo depois dele (alarms, pushmax, combo, Conditions,
-- HealBot, AttackBot...) simplesmente nao carregava -- por isso o bot nao
-- atacava nada. As falhas sao REPORTADAS: config subindo pela metade em
-- silencio seria pior que o erro barulhento.
local falhas = {}
for i, file in ipairs(luaFiles) do
  local ok, err = pcall(loadScript, file)
  if not ok then
    table.insert(falhas, tostring(file) .. ": " .. tostring(err))
  end
end
if #falhas > 0 then
  local nl = string.char(10)
  error("Scripts que falharam ao carregar (" .. #falhas .. "):" .. nl .. table.concat(falhas, nl))
end

setDefaultTab("Main")
UI.Separator()
UI.Label("Private Scripts:")
UI.Separator()
