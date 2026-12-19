-- ===========================================================================
-- SHIMS DE COMPATIBILIDADE (OTClientV8-WASM fork, Lua 5.1)
-- ---------------------------------------------------------------------------
-- Este fork nao tem varias funcoes do client oficial RubinOT que o mod usa.
-- Cada shim abaixo e guardado (so instala se o fork nao tiver a funcao) para
-- nunca sobrescrever um bind nativo. Segue o estilo ja usado em
-- mods/game_dailyreward e mods/game_helper.
-- ===========================================================================

-- string.empty: extensao do corelib oficial; nil-safe de proposito.
if not string.empty then
	function string.empty(str)
		return str == nil or #str == 0
	end
end

-- short_text: trunca com reticencias. Usado nas descricoes de perk longas.
if not short_text then
	function short_text(text, len)
		if type(text) ~= "string" then return text end
		if not len or len <= 0 or #text <= len then return text end
		return text:sub(1, len) .. "..."
	end
end

-- matchText(needle, haystack): busca literal (nao-padrao) usada pela busca da
-- lista de armas. Retorna true se haystack contem needle.
if not matchText then
	function matchText(pattern, text)
		if not pattern or not text then return false end
		return text:find(pattern, 1, true) ~= nil
	end
end

-- wrapTextByWords: quebra em linhas de ate maxLen chars sem cortar palavra.
-- So cosmetico (tooltip do infoWidget).
if not wrapTextByWords then
	function wrapTextByWords(text, maxLen)
		if type(text) ~= "string" or not maxLen or maxLen <= 0 then return text end
		local lines, line = {}, ""
		for word in text:gmatch("%S+") do
			if line == "" then
				line = word
			elseif #line + 1 + #word <= maxLen then
				line = line .. " " .. word
			else
				table.insert(lines, line)
				line = word
			end
		end
		if line ~= "" then table.insert(lines, line) end
		return table.concat(lines, "\n")
	end
end

-- translateWheelVocation: colapsa promocoes na vocacao base (1..4). Usado nos
-- filtros por vocacao. Formula guardada para voc 0 (sem vocacao).
if not translateWheelVocation then
	function translateWheelVocation(vocation)
		vocation = vocation or 0
		if vocation == 0 then return 0 end
		return ((vocation - 1) % 10) + 1
	end
end

-- g_client nao existe neste fork. A unica coisa usada e setInputLockWidget, que
-- prende o teclado num widget modal. Aproximado com grabKeyboard/ungrabKeyboard
-- (mesma solucao de game_dailyreward/game_helper). Local para nao vazar global.
local inputLockWidget = nil
local g_client = g_client
if not (g_client and g_client.setInputLockWidget) then
	g_client = {
		setInputLockWidget = function(widget)
			if inputLockWidget and inputLockWidget ~= widget then
				local ok = pcall(function() inputLockWidget:ungrabKeyboard() end)
				if not ok and g_ui and g_ui.resetKeyboardReceiver then
					pcall(function() g_ui.resetKeyboardReceiver() end)
				end
			end
			inputLockWidget = widget
			if widget then
				pcall(function() widget:grabKeyboard() end)
			elseif g_ui and g_ui.resetKeyboardReceiver then
				pcall(function() g_ui.resetKeyboardReceiver() end)
			end
		end
	}
end

-- Item:getProficiencyId / getWeaponType nao sao bindados neste fork (sao do
-- client RubinOT). Shim guardado na classe -> degrada sem crashar: proficiencyId
-- 0 nao acha lane (onItemListFocusChange retorna cedo); weaponType 0 -> categoria
-- Unknown nil. Mesmo shim em ItemType para o itemType da lista.
if Item and not Item.getProficiencyId then
	function Item:getProficiencyId() return 0 end
end
if Item and not Item.getWeaponType then
	function Item:getWeaponType() return WEAPON_NONE or 0 end
end
if ItemType and not ItemType.getProficiencyId then
	function ItemType:getProficiencyId() return 0 end
end
if ItemType and not ItemType.getWeaponType then
	function ItemType:getWeaponType() return WEAPON_NONE or 0 end
end

-- g_things.getProficiencyThings / getCyclopediaItemName nao existem aqui. Sem a
-- lista do servidor a janela abre vazia em vez de estourar.
if g_things and not g_things.getProficiencyThings then
	function g_things.getProficiencyThings() return {} end
end
if g_things and not g_things.getCyclopediaItemName then
	function g_things.getCyclopediaItemName(id) return "" end
end

-- Opcodes de protocolo (client->server) que este fork ainda nao implementa em
-- C++. Shim no-op para o fluxo Lua nao quebrar; quando o C++ tiver o bind nativo
-- ele prevalece (guarda por presenca). Ver opcodesNeeded no relatorio.
if g_game and not g_game.sendWeaponProficiencyAction then
	function g_game.sendWeaponProficiencyAction() end
end
if g_game and not g_game.sendWeaponProficiencyApply then
	function g_game.sendWeaponProficiencyApply() end
end
if g_game and not g_game.sendInspectionObject then
	function g_game.sendInspectionObject() end
end

if not WeaponProficiency then
	WeaponProficiency = {}
	WeaponProficiency.__index = WeaponProficiency

	WeaponProficiency.window = nil
	WeaponProficiency.warningWindow = nil
	WeaponProficiency.displayItemPanel = nil
	WeaponProficiency.perkPanel = nil
	WeaponProficiency.bonusDetailPanel = nil
	WeaponProficiency.starProgressPanel = nil
	WeaponProficiency.optionFilter = nil
	WeaponProficiency.itemListScroll = nil
	WeaponProficiency.vocationWarning = nil
	WeaponProficiency.effectiveLevel = 0

	WeaponProficiency.itemList = {}
	WeaponProficiency.cacheList = {} -- [itemId] = {experience, perks}

	WeaponProficiency.allProficiencyRequested = false
	WeaponProficiency.firstItemRequested = nil

	WeaponProficiency.saveWeaponMissing = false

	WeaponProficiency.ItemCategory = {
		Axes = 17, Clubs = 18, DistanceWeapons = 19,
		Swords = 20, WandsRods = 21, FistWeapons = 27,
	}
	WeaponProficiency.perkPanelsName = {
		"oneBonusIconPanel", "twoBonusIconPanel",
		"threeBonusIconPanel"
	}
	WeaponProficiency.filters = {
		["levelButton"] = false,
		["vocButton"] = false,
		["oneButton"] = false,
		["twoButton"] = false,
	}

	-- Scrollable settings
	WeaponProficiency.listWidgetHeight = 34 -- 34x34
	WeaponProficiency.listCapacity = 0
	WeaponProficiency.listMinWidgets = 0
	WeaponProficiency.listMaxWidgets = 0
	WeaponProficiency.offset = 0
	WeaponProficiency.listPool = {}
	WeaponProficiency.listData = {}
end

-- Corpo real do init; init() envolve em pcall para um erro de load nunca
-- derrubar o client (regra do fork; ver game_helper).
local function initReal()
	WeaponProficiency.window = g_ui.displayUI('weapon_proficiency')

	-- [FORK-FIX] ESCONDER PRIMEIRO, procurar filhos depois.
	--
	-- displayUI devolve nil se o .otui nao parsear, e ai a PRIMEIRA busca de
	-- filho estoura -- o init morre com "attempt to index field 'window'" e o
	-- hide() la embaixo nunca roda. O que o displayUI ja tinha criado fica
	-- VISIVEL na tela, inclusive na tela de login, por cima do Enter Game.
	-- Foi exatamente o que aconteceu quando eu quebrei o otui com comentarios
	-- '--', que o OTML nao aceita em nivel de no.
	if not WeaponProficiency.window then
		error("weapon_proficiency.otui nao carregou (displayUI devolveu nil)")
	end
	WeaponProficiency.window:hide()

	WeaponProficiency.displayItemPanel = WeaponProficiency.window:recursiveGetChildById("itemPanel")
	WeaponProficiency.perkPanel = WeaponProficiency.window:recursiveGetChildById("bonusProgressBackground")
	WeaponProficiency.bonusDetailPanel = WeaponProficiency.window:recursiveGetChildById("bonusDetailBackground")
	WeaponProficiency.optionFilter = WeaponProficiency.window:recursiveGetChildById("classFilter")
	WeaponProficiency.starProgressPanel = WeaponProficiency.window:recursiveGetChildById("starsPanelBackground")
	WeaponProficiency.itemListScroll = WeaponProficiency.window:recursiveGetChildById("itemListScroll")
	WeaponProficiency.vocationWarning = WeaponProficiency.window:recursiveGetChildById("vocationWarning")

	-- [FORK-FIX] O modulo original NAO registra botao: no client oficial a janela
	-- abre por outro caminho (barra lateral que este fork nao tem). Sem isto a
	-- funcionalidade existia mas era inalcancavel -- nao havia icone nenhum.
	pcall(function()
		if modules.client_topmenu and modules.client_topmenu.addRightGameToggleButton then
			WeaponProficiency.button = modules.client_topmenu.addRightGameToggleButton(
				'proficiencyButton', tr('Weapon Proficiency'), '/images/topbuttons/proficiency',
				function()
					if not WeaponProficiency.window then return end
					if WeaponProficiency.window:isVisible() then
						WeaponProficiency.window:hide()
						return
					end

					-- [FORK-FIX] Popular a grade ANTES de mostrar.
					--
					-- No cliente oficial a janela chega povoada porque o
					-- caminho e onInspection -> requestOpenWindow ->
					-- onWeaponCategoryChange. Aqui esse caminho e inalcancavel
					-- (requestOpenWindow depende de resposta do servidor), e o
					-- botao so fazia show() -- por isso a janela abria com a
					-- grade toda vazia e "Unknown Item".
					--
					-- O cache de itens e construido no fim de
					-- loadProficiencyJson, disparado por g_things.onLoadDat.
					-- Como o .dat carrega uma unica vez no boot, se isso tiver
					-- acontecido ANTES do init deste mod o cache nunca sobe.
					-- Cobrir as duas ordens custa uma checagem.
					if not next(WeaponProficiency.itemList or {}) then
						local ok, err = pcall(loadProficiencyJson)
						if not ok then
							g_logger.error("[PROF-DBG] loadProficiencyJson ESTOUROU: " .. tostring(err))
						end
					end
					-- MOSTRAR ANTES de popular: onWeaponCategoryChange calcula a
					-- capacidade da lista a partir de itemList:getHeight(), e com
					-- a janela escondida o layout ainda nao tem altura real.
					WeaponProficiency.window:show(true)
					WeaponProficiency.window:focus()

					-- [FORK-FIX] Pedir os dados ao servidor. A acao 1 ("todas as
					-- armas") so era enviada de requestOpenWindow, que neste fork
					-- e inalcancavel (depende de onInspection). Sem ela o
					-- allProficiencyRequested nunca liga, e o pedido POR ITEM em
					-- onItemListFocusChange (proficiency.lua:999) fica atras dessa
					-- mesma condicao -- entao nada era pedido e toda arma
					-- aparecia como nivel 0, com os perks travados.
					pcall(function()
						if g_game.isOnline() and not WeaponProficiency.allProficiencyRequested then
							WeaponProficiency.allProficiencyRequested = true
							g_game.sendWeaponProficiencyAction(1)
						end
					end)

					do
						local filtro = WeaponProficiency.optionFilter
						local opcao = filtro and filtro:getCurrentOption()
						local alvo = opcao and opcao.text or "Weapons: All"
						local ok, err = pcall(function()
							WeaponProficiency:onWeaponCategoryChange(alvo, nil, nil, false, false)
						end)
						g_logger.error("[PROF-DBG] abriu com '" .. tostring(alvo) .. "' ok=" ..
							tostring(ok) .. (ok and "" or (" erro=" .. tostring(err))))
					end
				end)
		end
	end)

	connect(g_game, {
		onInspection = onInspection,
		onGameStart = onGameStart,
		onGameEnd = onGameEnd,
		onWeaponProficiency = onWeaponProficiency,
		onProficiencyNotification = onProficiencyNotification
	})
	connect(g_things, { onLoadDat = loadProficiencyJson })

	-- [FORK-FIX] O .dat carrega UMA vez, no boot. Se isso acontecer antes deste
	-- connect, o onLoadDat ja passou e o cache de itens nunca e construido --
	-- a janela abre para sempre com a grade vazia. Como nao da para reemitir o
	-- evento, checo o estado direto e construo agora.
	if g_things.isDatLoaded and g_things.isDatLoaded() then
		g_logger.error("[PROF-DBG] .dat ja estava carregado no init -- construindo cache agora")
		local ok, err = pcall(loadProficiencyJson)
		if not ok then
			g_logger.error("[PROF-DBG] construcao no init ESTOUROU: " .. tostring(err))
		end
	end
end

function init()
	local ok, err = pcall(initReal)
	if not ok then
		g_logger.error("[game_proficiency] init falhou, modulo desativado: " .. tostring(err))
		pcall(function()
			if WeaponProficiency and WeaponProficiency.window then
				WeaponProficiency.window:destroy()
				WeaponProficiency.window = nil
			end
		end)
	end
end

local function terminateReal()
	disconnect(g_game, {
		onInspection = onInspection,
		onGameStart = onGameStart,
		onGameEnd = onGameEnd,
		onWeaponProficiency = onWeaponProficiency,
		onProficiencyNotification = onProficiencyNotification
	})
	disconnect(g_things, { onLoadDat = loadProficiencyJson })

	if WeaponProficiency.warningWindow then
		pcall(function() WeaponProficiency.warningWindow:destroy() end)
		WeaponProficiency.warningWindow = nil
	end
	if WeaponProficiency.window then
		pcall(function() WeaponProficiency.window:destroy() end)
		WeaponProficiency.window = nil
	end
end

function terminate()
	local ok, err = pcall(terminateReal)
	if not ok then
		g_logger.error("[game_proficiency] terminate falhou: " .. tostring(err))
	end
end

function onGameStart()
	WeaponProficiency.allProficiencyRequested = false
	WeaponProficiency.saveWeaponMissing = false
	WeaponProficiency.firstItemRequested = nil
end

function onGameEnd()
	WeaponProficiency.window:hide()
	WeaponProficiency:reset()

	if WeaponProficiency.warningWindow then
		WeaponProficiency:destroy()
		WeaponProficiency.warningWindow = nil
	end
	g_client.setInputLockWidget(nil)
end

function loadProficiencyJson()
	g_logger.error("[PROF-DBG] loadProficiencyJson chamado")
	ProficiencyData:loadProficiencyJson()
	local chave = WeaponStringToCategory and WeaponStringToCategory["Weapons: All"]
	g_logger.error("[PROF-DBG] loadProficiencyJson terminou | chaveTodas=" .. tostring(chave) ..
		" preenchida=" .. tostring(WeaponProficiency.itemList and chave and
			WeaponProficiency.itemList[chave] ~= nil))
end

function show()
	WeaponProficiency.window:show(true)
	WeaponProficiency.window:raise()
	WeaponProficiency.window:focus()
end

function hide()
	WeaponProficiency.window:hide()
end

function getUnknownMarketCategory(itemType)
	return UnknownCategories[itemType:getWeaponType()]
end

function sortWeaponProficiency(marketCategory)
	local itemList = WeaponProficiency.itemList[marketCategory]
	if not itemList then return end

	table.sort(itemList, function(a, b)
		local idA, idB = a.marketData.showAs, b.marketData.showAs

		local expA = WeaponProficiency.cacheList[idA] and WeaponProficiency.cacheList[idA].exp or 0
		local expB = WeaponProficiency.cacheList[idB] and WeaponProficiency.cacheList[idB].exp or 0

		if expA == expB then
			return a.marketData.name:lower() < b.marketData.name:lower()
		end
		return expA > expB
	end)
end

function requestOpenWindow(redirectItem)
	local category = "Weapons: All"
	local targetItemId = nil
	local leftSlotItem = modules.game_inventory and modules.game_inventory.getLeftSlotItem
		and modules.game_inventory.getLeftSlotItem() or nil

	if leftSlotItem then
		category = WeaponCategoryToString[getUnknownMarketCategory(leftSlotItem)]
		targetItemId = leftSlotItem:getId()
	end

	if redirectItem then
		category = WeaponCategoryToString[getUnknownMarketCategory(redirectItem)]
		targetItemId = redirectItem:getId()
	end

	if WeaponProficiency.firstItemRequested then
		category =  WeaponCategoryToString[getUnknownMarketCategory(WeaponProficiency.firstItemRequested)]
		targetItemId = WeaponProficiency.firstItemRequested:getId()
		WeaponProficiency.firstItemRequested = nil
	end

	if not WeaponProficiency.allProficiencyRequested then
		g_game.sendWeaponProficiencyAction(1) -- request all weapons
		WeaponProficiency.firstItemRequested = redirectItem
	end

	local focusFirstChild = false
	local focusVocation = (category ~= "Weapons: All")
	if not focusVocation then
		focusFirstChild = true
		sortWeaponProficiency(MarketCategory.WeaponsAll)
	end

	WeaponProficiency.filters["vocButton"] = focusVocation 
	WeaponProficiency.window:recursiveGetChildById("vocButton"):setChecked(focusVocation, true)

	WeaponProficiency:onClearSearch(true)
	WeaponProficiency:onWeaponCategoryChange(category, nil, targetItemId, focusFirstChild)

	if WeaponProficiency.allProficiencyRequested then
		g_client.setInputLockWidget(WeaponProficiency.window)
		show()
	end
end

function onInspection(inspectType, itemName, item, descriptions)
	if inspectType ~= 2 then
		return
	end

	local infoWidget = WeaponProficiency.window:recursiveGetChildById("infoWidget")
	local text = itemName
	for _, data in pairs(descriptions) do
		text = text .. string.format("\n%s: %s", data.detail, wrapTextByWords(data.description, 52))
	end

	if not WeaponProficiency.allProficiencyRequested then
		WeaponProficiency.allProficiencyRequested = true
		requestOpenWindow()
	end

	infoWidget:setTooltip(text)
end

function onWeaponProficiency(itemId, experience, playerLevel, perks, marketCategory)
	WeaponProficiency.cacheList[itemId] = { exp = experience, perks = perks }
	WeaponProficiency.effectiveLevel = playerLevel
	sortWeaponProficiency(marketCategory)
	WeaponProficiency:onUpdateSelectedProficiency(itemId)
end

function onProficiencyNotification(itemId, experience, hasUnnusedPerk, thingType)
	local itemCache = WeaponProficiency.cacheList[itemId]
	if not itemCache then
		WeaponProficiency.cacheList[itemId] = { exp = experience, perks = {} }
	else
		if experience > 0 then
			itemCache.exp = experience
		end
	end

	sortWeaponProficiency(thingType:getMarketData().category)
	-- game_topbar.onUpdateProficiencyData e do client oficial; guardado para nao
	-- estourar se o topbar deste fork nao expor o hook.
	if modules.game_topbar and modules.game_topbar.onUpdateProficiencyData then
		modules.game_topbar.onUpdateProficiencyData(WeaponProficiency.cacheList[itemId], hasUnnusedPerk, thingType)
	end
end

---------------------------
----- Local Functions -----
---------------------------
local function canChangeWeaponPerks()
	local player = g_game.getLocalPlayer()
	if not player or not g_game.isOnline() then
		return false
	end
	return player:isInProtectionZone()
end

local function isMasteryAchieved(targetItem)
	if not targetItem then
		return false
	end
	
	local maxExperience = ProficiencyData:getMaxExperience(ProficiencyData:getPerkLaneCount(targetItem:getProficiencyId()), targetItem)
	local weaponEntry = WeaponProficiency.cacheList[targetItem:getId()]
	local currentExperience = weaponEntry and weaponEntry.exp or 0

	return currentExperience >= maxExperience
end

local function enableBonusIcon(bonusIcon, iconGrey, hightLightWidget, borderWidget, bonusDescWidget, bonusTooltip, augmentIconDarker, perkData)
	if bonusIcon.blocked or bonusIcon.active or bonusIcon.locked then
		return true
	end

	local visible = not iconGrey:isVisible()

	iconGrey:setVisible(false)
	hightLightWidget:setVisible(true)
	borderWidget:setImageSource("/images/game/proficiency/border-weaponmasterytreeicons-active")

	bonusDescWidget:setImageSource("")
	bonusDescWidget:setText(bonusTooltip)
	if bonusDescWidget:getWrappedLinesCount() > 4 then
		bonusDescWidget:setText(short_text(bonusTooltip, 57))
		bonusDescWidget:setTooltip(bonusTooltip)
	end

	if perkData.Type == PERK_SPELL_AUGMENT then
		augmentIconDarker:setVisible(false)
	end

	bonusIcon.active = true
end

local function disableBonusIcon(iconGrey, hightLightWidget, borderWidget, bonusDescWidget, augmentIconDarker, perkData)
	iconGrey:setVisible(true)
	iconGrey:setOpacity(1)
	hightLightWidget:setVisible(false)
	borderWidget:setImageSource("/images/game/proficiency/border-weaponmasterytreeicons-inactive")

	bonusDescWidget:setImageSource("/images/game/proficiency/icon-lock-grey")
	bonusDescWidget:setText("")
	bonusDescWidget:removeTooltip()

	if perkData.Type == PERK_SPELL_AUGMENT then
		augmentIconDarker:setVisible(true)
		augmentIconDarker:setOpacity(1)
	end
end

local function disableOtherBonusIcons(currentPerkPanel, currentBonusIcon)
	for i = 0, 2 do
		local bonusIcon = currentPerkPanel:getChildById("bonusIcon" .. i)
		if bonusIcon and bonusIcon ~= currentBonusIcon and bonusIcon.active then
			bonusIcon.blocked = false
			bonusIcon.active = false
			local iconGrey = bonusIcon:getChildById("icon-grey")
			local hightLightWidget = bonusIcon:getChildById("highlight")
			local borderWidget = bonusIcon:getChildById("border")
			local augmentIconDarker = bonusIcon:getChildById("iconPerks-grey")
			local augmentIcon = bonusIcon:getChildById("iconPerks")

			iconGrey:setVisible(true)
			iconGrey:setOpacity(1)
			hightLightWidget:setVisible(false)
			borderWidget:setImageSource("/images/game/proficiency/border-weaponmasterytreeicons-inactive")
			if augmentIcon:isVisible() then
				augmentIconDarker:setVisible(true)
				augmentIconDarker:setOpacity(1)
			end
		end
	end
end

local function updatePercentWidgets(child, currentExperience, _index, itemType)
	if not child then
		return
	end

	local percentWidget = child:getChildById("bonusSelectProgress")
	local starWidget = WeaponProficiency.starProgressPanel:getChildById("starWidget" .. _index)
	local starProgress = starWidget:getChildById("starProgress")

	local percent = ProficiencyData:getLevelPercent(currentExperience, _index, itemType)
	local maxLevelExperience = ProficiencyData:getMaxExperienceByLevel(_index, itemType)

	percentWidget:setPercent(percent)
	starProgress:setPercent(percent)
	starProgress:setTooltip(string.format("%s / %s", comma_value(currentExperience), comma_value(maxLevelExperience)))

	if percent >= 100 then
		local iconTypo = isMasteryAchieved(itemType) and "gold" or "silver"
		starWidget:getChildById("star"):setImageSource(string.format("/images/store/icon-star-%s", iconTypo))
		for _, widget in pairs(child.currentPerkPanel:getChildren()) do
			widget.blocked = false
		end
	end
end

local function checkSortOptions(itemData)
	local player = g_game.getLocalPlayer()
	if not player then
		return false
	end

	local playerLevel = WeaponProficiency.effectiveLevel > 0 and WeaponProficiency.effectiveLevel or player:getLevel()
	local playerVocation = translateWheelVocation(player:getVocation())

	if WeaponProficiency.filters["levelButton"] then
		if itemData.marketData.requiredLevel > playerLevel then
			return false
		end
	end

	if WeaponProficiency.filters["vocButton"] then
		local itemVocation = itemData.marketData.restrictVocationList
		if #itemVocation > 0 and not table.contains(itemVocation, playerVocation) then
			return false
		end
	end

	if WeaponProficiency.filters["oneButton"] then
		if itemData.thingType:getClothSlot() ~= 6 then
			return false
		end
	end

	if WeaponProficiency.filters["twoButton"] then
		if itemData.thingType:getClothSlot() ~= 0 then
			return false
		end
	end
	return true
end

local function setupPerkIconGrey(perkData, iconSource, iconClip, iconGrey, augmentIconNormal, augmentIconDarker)
	if perkData.Type == PERK_SPELL_AUGMENT then
		iconGrey:setImageSource(string.format("%s-off", iconSource))
		iconGrey:setImageClip(string.format("%s 64 64", iconClip))
		local augmentIconClip = ProficiencyData:getAugmentIconClip(perkData)
		augmentIconNormal:setVisible(true)
		augmentIconDarker:setVisible(true)
		augmentIconNormal:setImageClip(string.format("%s 32 32", augmentIconClip))
		local x = tonumber(augmentIconClip:match("^(%d+)")) or 0
		augmentIconDarker:setImageClip(string.format("%d 32 32 32", x))
	else
		local x = tonumber(iconClip:match("^(%d+)")) or 0
		iconGrey:setImageSource(iconSource)
		iconGrey:setImageClip(string.format("%d 64 64 64", x))
	end
end

local function createHoverHandler(bonusIcon, iconGrey, augmentIconDarker)
	return function(widget, hovered)
		if not bonusIcon.active and not bonusIcon.locked and not bonusIcon.blocked then
			local opacity = hovered and 0.5 or 1
			iconGrey:setOpacity(opacity)
			augmentIconDarker:setOpacity(opacity)
		end
		g_tooltip.onWidgetHoverChange(widget, hovered)
	end
end

local function createClickHandler(bonusIcon, currentPerkPanel, bonusDetail, hightLightWidget, borderWidget, iconGrey, augmentIconDarker, bonusTooltip, perkData, itemId)
	return function()
		if bonusIcon.blocked or bonusIcon.active or bonusIcon.locked then return end
		disableOtherBonusIcons(currentPerkPanel, bonusIcon)
		enableBonusIcon(bonusIcon, iconGrey, hightLightWidget, borderWidget, bonusDetail:recursiveGetChildById("bonusName"), bonusTooltip, augmentIconDarker, perkData)
		WeaponProficiency:checkPerksMatch(itemId)
	end
end

----------------------------
------ Core Functions ------
----------------------------
function WeaponProficiency:reset()
	self.cacheList = {}
	self.allProficiencyRequested = false
end

function WeaponProficiency:updateMainButtons(currentData)
	local enableReset = canChangeWeaponPerks() and table.size(currentData.perks) > 0
	local resetButton = self.window:getChildById("reset")
	local applyButton = self.window:getChildById("apply")
	local okButton = self.window:getChildById("ok")
	local closeButton = self.window:getChildById("close")

	resetButton:setOn(enableReset)
	applyButton:setOn(false)
	okButton:setOn(false)

	local resetTooltip = "Reset your perks"
	if not canChangeWeaponPerks() then
		resetTooltip = "You can only reset your perks in a protection zone."
	elseif table.empty(currentData.perks) then
		resetTooltip = "You don't have any perks to reset."
	end

	resetButton:setTooltip(resetTooltip)
	applyButton:setTooltip("No changes have been made to your perks.")
	closeButton:setText("Close")
end

function WeaponProficiency:createItemCache()
	g_logger.error("[PROF-DBG] createItemCache inicio | WeaponsAll=" ..
		tostring(MarketCategory and MarketCategory.WeaponsAll) ..
		" window=" .. tostring(self.window ~= nil))
	self.itemList[MarketCategory.WeaponsAll] = {}
	for _, v in pairs(self.ItemCategory) do
		self.itemList[v] = {}
	end

	local types = g_things.getProficiencyThings()
	local itemList = self.window:recursiveGetChildById("itemList")
	for index, itemType in pairs(types) do
		local item = Item.create(itemType:getId())
		local marketData = itemType:getMarketData()

		if not table.empty(marketData) then
			if self.itemList[marketData.category] == nil then
				marketData.category = getUnknownMarketCategory(itemType)
				marketData.showAs = itemType:getId()
			end

			item:setId(marketData.showAs)
			if string.empty(marketData.name) then
				marketData.name = g_things.getCyclopediaItemName(itemType:getId())
			end

			local marketItem = { displayItem = item, thingType = itemType, marketData = marketData }
			table.insert(self.itemList[marketData.category], marketItem)
			table.insert(self.itemList[MarketCategory.WeaponsAll], marketItem)
		end
	end

	do
		local resumo = ""
		for k, v in pairs(self.itemList) do resumo = resumo .. k .. "=" .. #v .. " " end
		g_logger.error("[PROF-DBG] createItemCache fim | " .. resumo)
	end

	local function sortByName(a, b)
		local nameA = a.marketData.name:lower()
		local nameB = b.marketData.name:lower()
		return nameA < nameB
	end

	for _, v in pairs(self.itemList) do
		table.sort(v, sortByName)
	end
end

function WeaponProficiency:onItemListValueChange(scroll, value, delta)
	if value == self.oldScrollValue then
		return
	end

	self.oldScrollValue = value
	local itemListWidget = self.window:recursiveGetChildById("itemList")

	-- Special case with half visible lines
	if #self.listData > 30 and #self.listData <= 35 then
    	itemListWidget:setVirtualOffset({x = 0, y = (delta > 0 and 8 or 0)})
		return true
	end

    local itemsPerRow = 5
    local rowsVisible = 8
    local itemsVisible = itemsPerRow * rowsVisible
    local totalItems = #self.listData

    local startLabel = (value * itemsPerRow) + 1
    local endLabel = startLabel + itemsVisible - 1

    local currentWidgetIndex = startLabel

    self.offset = self.offset + ((value % 5) * 2)

    if self.offset > 64 or value == 0 then
        self.offset = 0
    end

    if endLabel >= totalItems then
        self.offset = 7
    end

    itemListWidget:setVirtualOffset({x = 0, y = self.offset})

	local currentItem = self.displayItemPanel:getChildById("item"):getItem()

    for k, widget in pairs(itemListWidget:getChildren()) do
        -- Refatorado sem goto/continue (Lua 5.1). O caminho de "skip"
        -- (indice alem do total ou entry nil) apenas esconde o widget e NAO
        -- incrementa currentWidgetIndex -- identico ao original.
        local entry = nil
        if currentWidgetIndex <= totalItems then
            entry = self.listData[currentWidgetIndex]
        end

        if not entry then
            widget:setVisible(false)
        else
            widget:getChildById("item"):setItem(entry.displayItem)
            widget:setTooltip(entry.marketData.name)
            widget.cache = entry

            widget:setVisible(true)

            if widget:isFocused() then
                itemListWidget:focusChild(nil, MouseFocusReason, false, true)
            end

            if currentItem and currentItem:getId() == entry.marketData.showAs then
                itemListWidget:focusChild(widget, MouseFocusReason, false, true)
            end

            -- Check experience/stars
            local cacheEntry = self.cacheList[entry.marketData.showAs] or nil
            local weaponLevel = ProficiencyData:getCurrentLevelByExp(entry.displayItem, (cacheEntry and cacheEntry.exp or 0))
            local starPanel = widget:getChildById("starsBackground")

            local mastery = isMasteryAchieved(entry.displayItem)
            starPanel:destroyChildren()
            if weaponLevel > 0 then
                for i = 1, weaponLevel do
                    local _star = g_ui.createWidget("MiniStar", starPanel)
                    if mastery then
                        _star:setImageSource("/images/game/proficiency/icon-star-tiny-gold")
                    end
                end
            end

            currentWidgetIndex = currentWidgetIndex + 1
        end
    end
end

function WeaponProficiency:onWeaponCategoryChange(selected, searchText, targetItemId, focusFirstChild, fromOptionChange)
	local weaponCategory = WeaponStringToCategory[selected]
	if not weaponCategory then
		return
	end

	sortWeaponProficiency(weaponCategory)

	-- Update current filter without propagation
	self.optionFilter:setCurrentOption(selected, true)
	
	local targetWidget = nil
	local itemListWidget = self.window:recursiveGetChildById("itemList")
	local currentItem = self.displayItemPanel:getChildById("item"):getItem()

	itemListWidget.onChildFocusChange = nil

	self.listCapacity = ((math.floor(itemListWidget:getHeight() / self.listWidgetHeight)) + 2) * 5
    self.listMinWidgets = 0
	self.oldScrollValue = 0
    self.listPool = {}
    self.listData = {}

	-- [FORK-FIX] Guarda de nil: itemList so e preenchido por createItemCache, que
	-- roda no fim de loadProficiencyJson, disparado por g_things.onLoadDat. Se o
	-- json faltar, o decode falhar, ou o .dat carregar antes do mod conectar,
	-- esta chave e nil e o pairs() abaixo derruba a janela inteira.
	local itensDaCategoria = self.itemList[weaponCategory]
	if not itensDaCategoria then
		g_logger.error("[PROFICIENCY] itemList vazio na categoria " ..
			tostring(weaponCategory) .. " -- cache de itens nao construido " ..
			"(json ausente, ou onLoadDat antes do init do mod)")
		return
	end

	-- Generate the filtred list (refatorado sem goto/continue -- Lua 5.1)
	for _, data in pairs(itensDaCategoria) do
		local skip = not checkSortOptions(data)
		if not skip and searchText and not string.empty(searchText)
			and not matchText(searchText:lower(), data.marketData.name:lower()) then
			skip = true
		end

		if not skip then
			table.insert(self.listData, data)
		end
	end

	local currentIndex = 0
	for _, data in pairs(self.listData) do
		if #self.listPool >= self.listCapacity then
            break
        end

		-- Refatorado sem goto/continue (Lua 5.1). Caminho de skip nao
		-- incrementa currentIndex nem insere no pool -- identico ao original.
		local widget = itemListWidget:recursiveGetChildById("widget_" .. currentIndex)
		local skip = (not widget) or (not checkSortOptions(data))
		if not skip and searchText and not string.empty(searchText)
			and not matchText(searchText:lower(), data.marketData.name:lower()) then
			skip = true
		end

		if not skip then
			widget:getChildById("item"):setItem(data.displayItem)
			widget:setVisible(true)
			widget:setTooltip(data.marketData.name)
			widget.cache = data

			if not targetWidget then
				if targetItemId and targetItemId == data.marketData.showAs then
					targetWidget = widget
				elseif fromOptionChange and not focusFirstChild and currentItem and currentItem:getId() == data.marketData.showAs then
					targetWidget = widget
				end
			end

			-- Check experience/stars
			local cacheEntry = self.cacheList[data.marketData.showAs] or nil
			local weaponLevel = ProficiencyData:getCurrentLevelByExp(data.displayItem, (cacheEntry and cacheEntry.exp or 0)) -- missing vocation
			local starPanel = widget:getChildById("starsBackground")

			starPanel:destroyChildren()
			local mastery = isMasteryAchieved(data.displayItem)
			if weaponLevel > 0 then
				for i = 1, weaponLevel do
					local _star = g_ui.createWidget("MiniStar", starPanel)
					if mastery then
						_star:setImageSource("/images/game/proficiency/icon-star-tiny-gold")
					end
				end
			end

			currentIndex = currentIndex + 1
			table.insert(self.listPool, widget)
		end
	end

	for i = currentIndex, self.listCapacity do
        local widget = itemListWidget:recursiveGetChildById("widget_" .. i)
        if widget then
            widget:setVisible(false)
        end
    end

	-- [PROF-DBG] Os quatro numeros que decidem se a grade aparece. Tudo antes
	-- daqui ja foi provado OK pelo log (cache com 639 itens, chave casando,
	-- onWeaponCategoryChange retornando ok=true) e a grade continua vazia --
	-- entao o que falha esta ENTRE ter o dado e desenhar o item.
	do
		local primeiro = self.listData[1]
		local w0 = itemListWidget:recursiveGetChildById("widget_0")
		g_logger.error(string.format(
			"[PROF-DBG] montagem: listData=%d capacidade=%d pool=%d widget_0=%s | 1o: nome=%s showAs=%s id=%s",
			#self.listData, self.listCapacity, #self.listPool, tostring(w0 ~= nil),
			primeiro and tostring(primeiro.marketData.name) or "-",
			primeiro and tostring(primeiro.marketData.showAs) or "-",
			primeiro and primeiro.displayItem and tostring(primeiro.displayItem:getId()) or "-"))
	end

	self.listMaxWidgets = math.ceil((#self.listData / 5) - 7)
	local specialListSize = false
	if #self.listData > 30 and #self.listData <= 35 then
		self.listMaxWidgets = 1
		specialListSize = true
	end

    self.itemListScroll:setValue(0)
    self.itemListScroll:setMinimum(self.listMinWidgets)
    self.itemListScroll:setMaximum(math.max(0, self.listMaxWidgets))
    self.itemListScroll.onValueChange = function(list, value, delta) self:onItemListValueChange(list, value, delta) end

	self.itemListScroll:setVisibleItems(specialListSize and 9 or math.min(#self.listData, 45))
    self.itemListScroll:setVirtualChilds(specialListSize and 10 or #self.listData)
	
	itemListWidget:setVirtualOffset({x = 0, y = 0})

	itemListWidget.onChildFocusChange = function(_, a)
		-- [FORK-FIX] 'a' e nil quando o foco e LIMPO -- e a propria funcao faz
		-- isso 5 linhas abaixo, com focusChild(nil, ...). Sem a guarda o handler
		-- estoura ("attempt to index local 'a' (a nil value)", proficiency.lua:942
		-- no log) e leva junto onItemListFocusChange, que e QUEM PEDE os dados do
		-- item ao servidor. Por isso clicar numa arma nao trazia nada.
		if not a or not a.cache then return end
		WeaponProficiency:onItemListFocusChange(a.cache)
	end

	if targetWidget or focusFirstChild then
		itemListWidget:focusChild(targetWidget or itemListWidget:getFirstChild(), MouseFocusReason, true)
	else
		itemListWidget:focusChild(nil, MouseFocusReason, false, true)
	end

	-- Widget not found/visible lets force the selection
	if targetItemId and not targetWidget then
		for _, data in pairs(self.itemList[weaponCategory]) do
			if targetItemId == data.marketData.showAs then
				self:onItemListFocusChange(data)
				break
			end
		end
	end
end

function WeaponProficiency:onItemListFocusChange(selectedCache)
	if not selectedCache or not g_game.isOnline() then return end

	local displayPanel = self.displayItemPanel:getChildById("item")
	local oldItem = displayPanel:getItem()

	-- Display a warning message to save changes
	if self.saveWeaponMissing and oldItem then
		self:onCloseMessage(false, oldItem, function() self:onItemListFocusChange(selectedCache) end)
		return
	end

	local displayItem = selectedCache.displayItem
	local displayItemId = displayItem:getId()
	displayPanel:setItem(displayItem)
	self.displayItemPanel:getChildById("itemNameTitle"):setText(selectedCache.marketData.name)

	self.perkPanel:destroyChildren()
	self.bonusDetailPanel:destroyChildren()
	self.starProgressPanel:destroyChildren()

	-- Vocation warning label
	local player = g_game.getLocalPlayer()
	local itemVocation = selectedCache.marketData.restrictVocationList
	local playerVocation = translateWheelVocation(player:getVocation())
	local playerLevel = WeaponProficiency.effectiveLevel > 0 and WeaponProficiency.effectiveLevel or player:getLevel()
	local showVocationWarning = (#itemVocation > 0 and not table.contains(itemVocation, playerVocation)) or playerLevel < selectedCache.marketData.requiredLevel
	self.vocationWarning:setVisible(showVocationWarning)

	local currentData = self.cacheList[displayItemId] or {exp = 0, perks = {}}
	self.cacheList[displayItemId] = currentData

	g_game.doThing(false)
	g_game.sendInspectionObject(4, displayItemId, 0)
	g_game.doThing(true)

	if self.allProficiencyRequested then
		g_game.doThing(false)
		g_game.sendWeaponProficiencyAction(0, displayItemId)
		g_game.doThing(true)
	end

	local proficiencyId = displayItem:getProficiencyId()
	local profEntry = ProficiencyData:getContentById(proficiencyId)
	if not profEntry then return end

	self:updateExperienceProgress(currentData.exp, #profEntry.Levels, displayItem)

	for i, levelData in ipairs(profEntry.Levels) do
		local widget = g_ui.createWidget("BonusSelectPanel", self.perkPanel)
		local bonusDetail = g_ui.createWidget("BonusDetailPanel", self.bonusDetailPanel, "bonusDetail_" .. i)
		local starDetail = g_ui.createWidget("StarWidget", self.starProgressPanel)
		starDetail:setId("starWidget" .. i)
		widget:getChildById("bonusSelectProgress"):setPercent(0)

		local currentPerkPanel = self.perkPanelsName[#levelData.Perks] and widget:getChildById(self.perkPanelsName[#levelData.Perks])
		if currentPerkPanel then
			currentPerkPanel:setVisible(true)
			widget.currentPerkPanel = currentPerkPanel
		end

		local widgetIsBlocked = not canChangeWeaponPerks() and currentData.perks[i - 1]
		for index, perkData in ipairs(levelData.Perks) do
			local bonusIcon = currentPerkPanel:getChildById(string.format("bonusIcon%s", index - 1))
			local icon = bonusIcon:getChildById("icon")
			local iconGrey = bonusIcon:getChildById("icon-grey")
			local borderWidget = bonusIcon:getChildById("border")
			local hightLightWidget = bonusIcon:getChildById("highlight")
			local augmentIconNormal = bonusIcon:getChildById("iconPerks")
			local augmentIconDarker = bonusIcon:getChildById("iconPerks-grey")

			local iconSource, iconClip = ProficiencyData:getImageSourceAndClip(perkData)
			local bonusName, bonusTooltip = ProficiencyData:getBonusNameAndTooltip(perkData)

			bonusIcon:setTooltip(string.format("%s\n\n%s", bonusName, bonusTooltip))
			bonusIcon.blocked, bonusIcon.locked, bonusIcon.active = true, false, false
			bonusIcon.perkData = perkData

			icon:setImageSource(iconSource)
			icon:setImageClip(string.format("%s 64 64", iconClip))

			-- Setup icon grey and augment
			setupPerkIconGrey(perkData, iconSource, iconClip, iconGrey, augmentIconNormal, augmentIconDarker)

			if currentData.perks[i - 1] == index - 1 then
				bonusIcon.blocked = false
				enableBonusIcon(bonusIcon, iconGrey, hightLightWidget, borderWidget, bonusDetail:recursiveGetChildById("bonusName"), bonusTooltip, augmentIconDarker, perkData)
			end

			if widgetIsBlocked then
				bonusIcon:getChildById("locked-perk"):setVisible(true)
				bonusIcon.locked = true
			end

			bonusIcon.onHoverChange = createHoverHandler(bonusIcon, iconGrey, augmentIconDarker)
			bonusIcon.onClick = createClickHandler(bonusIcon, currentPerkPanel, bonusDetail, hightLightWidget, borderWidget, iconGrey, augmentIconDarker, bonusTooltip, perkData, displayItemId)
		end

		updatePercentWidgets(widget, currentData.exp, i, displayItem)
	end
end

function WeaponProficiency:onUpdateSelectedProficiency(itemId)
	local currentItem = self.displayItemPanel:getChildById("item"):getItem()
	if not currentItem or currentItem:getId() ~= itemId then
		return
	end

	local currentData = self.cacheList[itemId] or {exp = 0, perks = {}}
	local experience = currentData.exp
	self:updateExperienceProgress(experience, #self.perkPanel:getChildren(), currentItem)

	-- Setup window buttons
	self:updateMainButtons(currentData)

	do
		local resumo = ""
		for i, child in ipairs(self.perkPanel:getChildren()) do
			resumo = resumo .. "lane" .. (i-1) .. "=" ..
				#child.currentPerkPanel:getChildren() .. "icones "
		end
		local guardados = ""
		for k, v in pairs(currentData.perks or {}) do
			guardados = guardados .. k .. "->" .. v .. " "
		end
		g_logger.error("[PROF-DBG] painel: " .. resumo .. "| servidor guardou: " ..
			(guardados == "" and "nada" or guardados))
	end

	for i, child in ipairs(self.perkPanel:getChildren()) do
		updatePercentWidgets(child, experience, i, currentItem)

		local widgetIsBlocked = not canChangeWeaponPerks() and currentData.perks[i - 1]
		for index, widget in pairs(child.currentPerkPanel:getChildren()) do
			
			if widgetIsBlocked then
				widget:getChildById("locked-perk"):setVisible(true)
				widget.locked = true
			end

			if currentData.perks[i - 1] == index - 1 then
				widget.blocked = false
				widget.locked = false

				local iconGrey = widget:getChildById("icon-grey")
				local borderWidget = widget:getChildById("border")
				local hightLightWidget = widget:getChildById("highlight")
				local augmentIconDarker = widget:getChildById("iconPerks-grey")
				local bonusDetail = self.bonusDetailPanel:getChildById("bonusDetail_" .. i)
				local _, bonusTooltip = ProficiencyData:getBonusNameAndTooltip(widget.perkData)

				enableBonusIcon(widget, iconGrey, hightLightWidget, borderWidget, bonusDetail:recursiveGetChildById("bonusName"), bonusTooltip, augmentIconDarker, widget.perkData)
			end
		end
	end
end

function WeaponProficiency:updateExperienceProgress(currentExp, levelsCount, displayItem)
	local experienceWidget = self.window:recursiveGetChildById("progressDescription")
	local experienceLeftWidget = self.window:recursiveGetChildById("nextLevelDescription")
	local totalProgressWidget = self.window:recursiveGetChildById("proficiencyProgress")

	local currentCeilExperience = ProficiencyData:getCurrentCeilExperience(currentExp, displayItem)
	local maxExperience = ProficiencyData:getMaxExperience(levelsCount, displayItem)
	local masteryAchieved = currentExp >= maxExperience

	experienceWidget:setText(string.format("%s / %s", comma_value(currentExp), comma_value(currentCeilExperience)))
	
	self:updateItemAddons(currentExp, displayItem, masteryAchieved)

	if masteryAchieved then
		experienceLeftWidget:setText("Mastery achieved")
	else
		experienceLeftWidget:setText(string.format("%s XP for next level", comma_value(currentCeilExperience - currentExp)))
	end

	totalProgressWidget:setPercent(ProficiencyData:getTotalPercent(currentExp, levelsCount, displayItem))
	totalProgressWidget:setTooltip(string.format("%s / %s", comma_value(currentExp), comma_value(maxExperience)))
end

function WeaponProficiency:updateItemAddons(currentExp, displayItem, masteryAchieved)
	local weaponLevel = math.min(7, ProficiencyData:getCurrentLevelByExp(displayItem, currentExp))
	local iconLevelWidget = self.window:recursiveGetChildById("iconMasteryLevel")
	local weaponLevelWidget = self.window:recursiveGetChildById("itemMasteryLevel")

	iconLevelWidget:setImageSource("/images/game/proficiency/icon-masterylevel-" .. weaponLevel)
	weaponLevelWidget:setVisible(weaponLevel > 0)
	if weaponLevel > 0 then
		local color = masteryAchieved and "gold" or "silver"
		weaponLevelWidget:setImageSource(string.format("/images/game/proficiency/icon-masterylevel-%d-%s", weaponLevel, color))
	end
end

function WeaponProficiency:toggleFilterOption(filter)
	local filterId = filter:getId()
	local oneHandButton = self.window:recursiveGetChildById("oneButton")
	local twoHandButton = self.window:recursiveGetChildById("twoButton")

	if filterId == "oneButton" then
		if twoHandButton:isChecked() then
			twoHandButton:setChecked(false, true) -- (true) ignore lua call
			self.filters["twoButton"] = false
		end
	elseif filterId == "twoButton" then
		if oneHandButton:isChecked() then
			oneHandButton:setChecked(false, true)  -- (true) ignore lua call
			self.filters["oneButton"] = false
		end
	end

	self.filters[filterId] = not filter:isChecked()
	filter:setChecked(not filter:isChecked())

	self:onWeaponCategoryChange(self.optionFilter:getCurrentOption().text)
end

function WeaponProficiency:onSearchTextChange(text)
	local currentCategory = self.optionFilter:getCurrentOption().text
	self:onWeaponCategoryChange(currentCategory, text)
end

function WeaponProficiency:onClearSearch()
	local searchField = self.window:recursiveGetChildById("searchText")
	if not string.empty(searchField:getText()) then
		searchField:clearText()
	end
end

function WeaponProficiency:onApplyChanges(button, targetItem)
	if button and not button:isOn() then return end

	local currentItem = self.displayItemPanel:getChildById("item"):getItem()
	if targetItem then
		currentItem = targetItem
	end

	if not currentItem then
		return
	end

	local toSend = {}
	for i, child in ipairs(self.perkPanel:getChildren()) do
		for k, v in pairs(child.currentPerkPanel:getChildren()) do
			if not v.blocked and v.active then 
				toSend[i - 1] = k - 1
			end
		end
	end

	if table.empty(toSend) then
		g_game.sendWeaponProficiencyAction(2, currentItem:getId())
		self.cacheList[currentItem:getId()].perks = {}
	else
		g_game.sendWeaponProficiencyApply(currentItem:getId(), toSend)
	end

	self.window:getChildById("apply"):setOn(false)
	self.window:getChildById("ok"):setOn(false)
	self.window:getChildById("close"):setText("Close")
	self.saveWeaponMissing = false
end

function WeaponProficiency:onResetWeapon(button)
	if not canChangeWeaponPerks() or not button:isOn() then
		return
	end

	local currentItem = self.displayItemPanel:getChildById("item"):getItem()
	if not currentItem then
		return
	end

	local applyButton = self.window:getChildById("apply")
	local okButton = self.window:getChildById("ok")
	local closeButton = self.window:getChildById("close")
	local weaponEntry = self.cacheList[currentItem:getId()] or {}
	local perksSize = table.size(weaponEntry.perks)

	button:setOn(false)
	applyButton:setOn(perksSize > 0)
	okButton:setOn(perksSize > 0)

	button:setTooltip("You don't have any perks to reset.")

	if perksSize > 0 then
		local text = "Apply changes to your perks"
		applyButton:setTooltip(text)
		okButton:setTooltip(text)
		closeButton:setText("Cancel")
		self.saveWeaponMissing = true
	else
		local text = "No changes have been made to your perks."
		applyButton:setTooltip(text)
		okButton:setTooltip(text)
		closeButton:setText("Close")
	end

	-- Limpar as informa�oes
	for i, child in ipairs(self.perkPanel:getChildren()) do
		local bonusDetail = self.bonusDetailPanel:getChildById("bonusDetail_" .. i)

		for index, widget in pairs(child.currentPerkPanel:getChildren()) do
			widget:getChildById("locked-perk"):setVisible(false)

			if widget.active then
				widget.blocked = false
				widget.locked = false
				widget.active = false

				local iconGrey = widget:getChildById("icon-grey")
				local borderWidget = widget:getChildById("border")
				local hightLightWidget = widget:getChildById("highlight")
				local augmentIconDarker = widget:getChildById("iconPerks-grey")

				disableBonusIcon(iconGrey, hightLightWidget, borderWidget, bonusDetail:recursiveGetChildById("bonusName"), augmentIconDarker, widget.perkData)
			end
		end
	end
end

function WeaponProficiency:onCloseWindow(button)
	if button:getText() == "Close" then
		hide()
		g_client.setInputLockWidget(nil)
		return true
	end

	self:onCloseMessage(true)
end

function WeaponProficiency:onCloseMessage(userClosingWindow, targetItem, callbackFunction)
	if self.warningWindow then
		self.warningWindow:destroy()
	end

	self.window:hide()
	g_client.setInputLockWidget(nil)

	local noButton = function()
		if self.warningWindow then
			self.warningWindow:destroy()
			self.warningWindow = nil
		end
		self.saveWeaponMissing = false

		if not userClosingWindow then
			self.window:show()
			g_client.setInputLockWidget(self.window)
			if callbackFunction then
				callbackFunction()
			end
		else
			-- Devolver foco ao chat. getConsole()/m_interface sao do client
			-- oficial; guardado (cosmetico) para nao estourar neste fork.
			if modules.game_console and modules.game_console.getConsole then
				local console = modules.game_console.getConsole()
				if console then console:focus() end
			end
			if m_interface and m_interface.getRootPanel then
				local rootPanel = m_interface.getRootPanel()
				if rootPanel then rootPanel:focus() end
			end
		end
	end

  	local yesButton = function()
    	if self.warningWindow then
      		self.warningWindow:destroy()
			self.warningWindow = nil
    	end

		self:onApplyChanges(nil, targetItem)
		
		if not userClosingWindow then
			if callbackFunction then
				callbackFunction()
			end

			self.window:show()
			g_client.setInputLockWidget(self.window)
		else
			-- Devolver foco ao chat. getConsole()/m_interface sao do client
			-- oficial; guardado (cosmetico) para nao estourar neste fork.
			if modules.game_console and modules.game_console.getConsole then
				local console = modules.game_console.getConsole()
				if console then console:focus() end
			end
			if m_interface and m_interface.getRootPanel then
				local rootPanel = m_interface.getRootPanel()
				if rootPanel then rootPanel:focus() end
			end
		end
  	end

  	self.warningWindow = displayGeneralBox('Save?', "You did not save the changes you have made to your perks.\n\nWould you like to save your perks?",
		{{ text=tr('Yes'), callback = yesButton }, { text=tr('No'), callback = noButton }
	}, yesFunction, noFunction)
end

function WeaponProficiency:checkPerksMatch(itemId)
    local cachePerks = self.cacheList[itemId].perks
    local allPerksMatch = true

    -- Se o cache estiver vazio, n�o bate
    if table.empty(cachePerks) then
        allPerksMatch = false
    else
        -- Para cada linha de perks
        for levelIndex, perkRow in ipairs(self.perkPanel:getChildren()) do
            local expectedPerk = cachePerks[levelIndex - 1]
            local foundActive = nil

            for perkIndex, widget in pairs(perkRow.currentPerkPanel:getChildren()) do
                if widget.active then
                    foundActive = perkIndex - 1
                    break
                end
            end

            -- Se o cache possui perk esperado mas n�o h� ativo, ou h� ativo a mais que o cache
            if expectedPerk and foundActive ~= expectedPerk then
                allPerksMatch = false
                break
            elseif not expectedPerk and foundActive ~= nil then
                -- Ativo a mais, fora do que o cache esperava
                allPerksMatch = false
                break
            end
        end
    end

    -- Habilita ou desabilita os bot�es
    local applyButton = self.window:getChildById("apply")
    local okButton = self.window:getChildById("ok")
	local closeButton = self.window:getChildById("close")

	if canChangeWeaponPerks() and not allPerksMatch then
		local resetButton = self.window:getChildById("reset")
		resetButton:setOn(true)
		resetButton:setTooltip("Reset your perks")
	end

	-- [FORK-FIX] O texto estava INVERTIDO: com mudancas pendentes
	-- (not allPerksMatch = true) ele dizia "No changes have been made".
	-- E o servidor so aceita alterar perks dentro de protection zone
	-- (canChangeWeaponPerks -> player:isInProtectionZone()), o que nada na tela
	-- avisava -- o jogador clicava e nada acontecia, sem explicacao.
	local tooltip
	if allPerksMatch then
		tooltip = "No changes have been made to your perks."
	elseif not canChangeWeaponPerks() then
		tooltip = "You can only change your perks in a protection zone."
	else
		tooltip = "Apply changes to your perks"
	end

    applyButton:setOn(not allPerksMatch)
    okButton:setOn(not allPerksMatch)
	applyButton:setTooltip(tooltip)
	okButton:setTooltip(tooltip)

	closeButton:setText(not allPerksMatch and "Cancel" or "Close")
	self.saveWeaponMissing = not allPerksMatch
end
