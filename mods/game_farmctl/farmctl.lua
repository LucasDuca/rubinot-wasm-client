-- ============================================================================
-- game_farmctl -- controle externo de FPS para o farm de streaming.
--
-- O problema que resolve: no farm, cada instancia roda um bot vivo, mas SO
-- precisa renderizar a tela quando alguem esta ASSISTINDO. O loop principal
-- (graphicalapplication.cpp:159) roda poll() [rede+macros do bot] SEMPRE,
-- independente do render, que e limitado por g_app.setMaxFps. Entao baixar o
-- FPS para 1 quando ninguem assiste torna a instancia quase gratis sob llvmpipe,
-- sem tocar no bot.
--
-- Como o orquestrador manda o comando SEM socket nem dependencia: escreve um
-- numero (o FPS alvo) no arquivo <write-dir>/farmctl.fps. Este mod le esse
-- arquivo 2x/s e aplica. attach de viewer -> escreve 25; detach -> escreve 1.
--
-- SO ATIVO com FARM_NATIVE=1 no ambiente: no desktop/WASM normal e inerte, para
-- nao mexer no FPS de quem joga de verdade.
-- ============================================================================

local ARQ = 'farmctl.fps'   -- relativo ao write-dir (physfs)
local INTERVALO = 500       -- ms
local evento = nil
local ultimoAlvo = nil
local ativo = false

local function lerAlvo()
  if not g_resources.fileExists(ARQ) then return nil end
  local ok, txt = pcall(function() return g_resources.readFileContents(ARQ) end)
  if not ok or not txt then return nil end
  local n = tonumber((txt:gsub('%s+', '')))
  if not n then return nil end
  -- limites de sanidade: 1..60. 0 seria FPS ILIMITADO (pior caso, nunca).
  if n < 1 then n = 1 elseif n > 60 then n = 60 end
  return math.floor(n)
end

local function tick()
  local alvo = lerAlvo()
  if alvo and alvo ~= ultimoAlvo then
    g_app.setMaxFps(alvo)
    -- "assistido" = alvo acima do piso. Controla o render-skip independente de
    -- quem mexa no maxFps (login screen etc).
    if g_app.setFarmWatched then g_app.setFarmWatched(alvo > 1) end
    ultimoAlvo = alvo
    pcall(function() g_logger.info('[FARMCTL] maxFps -> ' .. alvo) end)
  end
  evento = scheduleEvent(tick, INTERVALO)
end

function init()
  ativo = (os and os.getenv and os.getenv('FARM_NATIVE') == '1')
  if not ativo then return end
  -- Comeca OCIOSO: nasce a 1 fps. O orquestrador sobe para 25 quando um viewer
  -- anexa. Assim uma instancia recem-subida ja e barata antes de qualquer viewer.
  g_app.setMaxFps(1)
  if g_app.setFarmWatched then g_app.setFarmWatched(false) end
  ultimoAlvo = 1
  pcall(function() g_logger.info('[FARMCTL] ativo (FARM_NATIVE=1), iniciando ocioso a 1 fps') end)
  tick()
end

function terminate()
  if evento then removeEvent(evento); evento = nil end
end
