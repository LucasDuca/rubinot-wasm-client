local registredOpcodes = nil

local ServerPackets = {
	DailyRewardCollectionState = 0xDE,
	OpenRewardWall = 0xE2,
	CloseRewardWall = 0xE3,
	DailyRewardBasic = 0xE4,
	DailyRewardHistory = 0xE5,
	RestingAreaState = 0xA9,
	BestiaryData = 0xd5,
	BestiaryOverview = 0xd6,
	BestiaryMonsterData = 0xd7,
	BestiaryCharmsData = 0xd8,
	BestiaryTracker = 0xd9,
	BestiaryTrackerTab = 0xB9,
	OpenStashSupply = 0x29,
	UpdateLootTracker = 0xCF,
	UpdateTrackerAnalyzer = 0xCC,
	UpdateSupplyTracker = 0xCE,
	KillTracker = 0xD1,
	SpecialContainer = 0x2A,
	isUpdateCoinBalance = 0xF2,
	UpdateCoinBalance = 0xDF,
	PartyAnalyzer = 0x2B,
	GameNews = 0x98,
	ClientCheck = 0x63,
	LootContainer = 0xC0,
	TournamentLeaderBoard = 0xC5,
	CyclopediaCharacterInfo = 0xDA,
	Tutorial = 0xDC,
	Highscores = 0xB1,
	Inspection = 0x76,
	TeamFinderList = 0x2D,
	TeamFinderLeader = 0x2C
}

-- Server Types
local DAILY_REWARD_TYPE_ITEM = 1
local DAILY_REWARD_TYPE_STORAGE = 2
local DAILY_REWARD_TYPE_PREY_REROLL = 3
local DAILY_REWARD_TYPE_XP_BOOST = 4

-- Client Types
local DAILY_REWARD_SYSTEM_SKIP = 1
local DAILY_REWARD_SYSTEM_TYPE_ONE = 1
local DAILY_REWARD_SYSTEM_TYPE_TWO = 2
local DAILY_REWARD_SYSTEM_TYPE_OTHER = 1
local DAILY_REWARD_SYSTEM_TYPE_PREY_REROLL = 2
local DAILY_REWARD_SYSTEM_TYPE_XP_BOOST = 3

function init()
  connect(g_game, { onEnterGame = registerProtocol,
                    onPendingGame = registerProtocol,
                    onGameEnd = unregisterProtocol })
  if g_game.isOnline() then
    registerProtocol()
  end
end

function terminate()
  disconnect(g_game, { onEnterGame = registerProtocol,
                    onPendingGame = registerProtocol,
                    onGameEnd = unregisterProtocol })
                    
  unregisterProtocol()
end

function registerProtocol()
  if registredOpcodes ~= nil or not g_game.getFeature(GameTibia12Protocol) then
    return
  end
  
  registredOpcodes = {}

  registerOpcode(ServerPackets.TeamFinderLeader, function(protocol, msg)
	local bool = msg:getU8() -- reset
	if bool > 0 then
		return -- Server internal changes
	end

	msg:getU16() -- Min level
	msg:getU16() -- Max level
	msg:getU8() -- Vocation flag
	msg:getU16() -- Slots
	msg:getU16() -- Free slots
	msg:getU32() -- Timestamp
	local type = msg:getU8() -- Team type
	msg:getU16() -- Type flag
	if type == 2 then
		msg:getU16() -- Hunt area
	end

	local size = msg:getU16() -- Members size
	for i = 1, size do
		msg:getU32() -- Character id
		msg:getString() -- Character name
		msg:getU16() -- Character level
		msg:getU8() -- Vocation
		msg:getU8() -- Member type (Leader == 3)
	end
  end)

  registerOpcode(ServerPackets.TeamFinderList, function(protocol, msg)
	msg:getU8()
	local size = msg:getU32() -- List size
	for i = 1, size do
		msg:getU32() -- Leader Id
		msg:addString() -- Leader name
		msg:getU16() -- Min level
		msg:getU16() -- Max level
		msg:getU8() -- Vocations flag
		msg:getU16() -- Slots
		msg:getU16() -- Used slots
		msg:getU32() -- Timestamp
		local type = msg:getU8() -- Team type [1]: Boss, [2]: Hunt and [3]: Quest
		msg:getU16() -- Type flag
		if type == 2 then
			msg:getU16() -- Hunt area
		end
		msg:getU8() -- Player status
	end
  end)

  pcall(function() g_logger.error('[INSP-REG] registrando handler 0x76 (build b7, com INSP-DBG)') end)
  registerOpcode(ServerPackets.Inspection, function(protocol, msg)
	local bool = msg:getU8() -- IsPlayer
	-- [FORK-FIX] O RubinOT SEMPRE manda este byte (=01) logo apos o bool. O gate
	-- original (version>=1230) o PULAVA porque getProtocolVersion() aqui e < 1230,
	-- e gatear por getFeature(GameRubinotProtocol) tambem falhou (a feature nao
	-- fica ligada em runtime nesta conexao). Sem ler o byte, o u32 abaixo lia 4
	-- bytes cedo demais, o size saia 0 (loop 0x), o handler consumia so 6 bytes e
	-- o proprio byte de size (01) virava "unhandled-opcode 0x01 prev=0x76".
	-- Leitura INCONDICIONAL: verificado byte-a-byte no wire em 2 pacotes reais
	-- (amethyst=2 detalhes, amulet=4), formato: 76 00 |01| 00 00 00 00 <size> ...
	-- Nenhum outro server deste build usa 0x76 (Inspection e feature do RubinOT).
	msg:getU8()
	-- [FORK-FIX] u32 extra do RubinOT no header (0 nas amostras) -- sem ler, o
	-- size era lido 4 bytes cedo demais (=0) e o resto virava opcode 0x01.
	msg:getU32()
	-- [FORK-FIX] coleta o nome e os Details (pares Name/Description) do 1o item
	-- para emitir onInspection. Antes so lia e descartava.
	local inspName, inspDescs = '', {}
	local size = msg:getU8() -- List
	pcall(function() g_logger.error('[INSP-DBG] 0x76 entrou bool='..tostring(bool)..' size='..tostring(size)) end)
	for i = 1, size do
		if bool > 0 then
			msg:getU8()
		end
		local nm = msg:getString() -- Name
		readAddItem(msg)
		msg:getU16() -- [FORK-FIX] u16 extra por item no RubinOT (count/subtype, 0)
		local size_2 = msg:getU8() -- Imbuements
		for u = 1, size_2 do
			msg:getU16() -- Imbue
		end
		local size_3 = msg:getU8() -- Details
		local dets = {}
		for j = 1, size_3 do
			local dName = msg:getString() -- Name
			local dDesc = msg:getString() -- Description
			dets[#dets + 1] = { detail = dName, description = dDesc }
		end
		if i == 1 then inspName = nm; inspDescs = dets end
	end

	if bool > 0 then
		msg:getString() -- Player name
		local outfit = msg:getU16() -- lookType
		if outfit ~= 0 then
			msg:getU8() -- lookHead
			msg:getU8() -- lookBody
			msg:getU8() -- lookLegs
			msg:getU8() -- lookFeet
			msg:getU8() -- lookAddons
		else
			msg:getU16() -- lookTypeEx
		end
		local size_4 = msg:getU8() -- Detail
		for l = 1, size_4 do
			msg:getString() -- Name
			msg:getString() -- Description
		end
	end

	-- Dispara o sinal pro cyclopedia (aba Items): inspectType=1 p/ item (bool==0),
	-- 2 p/ player. CyclopediaItems.onInspection so age em type==1 e usa inspDescs.
	pcall(function() g_logger.error('[INSP-DBG] 0x76 fim nome="'..tostring(inspName)..'" #desc='..tostring(#inspDescs)..' -> signalcall') end)
	signalcall(g_game.onInspection, bool > 0 and 2 or 1, inspName, nil, inspDescs)
  end)

  registerOpcode(ServerPackets.Highscores, function(protocol, msg)
	msg:getU8()
	local size = msg:getU8() -- Worlds
	for i = 1, size do
		msg:getString() --  World name
	end
	msg:getString() -- Selected world
	local size_2 = msg:getU8() -- Vocations
	for u = 1, size_2 do
		msg:getU32() -- Id
		msg:getString() -- Name
	end
	msg:getU32() -- Vocation selected Id
	local size_3 = msg:getU8() -- Categories
	for j = 1, size_3 do
		msg:getU8() -- Id
		msg:getString() -- Name
	end
	msg:getU8() -- Category selected Id
	msg:getU16() -- Pages
	msg:getU16() -- Selected page
	local size_4 = msg:getU8() -- Entries
	for l = 1, size_4 do
		msg:getU32() -- Rank
		msg:getString() -- Character name
		msg:getString() -- Character title
		msg:getU8() -- Vocation
		msg:getString() -- World
		msg:getU16() -- Level
		msg:getU8() -- Is player? then highlight
		msg:getU64() -- Points
	end
	msg:getU8()
	msg:getU8()
	msg:getU8()
	msg:getU32() -- Last update
  end)

  -- 0xDC (Tutorial) NAO e registrado aqui de proposito.
  --
  -- Este handler existia so para consumir o u8 e descartar. Mas o Lua roda
  -- ANTES do C++ (protocolgameparse.cpp: "if (callLuaField<bool>("onOpcode'"'"'...")),
  -- entao registrar aqui impedia o parseTutorialHint nativo de rodar -- e com
  -- ele o processTutorialHint, o evento onTutorialHint e a janela de escolha de
  -- vocacao do RubinOT (modules/game_vocation), que so abre com esse pacote.
  --
  -- Medido em 06/08: o servidor mandou 0xDC quatro vezes numa sessao e a janela
  -- nunca apareceu. O C++ consome exatamente o mesmo byte (int id = msg->getU8()),
  -- entao remover daqui nao muda o alinhamento do stream -- so devolve o pacote
  -- a quem sabe o que fazer com ele.

  registerOpcode(ServerPackets.CyclopediaCharacterInfo, function(protocol, msg)
	local type = msg:getU8()
	if g_game.getProtocolVersion() >= 1215 then
		local error = msg:getU8()
		if error > 0 then
			-- [1] 'No data available at the moment.'
			-- [2] 'You are not allowed to see this character's data.'
			-- [3] 'You are not allowed to inspect this character.'
		end
	end
	if type == 0 then -- Basic Information
		msg:getString() -- Player name
		msg:getString() -- Vocation
		msg:getU16() -- Level
		local outfit = msg:getU16() -- lookType
		if outfit ~= 0 then
			msg:getU8() -- lookHead
			msg:getU8() -- lookBody
			msg:getU8() -- lookLegs
			msg:getU8() -- lookFeet
			msg:getU8() -- lookAddons
		else
			msg:getU16() -- lookTypeEx
		end
		msg:getU8() -- Hide stamina
		if g_game.getProtocolVersion() >= 1220 then
			msg:getU8() -- Personal habs
			msg:getString() -- Title
		end
	elseif type == 1 then -- Character Stats
		msg:getU64() -- Experience
		msg:getU16() -- Level
		msg:getU8() -- LevelPercent
		msg:getU16() -- BaseXpGain
		msg:getU32() -- Tournament
		msg:getU16() -- Grinding
		msg:getU16() -- Store XP
		msg:getU16() -- Hunting
		msg:getU16() -- Store XP Time
		msg:getU8() -- Show store XP button (bool)
		msg:getU16() -- Health
		msg:getU16() -- Health max
		msg:getU16() -- Mana
		msg:getU16() -- Mana max
		msg:getU8() -- Soul
		msg:getU16() -- Stamina
		msg:getU16() -- Food
		msg:getU16() -- Offline training
		msg:getU16() -- Speed
		msg:getU16() -- Speed base
		msg:getU32() -- Capacity bonus
		msg:getU32() -- Capacity
		msg:getU32() -- Capacity max
		local size = msg:getU8() -- Skills
		for i = 1, size do
			msg:getU8() -- Skill id
			msg:getU16() -- Skill level
			msg:getU16() -- Base skill
			msg:getU16() -- Base skill
			msg:getU16() -- Skill percent
		end
		if g_game.getProtocolVersion() < 1215 then
			msg:getU16()
			msg:getString() -- Player name
			msg:getString() -- Vocation
			msg:getU16() -- Level
			local outfit = msg:getU16() -- lookType
			if outfit ~= 0 then
				msg:getU8() -- lookHead
				msg:getU8() -- lookBody
				msg:getU8() -- lookLegs
				msg:getU8() -- lookFeet
				msg:getU8() -- lookAddons
			else
				msg:getU16() -- lookTypeEx
			end
		end
	elseif type == 2 then -- Combat Stats
		msg:getU16() -- Critical chance base
		msg:getU16() -- Critical chance bonus
		msg:getU16() -- Critical damage base
		msg:getU16() -- Critical damage bonus
		msg:getU16() -- Life leech chance base
		msg:getU16() -- Life leech chance bonus
		msg:getU16() -- Life leech amount base
		msg:getU16() -- Life leech amount bonus
		msg:getU16() -- Mana leech chance base
		msg:getU16() -- Mana leech chance bonus
		msg:getU16() -- Mana leech amount base
		msg:getU16() -- Mana leech amount bonus
		msg:getU8() -- Blessing amount
		msg:getU8() -- Blessing max
		msg:getU16() -- Attack
		msg:getU8() -- Attack type
		msg:getU8() -- Convert damage
		msg:getU8() -- Convert damage type
		msg:getU16() -- Armor
		msg:getU16() -- Defense
		local size = msg:getU8() -- Reductions
		for i = 1, size do
			msg:getU8() -- Element
			msg:getU8() -- Percent
		end
	elseif type == 3 then -- Recent Deaths
		msg:getU16() -- Page
		msg:getU16() -- Page max
		local size = msg:getU16()
		for i = 1, size do
			msg:getU32() -- Timestamp
			msg:getString() -- Cause
		end
	elseif type == 4 then -- Recent PvP Kills
		msg:getU16() -- Page
		msg:getU16() -- Page max
		local size = msg:getU16()
		for i = 1, size do
			msg:getU32() -- Timestamp
			msg:getString() -- Description
			msg:getU8() -- Status
		end
	elseif type == 5 then -- Achievements
		msg:getU16() -- Points
		msg:getU16() -- Secret max
		local size = msg:getU16() -- Unlocked
		for i = 1, size do
			msg:getU16() -- Id
			msg:getU32() -- Timestamp
			local size_2 = msg:getU8() -- Is secret
			if size_2 > 0 then
				msg:getString() -- Name
				msg:getString() -- Description
				msg:getU8() -- Grade
			end
		end
	elseif type == 6 then -- Item Summary
		local size = msg:getU16() -- Item list size
		for i = 1, size do
			msg:getU16() -- Item client Id
			msg:getU32() -- Item count
		end
	elseif type == 7 then -- Outfits and Mounts
		local size = msg:getU16() -- Outfit list size
		for i = 1, size do
			msg:getU16() -- Id
			msg:getString() -- Name
			msg:getU8() -- Addon
			msg:getU8() -- Category 0 = Standard, 1 = Quest, 2 = Store
			msg:getU32() -- Is current ? then 1000 or 0
		end
		msg:getU8() -- lookHead
		msg:getU8() -- lookBody
		msg:getU8() -- lookLegs
		msg:getU8() -- lookFeet

		local size_2 = msg:getU16() -- Mount list size
		for u = 1, size_2 do
			msg:getU16() -- Id
			msg:getString() -- Name
			msg:getU8() -- Addon
			msg:getU8() -- Category 0 = Standard, 1 = Quest, 2 = Store
			msg:getU32() -- Is current ? then 1000 or 0
		end
		if g_game.getProtocolVersion() >= 1260 then
			msg:getU8() -- Mount lookHead
			msg:getU8() -- Mount lookBody
			msg:getU8() -- Mount lookLegs
			msg:getU8() -- Mount lookFeet
		end
	elseif type == 8 then -- Store Summary
		msg:getU32() -- Store XP boost time
		msg:getU32() -- Daily reward XP boost time
		local size = msg:getU8() -- Blessings
		for i = 1, size do
			msg:getString() -- Name
			msg:getU8() -- Amount
		end
		msg:getU8() -- Prey slots
		msg:getU8() -- Prey wildcard
		msg:getU8() -- Instant reward
		msg:getU8() -- Charm expansion
		msg:getU8() -- Hireling
		local size_2 = msg:getU8() -- Hireling jogs
		for u = 1, size_2 do
			msg:getU8() -- Job id
		end
		local size_3 = msg:getU8() -- Hireling outfit
		for j = 1, size_3 do
			msg:getU8() -- Outfit id
		end
		msg:getU16() -- House items
	elseif type == 9 then -- Inspect
		local size = msg:getU8() -- Items
		for i = 1, size do
			msg:getU8() -- Slot index
			msg:getString() -- Item name
			readAddItem(msg)
			local size_2 = msg:getU8() -- Imbuements
			for u = 1, size_2 do
				msg:getU16() -- Imbue
			end
			local size_3 = msg:getU8() -- Detail
			for j = 1, size_3 do
				msg:getString() -- Name
				msg:getString() -- Description
			end
		end
		msg:getString() -- Player name
		local outfit = msg:getU16() -- lookType
		if outfit ~= 0 then
			msg:getU8() -- lookHead
			msg:getU8() -- lookBody
			msg:getU8() -- lookLegs
			msg:getU8() -- lookFeet
			msg:getU8() -- lookAddons
		else
			msg:getU16() -- lookTypeEx
		end
		local size_4 = msg:getU8() -- Player detail
		for k = 1, size_4 do
			msg:getString() -- Name
			msg:getString() -- Description
		end
	elseif type == 10 then -- Badges
		local bool = msg:getU8() -- Show account
		if bool > 0 then
			msg:getU8() -- Is online
			msg:getU8() -- Is premium
			msg:getString() -- Loyality title
			local size = msg:getU8() -- Badges
			for i = 1, size do
				msg:getU32() -- Id
				msg:getString() -- Name
			end
		end
	elseif type == 11 then -- Titles
		msg:getU8() -- Title
		local size = msg:getU8() -- Titles
		for i = 1, size do
			msg:getU8() -- Id
			msg:getString() -- Name
			msg:getString() -- Description
			msg:getU8() -- Permanent
			msg:getU8() -- Unlocked
		end
	end
  end)

  registerOpcode(ServerPackets.TournamentLeaderBoard, function(protocol, msg)
	msg:getU16()
	local capacity = msg:getU8() -- Worlds
	for i = 1, capacity do
		msg:getString() -- World name
	end

	msg:getString() -- World selected
	msg:getU16() -- Refresh rate
	msg:getU16() -- Current page
	msg:getU16() -- Total pages
	local size = msg:getU8() -- Players on page
	for u = 1, size do
		msg:getU32() -- Rank
		msg:getU32() -- Previous rank
		msg:getString() -- Name
		msg:getU8() -- Vocation
		msg:getU64() -- Points
		msg:getU8() -- Rank chance direction (arrow0
		msg:getU8() -- Rank chance bool
	end
	msg:getU8()
	msg:getString() -- Rewards
  end)

  registerOpcode(ServerPackets.LootContainer, function(protocol, msg)
	msg:getU8() -- Fallback
	local size = msg:getU8() -- Quickloot size
	for i = 1, size do
		msg:getU8() -- Category Id
		msg:getU16() -- Client Id
	end
  end)

  registerOpcode(ServerPackets.ClientCheck, function(protocol, msg)
	local n = msg:getU32()
	if n ~= 0 then
		msg:getU8()
	end
  end)

  registerOpcode(ServerPackets.GameNews, function(protocol, msg)
	msg:getU32() -- Category
	msg:getU8() -- Page
  end)

  registerOpcode(ServerPackets.PartyAnalyzer, function(protocol, msg)
	msg:getU32() -- Timestamp
	msg:getU32() -- Party leader id
	msg:getU8() -- Price type (client/market)
	local size = msg:getU8() -- Party size
	for i = 1, size do
		msg:getU32() -- Player ID
		msg:getU8() -- (Highlight text bool)

		msg:getU64() -- Loot count
		msg:getU64() -- Supply count
		msg:getU64() -- Impact count
		msg:getU64() -- Heal count
	end

	msg:getU8()
	local size_2 = msg:getU8() -- Size
	for u = 1, size_2 do
		msg:getU32() -- Player ID
		msg:getString() -- Player name
	end
  end)

  registerOpcode(ServerPackets.UpdateCoinBalance, function(protocol, msg)
	msg:getU8() -- Is updating
	msg:getU32() -- Normal coin
	msg:getU32() -- Transferable coin
	if g_game.getProtocolVersion() >= 1220 then
		msg:getU32() -- Reserved auction coin
		msg:getU32() -- Tournament coin
	end
  end)

  registerOpcode(ServerPackets.isUpdateCoinBalance, function(protocol, msg)
	msg:getU8() -- Is updating
  end)

  registerOpcode(ServerPackets.SpecialContainer, function(protocol, msg)
	local supplyStashMenu = msg:getU8() -- ('Stow item', 'Stow container' ...)
	local marketMenu = msg:getU8() -- ('Show in market')
  end)

  -- KillTracker (0xD1) e UpdateSupplyTracker (0xCE) NAO sao registrados aqui de
  -- proposito -- mesmo motivo ja documentado abaixo para OpenRewardWall /
  -- DailyReward / Tutorial: o Lua roda ANTES do parser nativo e, com um layout
  -- do Tibia generico, reintroduz o desalinhamento que o lado C++ ja corrigiu.
  --
  -- 0xD1 KillTracker -- desalinhamento PROVADO byte a byte. O readAddItem()
  -- deste arquivo le o item no formato antigo (u16 id + u8 flag + u8 quiver),
  -- mas o RubinOT alargou o id do item para u32. Os 4 bytes que o readAddItem
  -- consome sao exatamente o u32 do id, entao ele engole o id inteiro e DEIXA
  -- os campos que vem depois (count, serial) no stream. Captura real
  -- (client_log.txt, sessao msnz4rsj):
  --
  --   d1 | 08 00 "Tortoise" | c5 00 | 00 00 00 00 00 | 01
  --      | d7 0b 00 00   <- id u32 3031; o readAddItem para AQUI
  --      | 17           <- count 23, lido como se fosse o opcode 0x17
  --      | 00 00        <- serial (string vazia)
  --      | b4 ... "Loot of a tortoise: {3031|23 gold coins}"
  --
  -- O count bate com o texto do loot nos tres casos capturados (23, 1, 18).
  -- So quebra quando o cadaver tem item com campos extras (empilhavel/pegavel),
  -- por isso desalinhava em 4 de 113 killtrackers -- nos outros os 4 bytes
  -- fechavam por acaso. O ProtocolGame::parseKillTracker nativo esta certo:
  -- confere com o handler oficial do rubinot_dx (sub_140738220) e com o
  -- sendKillTrackerUpdate do opentibiabr/canary, e usa o getItem que conhece
  -- os campos do RubinOT. Ele tambem dispara g_game.onKillTracker, que e o que
  -- o mod game_analyser consome.
  --
  -- 0xCE UpdateSupplyTracker -- o registro daqui le u16, mas o RubinOT manda
  -- u32 (ver ProtocolGame::parseSupplyTracker, medido contra captura real: o
  -- resto de 2 bytes era lido como opcode e drenava a mensagem, derrubando
  -- junto a remocao da criatura morta que vinha atras). Com o Lua registrado a
  -- correcao nativa era codigo morto. Nao apareceu nenhum 0xCE nos logs ate
  -- agora, entao esta e uma correcao latente -- se o formato medido estiver
  -- errado, o desalinhamento aparece no log como [unhandled-opcode] prev=0xce.

  registerOpcode(ServerPackets.UpdateTrackerAnalyzer, function(protocol, msg)
	local type = msg:getU8()
	msg:getU32() -- Amount
	if type > 0 then -- ANALYZER_DAMAGE_DEALT
		msg:getU8() -- Element
		if type > 1 then -- 
			msg:getString() -- Target
		end
	end
  end)
  
  registerOpcode(ServerPackets.UpdateLootTracker, function(protocol, msg)
	-- Formato confirmado via captura de pacote real da RubinOT (ver
	-- ProtocolGame::parseLootTracker no client C++, protocolgameparse.cpp):
	-- u32 itemId + 3 bytes desconhecidos + string com o nome do item.
	-- O antigo readAddItem(msg) (u16 id + flags no formato Tibia generico)
	-- desalinhava a leitura e drenava o resto da mensagem.
	msg:getU32() -- Item client ID
	msg:skipBytes(3)
	msg:getString() -- Item name
  end)
  
  registerOpcode(ServerPackets.OpenStashSupply, function(protocol, msg)
    local count = msg:getU16() -- List size
    for i = 1, count do
      msg:getU16() -- Item client ID
      msg:getU32() -- Item count
    end

	msg:getU16() -- Stash size left (total - used)
  end)

  -- OpenRewardWall (0xE2), DailyRewardBasic (0xE4) e DailyRewardHistory (0xE5)
  -- NAO sao registrados aqui de proposito. O handler Lua generico deste
  -- formato usava um layout FIXO (u32 sem o seletor RubinOT no OpenRewardWall,
  -- e um DailyRewardBasic que nunca fechava contra captura real) -- o mesmo
  -- bug de "formato antigo" que ja tinha sido encontrado e corrigido do lado
  -- nativo (ver ANGULO-C em ProtocolGame::parseOpenRewardWall e
  -- ProtocolGame::parseDailyReward, protocolgameparse.cpp, os dois verificados
  -- byte a byte contra capturas reais). Se o Lua registra aqui, ele intercepta
  -- o opcode ANTES do parser nativo (ProtocolGame:onOpcode tem prioridade) e
  -- reintroduz o desalinhamento. Deixando sem registro, o parser nativo
  -- (correto) e quem processa -- e ele ja dispara g_game.onDailyReward /
  -- g_game.onDailyRewardHistory pro Lua consumir (ver mods/game_dailyreward).

  registerOpcode(ServerPackets.CloseRewardWall, function(protocol, msg)

  end)

  registerOpcode(ServerPackets.BestiaryTrackerTab, function(protocol, msg)
    local count = msg:getU8()
    for i = 1, count do
      msg:getU16()
      msg:getU32()
      msg:getU16()
      msg:getU16()
      msg:getU16()
      msg:getU8()
    end
  end)
  
  
end

function readAddItem(msg)
	-- RubinOT alargou o id do item para u32. Sem este ramo o caminho generico
	-- abaixo le u16 + u8 + u8 e acerta o TOTAL de 4 bytes por acaso, mas
	-- interpreta os bytes 3 e 4 do id como as flags "loot" e "quiver" -- e a
	-- flag de loot dispara um getU32() extra quando o byte vale 1. O .dat do
	-- RubinOT tem 66125 itens, entao os ids 65536..66125 (590 itens) tem o
	-- byte 3 == 1 e fazem o parser comer 4 bytes a mais, desalinhando o resto
	-- da mensagem. Ler o u32 direto consome os mesmos 4 bytes e mata a
	-- armadilha.
	--
	-- LIMITACAO CONHECIDA: os campos que o RubinOT manda DEPOIS do id (count
	-- de empilhavel, serial de pegavel, tier, etc.) continuam sem ser lidos
	-- aqui -- quem sabe le-los e o ProtocolGame::getItem nativo, que consulta
	-- os atributos do ThingType. Os dois usos que sobraram desta funcao sao os
	-- caminhos de "inspecionar" (0x76 e 0xDA tipo 9), que so disparam por acao
	-- do jogador e nunca desalinharam no log (38 ocorrencias de 0x76, zero
	-- [unhandled-opcode] com prev=0x76). Se aparecer, e aqui que se olha.
	if g_game.getFeature(GameRubinotProtocol) then
		msg:getU32() -- Item client ID (RubinOT)
		return
	end

	msg:getU16() -- Item client ID

	if g_game.getProtocolVersion() < 1150 then
		msg:getU8() -- Unmarked
	end

	local var = msg:getU8()
	if g_game.getProtocolVersion() > 1150 then
		if var == 1 then
			msg:getU32() -- Loot flag
		end

		if g_game.getProtocolVersion() >= 1260 then
			local isQuiver = msg:getU8()
			if isQuiver == 1 then
				msg:getU32() -- Quiver count
			end
		end
	else
		msg:getU8()
	end
end

function unregisterProtocol()
  if registredOpcodes == nil then
    return
  end
  for _, opcode in ipairs(registredOpcodes) do
    ProtocolGame.unregisterOpcode(opcode)
  end
  registredOpcodes = nil
end

function registerOpcode(code, func)
  if registredOpcodes[code] ~= nil then
    error("Duplicated registed opcode: " .. code)
  end
  registredOpcodes[code] = func
  ProtocolGame.registerOpcode(code, func)
end

function readDailyReward(msg)
	local systemType = msg:getU8()
	if (systemType == 1) then
    msg:getU8()
    local count = msg:getU8()
    for i = 1, count do
      msg:getU16()
      msg:getString()				
      msg:getU32()
    end
	elseif (systemType == 2) then
    msg:getU8()
    local type = msg:getU8()
    
		if (type == DAILY_REWARD_SYSTEM_TYPE_PREY_REROLL) then
      msg:getU8()
		elseif (type == DAILY_REWARD_SYSTEM_TYPE_XP_BOOST) then
      msg:getU16()
		end
	end
end
