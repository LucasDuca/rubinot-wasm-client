-- RubinOT (Cellenium) feature set.
--
-- Cellenium runs protocol 1520 (a Tibia 12.x derivative) but with a custom
-- network framing. The GameRubinotProtocol feature gates:
--   * ProtocolGame::sendLoginPacket  -> the RubinOT login packet
--   * Protocol::send/recv            -> the RubinOT [u16 A][u32 B][payload] frame
-- All RubinOT-specific C++ code is OFF unless this feature is enabled, so the
-- DucaOT / Netunia / Miracle builds are unaffected.

-- GameRubinotProtocol is feature id 131 (see src/client/const.h). The stock
-- gamelib/const.lua only defines features up to 127, so define it here. This
-- runs after gamelib is loaded, before updateFeatures() ever calls it.
GameRubinotProtocol = 131

function init()
  connect(g_game, { onClientVersionChange = updateFeatures })
end

function terminate()
  disconnect(g_game, { onClientVersionChange = updateFeatures })
end

function updateFeatures(version)
  g_game.resetFeatures()
  if version <= 0 then
    return
  end

  -- RubinOT custom protocol framing + login packet. THE flag that switches
  -- the networking layer into RubinOT mode. Everything below is standard.
  g_game.enableFeature(GameRubinotProtocol)

  -- Client-side bot panel (no wire impact).
  g_game.enableFeature(GameBot)

  -- Standard Tibia feature ladder (mirrors modules/game_features/features.lua
  -- for a >= 1200 client). Cellenium speaks protocol 1520.
  g_game.enableFeature(GameLooktypeU16)
  g_game.enableFeature(GameMessageStatements)
  g_game.enableFeature(GameLoginPacketEncryption)
  g_game.enableFeature(GamePlayerAddons)
  g_game.enableFeature(GamePlayerStamina)
  g_game.enableFeature(GameNewFluids)
  g_game.enableFeature(GameMessageLevel)
  g_game.enableFeature(GamePlayerStateU16)
  g_game.enableFeature(GameNewOutfitProtocol)
  g_game.enableFeature(GameWritableDate)
  g_game.enableFeature(GameProtocolChecksum)
  g_game.enableFeature(GameAccountNames)
  g_game.enableFeature(GameDoubleFreeCapacity)
  g_game.enableFeature(GameChallengeOnLogin)        -- Cellenium sends a 0x1f challenge
  g_game.enableFeature(GameTileAddThingWithStackpos)
  g_game.enableFeature(GameCreatureEmblems)
  -- GameAttackSeq TEM que ficar LIGADA. Nao desligue de novo.
  --
  -- Tentei desligar em 11/08 achando que o segundo u32 do 0xA1 sobrava, com
  -- tres argumentos: o parseAttack do opentibiabr/canary le um u32 so (o
  -- segundo esta comentado como "same as above"); o client OFICIAL do RubinOT
  -- nao tem modulo game_features e portanto nunca chama enableFeature com ela;
  -- e esta linha veio copiada em bloco da escada padrao do 12.x, sem nota de
  -- medicao. Estava ERRADO -- os tres sao sobre o lado do ENVIO, e a feature
  -- governa os DOIS lados.
  --
  -- O que decide e a medicao que ja existia no proprio parse do 0xA3
  -- (protocolgameparse.cpp): "1700+ pacotes 0xA3 seguidos para a MESMA
  -- criatura, sempre com seq==idDoAlvo", com as linhas
  -- "[ALVO] #294..#300 0xA3 seq=1611272908". Ou seja o 0xA3 que CHEGA carrega
  -- o seq, e ele e o id da criatura.
  --
  -- Desligando, duas coisas quebram de uma vez:
  --   1. parseAttackCancel deixa de consumir esses 4 bytes -> desalinha o
  --      stream (visto no log: "[ALVO] ... -> CANCELA" seguido de
  --      "InputMessage eof reached");
  --   2. sem seq lido, processAttackCancel recebe 0 e o teste
  --      "if (seq == 0 || m_seq == seq)" cancela SEMPRE. Como o 0xA3 tambem
  --      serve de ack generico (2195 ocorrencias contra 146 mortes), o alvo
  --      cai o tempo todo -- exatamente o que o comentario de la ja alertava.
  g_game.enableFeature(GameAttackSeq)
  g_game.enableFeature(GameDoubleExperience)
  g_game.enableFeature(GamePlayerMounts)
  g_game.enableFeature(GameSpellList)
  g_game.enableFeature(GameNameOnNpcTrade)
  g_game.enableFeature(GameTotalCapacity)
  g_game.enableFeature(GameSkillsBase)
  g_game.enableFeature(GamePlayerRegenerationTime)
  g_game.enableFeature(GameChannelPlayerList)
  g_game.enableFeature(GameEnvironmentEffect)
  g_game.enableFeature(GameItemAnimationPhase)
  g_game.enableFeature(GamePlayerMarket)
  g_game.enableFeature(GamePurseSlot)
  g_game.enableFeature(GameClientPing)
  g_game.enableFeature(GameSpritesU32)
  g_game.enableFeature(GameSpritesAlphaChannel)  -- Tibia 12.x SPR uses 4-byte RGBA pixels
  g_game.enableFeature(GameOfflineTrainingTime)
  g_game.enableFeature(GameAdditionalVipInfo)
  g_game.enableFeature(GameDoublePlayerGoodsMoney)
  g_game.enableFeature(GamePreviewState)
  g_game.enableFeature(GameClientVersion)
  g_game.enableFeature(GameNewSpeedLaw)
  g_game.enableFeature(GameContainerPagination)
  g_game.enableFeature(GameBrowseField)
  g_game.enableFeature(GameThingMarks)
  -- FIX: creatures vanish on move. With this off, Tile::addThing silently drops
  -- every thing past the 10th (MAX_THINGS) at tile.cpp:385. In a war/loot pile the
  -- stack exceeds 10 often; the dropped thing shifts every (pos, stackpos) the
  -- server cites in the next 0x6D, so getMappedThing misses and the creature is
  -- abandoned ("no creature found to move"). Matches the Cellenium force-enable
  -- already present in protocolgameparse.cpp:420.
  g_game.enableFeature(GameNewCreatureStacking)
  g_game.enableFeature(GamePVPMode)
  g_game.enableFeature(GameDoubleSkills)
  g_game.enableFeature(GameBaseSkillU16)
  g_game.enableFeature(GameCreatureIcons)
  g_game.enableFeature(GameHideNpcNames)
  g_game.enableFeature(GamePremiumExpiration)
  g_game.enableFeature(GameEnhancedAnimations)
  g_game.enableFeature(GameUnjustifiedPoints)
  g_game.enableFeature(GameExperienceBonus)
  g_game.enableFeature(GameDeathType)
  -- FIX (07/12/2026): faltava esta feature. O RubinOT manda o 0x28 com 3 bytes
  -- de payload (deathType + penalidade + redemption/extra do Tibia12), ex.
  -- "00 64 00". Sem GamePenalityOnDeath, parseDeath pulava o byte da
  -- penalidade -- o parser entao lia o 0x64 (penalidade real) como se fosse o
  -- byte de redemption do Tibia12, e o terceiro byte (00) nunca era
  -- consumido, sobrando pro proximo opcode: "opcode=0x00 prev=0x28 unread=10"
  -- -> eof reached. Mesma assinatura medida em 18/10 (comentario [MORTE-4B]
  -- em protocolgameparse.cpp) e de novo em 07/12 -- a tentativa de conserto de
  -- 18/10 mirou no flag errado (GameRubinotProtocol/GameTibia12Protocol, que
  -- aqui JA estao sempre ligadas); a causa real era esta feature ausente.
  g_game.enableFeature(GamePenalityOnDeath)
  g_game.enableFeature(GameIdleAnimations)
  g_game.enableFeature(GameContentRevision)
  g_game.enableFeature(GameSessionKey)              -- login uses the HTTPS session key
  g_game.enableFeature(GameAdditionalSkills)
  g_game.enableFeature(GamePrey)
  g_game.enableFeature(GamePlayerStateU32)
  g_game.enableFeature(GameTibia12Protocol)
  -- Cellenium expects the raw world name ("Cellenium\n") sent before the
  -- login packet. ProtocolGame::onConnect calls sendWorldName() (a rawPacket
  -- send, not RubinOT-framed) only when this feature is enabled.
  g_game.enableFeature(GameSendWorldName)

  if modules.game_things and modules.game_things.load then
    modules.game_things.load()
  end
end
