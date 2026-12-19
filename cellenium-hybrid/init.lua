-- [BUILD-STAMP] Carimbo de build no log DO PROPRIO CLIENT. Sem isto nao ha
-- como saber qual pacote (.data) a aba carregou -- o cache do navegador ja
-- fez perder varios ciclos de teste com o lua defasado rodando em silencio.
pcall(function()
  local txt = g_resources.readFileContents("/modules/game_protocol/protocol.lua")
  local temDbg = txt and txt:find("INSP" .. "-DBG") ~= nil
  g_logger.error("[BUILD-STAMP] pacote b7 | protocol.lua bytes=" .. tostring(txt and #txt or 0) ..
                 " instrumentado=" .. tostring(temDbg))
end)
-- CONFIG (RubinOT / Cellenium WASM port)
APP_NAME = "otclientv8"   -- name for config dir/appdata
-- APP_VERSION e o numero de build que vai no campo "version" do POST de login.
-- NAO e a versao de protocolo nem o caminho dos assets: essas duas vem de
-- G.clientVersion, que sai da entrada da tabela Servers ("...rubinot-br:1520")
-- e monta data/things/1520/. Mexer aqui nao toca em nenhuma das duas.
--
-- 1521 e o MINIMO que o servidor aceita hoje. Medido por bisseccao contra o
-- login-client em 11/08, depois do update do RubinOT: 1520 devolve "Your client
-- version is too old", 1521 passa o gate e cai na checagem de credencial. Eles
-- subiram o minimo em exatamente um.
--
-- Quando o RubinOT atualizar de novo e o login voltar a dizer "too old", e este
-- numero que sobe. Para descobrir o novo minimo sem adivinhar, mande um login
-- com conta inexistente e va bisseccionando o campo version: enquanto a
-- resposta for "too old" o gate barrou; quando virar "Account name or password
-- is not correct", passou.
APP_VERSION = 1521
DEFAULT_LAYOUT = "retro"

-- RubinOT uses the OTServ default RSA modulus (confirmed: the captured login
-- RSA block decrypts cleanly with the OTServ private key). g_game.chooseRsa()
-- already picks OTSERV_RSA for the Cellenium host, so no override is needed.

Services = {
  website = "",
  updater = "",   -- WASM build: assets are baked, no updater
  stats = "",
  crash = "",
  feedback = "",
  status = ""
}

-- Servers accept http login url, websocket login url or ip:port:version.
-- Roda tudo local: cellenium-local-proxy.js (node, porta 8778) serve este
-- client, proxia o POST de login e faz a ponte WebSocket<->TCP do jogo.
-- Formato "host/path:clientVersion".
--
-- RubinOT tem dois login servers separados (contas NAO sao compartilhadas):
--   /__login__/rubinot    -> https://login.rubinot.net/login       (Global/EU)
--   /__login__/rubinot-br -> https://loginex.rubinot.com.br/login-client (BRA)
-- O endereco/porta do mundo vem na resposta do login, entao os mundos BR
-- (Grimoria*, Serenian*, ...) sao resolvidos automaticamente.
Servers = {
  ["RubinOT BR"] = "http://localhost:8778/__login__/rubinot-br:1520",
  ["RubinOT EU"] = "http://localhost:8778/__login__/rubinot:1520",
}

ALLOW_CUSTOM_SERVERS = false

g_app.setName("Cellenium")
g_app.setVersion(tostring(APP_VERSION))
-- CONFIG END

-- Lua 5.2+ load() shim for Lua 5.1 (the WASM build links plain Lua 5.1).
-- Same shim used by netunia-hybrid / miracle-hybrid.
if _VERSION == "Lua 5.1" then
  local _origLoad = load
  function load(chunk, chunkname, mode, env)
    local f, err
    if type(chunk) == "string" then
      f, err = loadstring(chunk, chunkname)
    else
      f, err = _origLoad(chunk, chunkname)
    end
    if not f then return nil, err end
    if env ~= nil then setfenv(f, env) end
    return f
  end
end

-- print first terminal message
g_logger.info(os.date("== application started at %b %d %Y %X"))
g_logger.info(g_app.getName() .. ' ' .. g_app.getVersion() .. ' rev ' .. g_app.getBuildRevision() .. ' (' .. g_app.getBuildCommit() .. ') made by ' .. g_app.getAuthor() .. ' built on ' .. g_app.getBuildDate() .. ' for arch ' .. g_app.getBuildArch())

if not g_resources.directoryExists("/data") then
  g_logger.fatal("Data dir doesn't exist.")
end
if not g_resources.directoryExists("/modules") then
  g_logger.fatal("Modules dir doesn't exist.")
end

g_configs.loadSettings("/config.otml")

local settings = g_configs.getSettings()
local layout = DEFAULT_LAYOUT
if g_app.isMobile() then
  layout = "mobile"
elseif settings:exists('layout') then
  layout = settings:getValue('layout')
end
g_resources.setLayout(layout)

g_modules.discoverModules()
g_modules.ensureModuleLoaded("corelib")

local function loadModules()
  g_modules.autoLoadModules(99)
  g_modules.ensureModuleLoaded("gamelib")
  g_modules.autoLoadModules(499)
  g_modules.ensureModuleLoaded("client")
  g_modules.autoLoadModules(999)
  g_modules.ensureModuleLoaded("game_interface")
  g_modules.autoLoadModules(9999)
end

if type(Services.crash) == 'string' and Services.crash:len() > 4 and g_modules.getModule("crash_reporter") then
  g_modules.ensureModuleLoaded("crash_reporter")
end

local function tryUpdater()
  if type(Services.updater) ~= 'string' then return false end
  if Services.updater:len() <= 4 then return false end
  if not g_resources.isLoadedFromArchive() then return false end
  if not g_modules.getModule("updater") then return false end
  g_modules.ensureModuleLoaded("updater")
  Updater.init(loadModules)
  return true
end
if not tryUpdater() then loadModules() end
