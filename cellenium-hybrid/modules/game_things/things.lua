-- RubinOT / Cellenium things loader.
--
-- Cellenium (Tibia 12.92 / protocol 1520) ships object metadata as a Tibia 12+
-- protobuf "appearances.dat" instead of a classic .dat. g_things.loadAppearances
-- (added in src/client/thingtypemanager.cpp) parses it into classic ThingTypes.
-- Sprites are the merged classic Tibia.spr (the 13 RubinOT .spr files joined),
-- so g_sprites.loadSpr is used unchanged.
filename = nil
loaded = false

function setFileName(name)
  filename = name
end

function isLoaded()
  return loaded
end

function load()
  -- Os assets (Rubinot.dat + Tibia.spr, ~1 GB) sao FIXOS: protocolo 1520,
  -- nunca mudam entre logins. O setClientVersion chama load() a cada relog,
  -- e recarregar o .spr toda vez acumulava ate estourar com "fatal error"
  -- em loadSpr no 2o/3o relog. Carrega uma vez; relogs seguintes reusam.
  if loaded then return end
  local errorMessage = ''

  -- Flags declaradas no Rubinot.otfi (decifrado dos assets oficiais):
  --   extended: true        -> ids de sprite em u32 (sao 1.17M sprites)
  --   frame-durations: true -> duracao por frame
  --   frame-groups: true    -> grupos de animacao (idle/moving) em creatures
  -- Precisam estar ligadas ANTES do loadDat: o unserialize le campos
  -- diferentes conforme elas, e errar aqui desalinha o arquivo inteiro.
  -- GameRubinotProtocol tem que estar ligada AQUI, nao so no login: o
  -- thingtypemanager escolhe entre unserializeRubinot e o unserialize generico
  -- por essa feature (thingtypemanager.cpp:186). Ela e ligada de verdade em
  -- ProtocolGame::login, que roda DEPOIS deste load -- num carregamento limpo
  -- da pagina o dat era lido com o layout errado e estourava logo no primeiro
  -- item ("corrupt data (id: 100 ...)"), deixando o mapa todo preto. So parecia
  -- funcionar quando ja se tinha conectado antes na mesma aba.
  g_game.enableFeature(GameRubinotProtocol)
  g_game.enableFeature(GameSpritesU32)
  g_game.enableFeature(GameEnhancedAnimations)
  g_game.enableFeature(GameIdleAnimations)

  -- Cellenium is always protocol 1520; its assets live at /things/1520/.
  --
  -- Usamos o .dat CLASSICO (Rubinot.dat), nao o appearances.dat protobuf: os
  -- dois existem no client oficial mas numeram sprites em espacos diferentes.
  -- O appearances usa ids de sheet (vao ate 289768, ver catalog-content.json),
  -- enquanto o .spr classico tem 1170730 sprites — os sheets 64x64 viram 4
  -- sprites de 32x32 na conversao. Misturar os dois renderiza tudo trocado.
  -- O Rubinot.otfi confirma: metadata-file: Rubinot.dat.
  local datPath = resolvepath('/things/1520/Tibia')
  local sprPath = resolvepath('/things/1520/Tibia')
  g_logger.info('[things] loading ' .. datPath .. ' + ' .. sprPath)

  if not g_things.loadDat(datPath) then
    errorMessage = errorMessage .. tr("Unable to load dat file, please place a valid Tibia.dat in '%s'", datPath) .. '\n'
  end

  if not g_sprites.loadSpr(sprPath) then
    errorMessage = errorMessage .. tr("Unable to load spr file, please place a valid spr in '%s'", sprPath)
  end

  loaded = (errorMessage:len() == 0)

  if errorMessage:len() > 0 then
    local messageBox = displayErrorBox(tr('Error'), errorMessage)
    addEvent(function() messageBox:raise() messageBox:focus() end)

    g_game.setClientVersion(0)
    g_game.setProtocolVersion(0)
  end
end
