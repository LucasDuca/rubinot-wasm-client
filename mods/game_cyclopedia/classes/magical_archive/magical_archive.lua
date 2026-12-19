MagicalArchive = {
    -- Blindagem de load: no oficial este dofile resolve para o .lua irmao. Se o
    -- dofile deste fork resolver relativo a raiz do modulo, ele falha e derruba o
    -- modulo INTEIRO no load (fora do alcance do pcall de init). magical_const ja
    -- e carregado tambem pela lista de scripts do .otmod, entao proteger aqui nao
    -- muda comportamento -- so evita o crash de load. (pcall -> 1o campo vira bool, nao usado.)
    (pcall(dofile, "magical_const")),
    summaryButtons = nil,
    combatMenu = nil,
    additionalMenu = nil,
    runeMenu = nil,

    spellList = {},
    learnedSpells = {},
    temporaryFilter = {},

    autoAimStorageData = AutoAimDefaultSpells
}

MagicalArchive.__index = MagicalArchive

local panelStyles = {
    ["combatMenu"] = "spellDataPanel",
    ["additionalMenu"] = "additionalStats",
    ["runeMenu"] = "runeStats"
}

function MagicalArchive.loadSpellsFromJson()
    local spellsFile = "/mods/game_cyclopedia/classes/magical_archive/spells.json"
    local spellsData = {}
    if g_resources.fileExists(spellsFile) then
        local status, result = pcall(function()
            return json.decode(g_resources.readFileContents(spellsFile))
        end)
        if status then
            spellsData = result
        else
            g_logger.error("Error loading spells.json: " .. result)
            return
        end
    else
        g_logger.error("spells.json not found: " .. spellsFile)
        return
    end

    local previewFile = "/mods/game_cyclopedia/classes/magical_archive/spells-preview.json"
    local previewData = {}
    if g_resources.fileExists(previewFile) then
        local status, result = pcall(function()
            return json.decode(g_resources.readFileContents(previewFile))
        end)
        if status then
            previewData = result
        else
            g_logger.error("Error loading spells-preview.json: " .. result)
            return
        end
    else
        g_logger.error("spells-preview.json not found: " .. previewFile)
        return
    end

    -- Cache preview data globally for tooltip system
    MagicalArchive.previewData = previewData

    -- Build lookup table from Lua spell list keyed by server ID (SpellIcons[icon][2])
    -- spells.json uses server IDs as spellid, which may differ from SpellInfo spell.id
    local spellsLuaSpells = Spells.getSpellList()
    local luaSpellById = {}
    for _, spell in ipairs(spellsLuaSpells) do
        if spell.icon and SpellIcons[spell.icon] then
            local serverId = SpellIcons[spell.icon][2]
            if serverId then
                luaSpellById[serverId] = spell
            end
        end
        -- Also index by spell.id as fallback for spells where ids match
        if spell.id and not luaSpellById[spell.id] then
            luaSpellById[spell.id] = spell
        end
    end

    local combinedSpells = {}
    for _, spell in ipairs(spellsData) do
        local spellId = spell.spellid or 0
        local preview = previewData[tostring(spellId)] or {}
        local allowedVocations = spell.allowedVocations
        if not allowedVocations or type(allowedVocations) ~= "table" then
            allowedVocations = {}
        end

        local matchingSpell = luaSpellById[spellId]

        combinedSpells[#combinedSpells + 1] = {
            id = spellId,
            name = spell.name or "Unknown",
            words = spell.formulaWithoutParams or "",
            icon = matchingSpell and matchingSpell.icon or spell.iconIndex or "unknown",
            group = { [spell.spellGroupPrimary or "SPELLGROUP_NONE"] = true },
            vocations = allowedVocations,
            level = spell.minimumCasterLevel or 0,
            premium = spell.premium or false,
            aggressive = spell.aggressive or false,
            castCostMana = spell.castCostMana or 0,
            castCostSoulPoints = spell.castCostSoulPoints or 0,
            cooldownSelf = spell.cooldownSelf or 0,
            cooldownPrimaryGroup = spell.cooldownPrimaryGroup or 0,
            cooldownSecondaryGroup = spell.cooldownSecondaryGroup or 0,
            description = spell.description or "No description available.",
            cities = spell.cities or {},
            goldPrice = spell.goldPrice or 0,
            source = spell.source or "Unknown",
            scaling = spell.scaling or {},
            runeParams = spell.runeParams or {},
            mean = spell.mean or 0,
            damagetype = spell.damagetype or "Unknown",
            range = preview.range or 0,
            timestamps = preview.timestamps or {},
            initActions = preview.initActions or {},
            type = spell.isRune and "Conjure" or "Spell",
            directional = spell.aggressive,
            autoaim = matchingSpell and matchingSpell.directional or false,
        }
    end

    return combinedSpells
end

function MagicalArchive.init()
    MagicalArchive.spellList = MagicalArchive.loadSpellsFromJson()

    MagicalArchive.learnedSpells = modules.game_spells.getSpellListData()

    MagicalArchive.combatMenu = VisibleCyclopediaPanel:recursiveGetChildById("combatMenu")
    MagicalArchive.additionalMenu = VisibleCyclopediaPanel:recursiveGetChildById("additionalMenu")
    MagicalArchive.runeMenu = VisibleCyclopediaPanel:recursiveGetChildById("runeMenu")

    MagicalArchive.summaryButtons = UIRadioGroup.create()
    MagicalArchive.summaryButtons:addWidget(MagicalArchive.combatMenu)
    MagicalArchive.summaryButtons:addWidget(MagicalArchive.additionalMenu)
    MagicalArchive.summaryButtons:addWidget(MagicalArchive.runeMenu)
    MagicalArchive.summaryButtons.onSelectionChange = MagicalArchive.onSummaryChange

    MagicalArchive.temporaryFilter = getDefaultFilter()
    VisibleCyclopediaPanel:recursiveGetChildById("searchText"):clearText(true)
end

function MagicalArchive.spellIsLocked(spell, level)
    if level < spell.level then
        return true
    end

    if spell.maglevel and level < spell.maglevel then
        return true
    end

    if spell.vocations and not table.contains(spell.vocations, translateVocation(g_game.getLocalPlayer():getVocation())) then
        return true
    end

    if not MagicalArchive.learnedSpells[tostring(spell.id)] then
        return true
    end
    return false
end

function MagicalArchive.showSpellList()
    if VisibleCyclopediaPanel:getId() ~= "MagicalArchiveDataPanel" then
        return true
    end

    MagicalArchive.init()
    table.sort(MagicalArchive.spellList, function(a, b)
        return a.name < b.name
    end)

    MagicalArchive.setupSpellList()
end

function MagicalArchive.setupSpellList(searchText)
    local player = g_game.getLocalPlayer()
    local playerLevel = player:getLevel()
    local playerVocation = translateVocation(player:getVocation())
    local list = VisibleCyclopediaPanel:recursiveGetChildById("listPanel")
    list:destroyChildren()

    local hasSearch = searchText and #searchText > 0
    local iconSource = SpelllistSettings['Default'].verySmallIconFolder

    for _, spell in pairs(MagicalArchive.spellList) do
        repeat
        if hasSearch then
            if not (matchText(searchText, spell.name) or matchText(searchText, spell.words)) then
                break
            end
        end

        if not passesVocationFilter(spell.vocations, playerVocation) then
            break
        end

        if not passesLevelFilter(spell.level, playerLevel) then
            break
        end

        if not passesSpellGroupFilter(spell.group) then
            break
        end

        do
            local widget = g_ui.createWidget("SmallSpellList", list)
            local image = widget:getChildById('spellIcon')
            local name = widget:getChildById('name')
            local disabled = widget:getChildById('gray')

            local spellId = SpellIcons[spell.icon] and SpellIcons[spell.icon][1] or 0
            local clip = Spells.getImageClipVerySmall(spellId, 'Default')

            image:setImageSource(iconSource)
            image:setImageClip(clip)

            local spellName = spell.name
            name:setText(short_text(spellName, 15))
            if #spellName > 15 then
                name:setTooltip(spellName)
            end

            disabled:setVisible(MagicalArchive.spellIsLocked(spell, playerLevel))
            widget.spellData = spell
        end

        until true
    end

    cyclopediaWindow.aimTargetBox:setVisible(false)
    list.onChildFocusChange = function(_, focused, oldFocused)
        MagicalArchive.onSelectSpell(focused, oldFocused)
    end

    local firstWidget = list:getFirstChild()
    if not firstWidget then
        VisibleCyclopediaPanel:recursiveGetChildById("dataContent"):setVisible(false)
        return true
    end

    list:focusChild(firstWidget, KeyboardFocusReason, true)
end

function MagicalArchive.onSelectSpell(focused, oldFocused)
    if VisibleCyclopediaPanel:getId() ~= "MagicalArchiveDataPanel" then
        return true
    end

    if oldFocused then
        local oldNameLabel = oldFocused:getChildById("name")
        if oldNameLabel then
            oldNameLabel:setColor("#c0c0c0")
        end
    end

    if not focused then
        return true
    end

    local spellPanel = VisibleCyclopediaPanel:recursiveGetChildById("dataContent")
    if not spellPanel then
        return true
    end

    spellPanel:setVisible(true)

    local nameLabel = focused:getChildById("name")
    if nameLabel then
        nameLabel:setColor("#f4f4f4")
    end

    local spellData = focused.spellData
    if not spellData then
        return true
    end

    local spellId = SpellIcons[spellData.icon] and SpellIcons[spellData.icon][1] or 0
    local source = SpelllistSettings['Default'].iconsFolder
    local clip = Spells.getImageClipNormal(spellId, 'Default')

    spellPanel:recursiveGetChildById("spellName"):setText(spellData.name or "")
    spellPanel:recursiveGetChildById("spellType"):setText(spellData.words or "")
    local iconWidget = spellPanel:recursiveGetChildById("spellIcon")
    iconWidget:setImageSource(source)
    iconWidget:setImageClip(clip)
    spellPanel:recursiveGetChildById("spellMagicLevel"):setText(getRestrictedLevel(spellData))

    local vocationList = spellPanel:recursiveGetChildById("vocationPanel")
    vocationList:destroyChildren()
    for _, vocation in ipairs(getVocationIconData(spellData.vocations or {})) do
        local widget = g_ui.createWidget("VocationIcon", vocationList)
        widget:setImageClip(string.format("%02d 0 9 9", vocation.index))
        widget:setTooltip(vocation.name)
    end

    local isConjure = spellData.type == "Conjure"
    if MagicalArchive.runeMenu then
        MagicalArchive.runeMenu:setVisible(isConjure)
    end

    MagicalArchive.summaryButtons:selectWidget(MagicalArchive.combatMenu, false, true)
    cyclopediaWindow.aimTargetBox:setVisible(spellData.autoaim and true or false)
    cyclopediaWindow.aimTargetBox:setChecked(MagicalArchive.autoAimStorageData[tostring(spellData.id)], true)

    MagicalArchive.playSpellPreview(spellData)
end

function MagicalArchive.onSummaryChange(widget, selected, lastSelected)
    if not selected then
        MagicalArchive.summaryButtons:selectWidget(MagicalArchive.combatMenu)
        return true
    end

    if lastSelected then
        local lastSelectedStyle = panelStyles[lastSelected:getId()]
        if lastSelectedStyle then
            local lastPanel = VisibleCyclopediaPanel:recursiveGetChildById(lastSelectedStyle)
            if lastPanel then
                lastPanel:setVisible(false)
            end
        end
    end

    local selectedStyle = panelStyles[selected:getId()]
    if not selectedStyle then
        return true
    end

    local styleWidget = VisibleCyclopediaPanel:recursiveGetChildById(selectedStyle)
    if styleWidget then
        styleWidget:setVisible(true)
    else
        return true
    end

    local spellListWidget = VisibleCyclopediaPanel:recursiveGetChildById("listPanel")
    if not spellListWidget then
        return true
    end

    local spellFocused = spellListWidget:getFocusedChild()
    if not spellFocused then
        return true
    end

    local selectedId = selected:getId()
    local spellData = spellFocused.spellData
    if selectedId == "combatMenu" then
        MagicalArchive.populateCombatMenu(styleWidget, spellData)
    elseif selectedId == "additionalMenu" then
        MagicalArchive.populateAdditionalMenu(styleWidget, spellData)
    elseif selectedId == "runeMenu" then
        if spellData.type == "Conjure" then
            MagicalArchive.populateRuneMenu(styleWidget, spellData)
        else
            MagicalArchive.runeMenu:setVisible(false)
            MagicalArchive.summaryButtons:selectWidget(MagicalArchive.combatMenu, false, true)
            MagicalArchive.populateCombatMenu(styleWidget, spellData)
        end
    end
end

function MagicalArchive.onFilterPanel(hideFilter)
    local filterPanel = VisibleCyclopediaPanel:recursiveGetChildById("filterPanel")
    local spellListPanel = VisibleCyclopediaPanel:recursiveGetChildById("spellListPanel")

    filterPanel:setVisible(not hideFilter)
    spellListPanel:setVisible(hideFilter)

    if not hideFilter then
        for k, v in pairs(MagicalArchive.temporaryFilter) do
            local widget = VisibleCyclopediaPanel:recursiveGetChildById(k)
            if widget then
                widget:setChecked(v, true)
            end
        end
    end
end

function MagicalArchive.onSearchTextChange(widget)
    local searchText = widget:getText()
    MagicalArchive.setupSpellList(searchText)
end

function MagicalArchive.onFilterChange(widget)
    local id = widget:getId()
    local isChecked = widget:isChecked()
    local filter = MagicalArchive.temporaryFilter

    filter[id] = isChecked

    local spellTypes = { "attackFilter", "healingFilter", "supportFilter" }
    if id == "allSpellsFilter" then
        for _, type in ipairs(spellTypes) do
            filter[type] = isChecked
        end
    elseif table.contains(spellTypes, id) then
        filter.allSpellsFilter = true
        for _, type in ipairs(spellTypes) do
            if not filter[type] then
                filter.allSpellsFilter = false
                break
            end
        end
    end

    local vocationTypes = { "sorcererFilter", "druidFilter", "paladinFilter", "knightFilter", "monkFilter" }
    if id == "allVocationsFilter" then
        for _, voc in ipairs(vocationTypes) do
            filter[voc] = isChecked
        end
    elseif table.contains(vocationTypes, id) then
        filter.allVocationsFilter = true
        for _, voc in ipairs(vocationTypes) do
            if not filter[voc] then
                filter.allVocationsFilter = false
                break
            end
        end
    end

    for key, value in pairs(filter) do
        local button = VisibleCyclopediaPanel:recursiveGetChildById(key)
        if button then
            button:setChecked(value, true)
        end
    end

    MagicalArchive.setupSpellList()
end

local conjureFieldSet = {
    ["spellGroupInfo"] = true,
    ["cdInfo"] = true,
    ["groupCdInfo"] = true
}

function MagicalArchive.populateCombatMenu(panel, spellData)
    local isConjure = spellData.type == "Conjure"

    for _, field in ipairs(CombatMenuFields) do
        local infoWidget = panel:recursiveGetChildById(field.widget)
        if infoWidget then
            if not isConjure or conjureFieldSet[field.widget] then
                local text = field.func(spellData)
                infoWidget:setText(text or "-")
                if not isConjure and field.widget == "scalesWithInfo" then
                    infoWidget:setTooltip(text or "-")
                end
            else
                infoWidget:setText("-")
            end
        end
    end
end

local additionalMenuFields = {
    { widget = "sourceInfo", func = getSpellSource },
    { widget = "learnInfo", func = getSpellLearnIn },
    { widget = "aboutInfo", func = getSpellDescription, useAboutPanel = true }
}

function MagicalArchive.populateAdditionalMenu(panel, spellData)
    local aboutInfoPanel = panel:recursiveGetChildById("aboutInfoPanel")

    for _, field in ipairs(additionalMenuFields) do
        local infoWidget
        if field.useAboutPanel then
            infoWidget = aboutInfoPanel and aboutInfoPanel:getChildById("aboutInfo")
        else
            infoWidget = panel:recursiveGetChildById(field.widget)
        end
        if infoWidget then
            infoWidget:setText(field.func(spellData) or "-")
        end
    end
end

local runeMenuFields = {
    { widget = "amountInfo", func = getSpellRuneParams },
    { widget = "manaInfo", func = getSpellManaAndSoul },
    { widget = "restrictionInfo", func = getSpellLevel },
    { widget = "spellGroupInfo", func = getSpellGroup },
    { widget = "cdInfo", func = getSpellCooldown },
    { widget = "groupCdInfo", func = getSpellGroupCooldown }
}

function MagicalArchive.populateRuneMenu(panel, spellData)
    for _, field in ipairs(runeMenuFields) do
        local infoWidget = panel:recursiveGetChildById(field.widget)
        if infoWidget then
            infoWidget:setText(field.func(spellData) or "-")
        end
    end

    local vocationList = panel:recursiveGetChildById("vocationsInfo")
    if vocationList then
        vocationList:destroyChildren()
        for _, vocation in ipairs(getVocationIconData(spellData.vocations or {})) do
            local widget = g_ui.createWidget("VocationIcon", vocationList)
            widget:setImageClip(string.format("%02d 0 9 9", vocation.index))
            widget:setTooltip(vocation.name)
        end
    end
end

function MagicalArchive.onAimTargetChange(checkBox)
    local spellListWidget = VisibleCyclopediaPanel:recursiveGetChildById("listPanel")
    if not spellListWidget then
        return true
    end

    local spellFocused = spellListWidget:getFocusedChild()
    if not spellFocused then
        return true
    end

    MagicalArchive.autoAimStorageData[tostring(spellFocused.spellData.id)] = checkBox:isChecked()
    g_game.sendUpdateAutoAimList(spellFocused.spellData.id, checkBox:isChecked())
end

function MagicalArchive.loadJson()
    if not LoadedPlayer:isLoaded() then return end

    local file = "/characterdata/" .. LoadedPlayer:getId() .. "/aimattargetconfigurationstorage.json"
    if g_resources.fileExists(file) then
        local status, result = pcall(function()
            return json.decode(g_resources.readFileContents(file))
        end)
        if not status then
            return g_logger.error("Error while reading auto aim file. Details: " .. result)
        end
        MagicalArchive.autoAimStorageData = result
    end

    -- [FORK-FIX] sendAutoAimList NAO existe neste client (sem binding em C++):
    -- a chamada crua estourava "attempt to call field 'sendAutoAimList' (a nil
    -- value)" e abortava Cyclopedia.startGame() no ultimo passo. Guardado.
    if type(g_game.sendAutoAimList) == 'function' then
        g_game.doThing(false)
        g_game.sendAutoAimList(MagicalArchive.autoAimStorageData)
        g_game.doThing(true)
    end
end

function MagicalArchive.saveJson()
    local file = "/characterdata/" .. LoadedPlayer:getId() .. "/aimattargetconfigurationstorage.json"
    local status, result = pcall(function() return json.encode(MagicalArchive.autoAimStorageData, 2) end)
    if not status then
        return g_logger.error("Error while saving auto aim data. Data won't be saved. Details: " .. result)
    end
    if result:len() > 100 * 1024 * 1024 then
        return g_logger.error("Something went wrong, file is above 100MB, won't be saved")
    end
    g_resources.writeFileContents(file, result)
end

function MagicalArchive.getSpellPreviewWidget()
    if not VisibleCyclopediaPanel then return nil end
    local animPanel = VisibleCyclopediaPanel:recursiveGetChildById("animationPanel")
    if not animPanel then return nil end
    return animPanel:recursiveGetChildById("spellPreviewWidget")
end

function MagicalArchive.playSpellPreview(spellData)
    MagicalArchive.stopPreview()

    local preview = MagicalArchive.getSpellPreviewWidget()
    if not preview then return end

    preview:clearAll()
    preview:setVisible(false)

    local timestamps = spellData.timestamps or {}
    local initActions = spellData.initActions or {}

    if #timestamps == 0 and #initActions == 0 then
        return
    end

    preview:setVisible(true)

    -- Single pass: bounding box, center of mass, max timestamp, and hasObjects
    local minX, minY, maxX, maxY = 0, 0, 0, 0
    local sumX, sumY, count = 0, 0, 0
    local maxTimestamp = 0
    local hasObjects = false

    local math_min, math_max = math.min, math.max

    for _, ts in ipairs(timestamps) do
        local tsTime = ts.timestamp or 0
        if tsTime > maxTimestamp then maxTimestamp = tsTime end
        for _, action in ipairs(ts.actions) do
            local ax = action.x or 0
            local ay = action.y or 0
            minX = math_min(minX, ax)
            minY = math_min(minY, ay)
            maxX = math_max(maxX, ax)
            maxY = math_max(maxY, ay)
            sumX = sumX + ax
            sumY = sumY + ay
            count = count + 1
            if not hasObjects and action.action == "objecttype" then
                hasObjects = true
            end
        end
    end
    for _, action in ipairs(initActions) do
        local ax = action.x or 0
        local ay = action.y or 0
        minX = math_min(minX, ax)
        minY = math_min(minY, ay)
        maxX = math_max(maxX, ax)
        maxY = math_max(maxY, ay)
        sumX = sumX + ax
        sumY = sumY + ay
        count = count + 1
    end

    preview:setGridBounds(minX - 1, minY - 1, maxX + 1, maxY + 1)

    local player = g_game.getLocalPlayer()
    if player then
        preview:setPlayerOutfit(player:getOutfit())
    end

    -- Determine player direction from center of mass
    if count > 0 then
        local avgX = sumX / count
        local avgY = sumY / count
        local math_abs = math.abs
        if math_abs(avgX) >= math_abs(avgY) then
            if avgX > 0 then
                preview:setPlayerDirection(1) -- East
            elseif avgX < 0 then
                preview:setPlayerDirection(3) -- West
            else
                preview:setPlayerDirection(2) -- South
            end
        else
            if avgY > 0 then
                preview:setPlayerDirection(2) -- South
            else
                preview:setPlayerDirection(0) -- North
            end
        end
    end

    -- Process initActions (targets)
    for _, action in ipairs(initActions) do
        if action.action == "target" then
            preview:setTargetPosition(action.x, action.y)
        end
    end

    -- Cache the widget reference for scheduled events
    MagicalArchive.cachedPreviewWidget = preview

    -- Schedule timestamp actions
    local events = {}
    MagicalArchive.previewEvents = events

    for _, ts in ipairs(timestamps) do
        local delay = ts.timestamp or 0
        local actions = ts.actions
        events[#events + 1] = scheduleEvent(function()
            local pw = MagicalArchive.cachedPreviewWidget
            if not pw then return end
            for _, action in ipairs(actions) do
                local actionType = action.action
                if actionType == "fieldEffect" then
                    pw:addEffect(action.x, action.y, action.effectID)
                elseif actionType == "missile" then
                    pw:addMissile(action.missileID, 0, 0, action.x, action.y)
                elseif actionType == "objecttype" then
                    pw:addObject(action.x, action.y, action.objecttypeID)
                elseif actionType == "clearField" then
                    pw:removeObject(action.x, action.y, action.objecttypeID)
                end
            end
        end, delay)
    end

    -- Loop: replay after all animations finish
    local extraDuration = hasObjects and 3000 or SPELL_PREVIEW_EFFECT_DURATION
    MagicalArchive.previewLoopEvent = scheduleEvent(function()
        MagicalArchive.playSpellPreview(spellData)
    end, maxTimestamp + extraDuration + SPELL_PREVIEW_LOOP_DELAY)
end

function MagicalArchive.stopPreview()
    if MagicalArchive.previewEvents then
        for _, event in ipairs(MagicalArchive.previewEvents) do
            removeEvent(event)
        end
        MagicalArchive.previewEvents = nil
    end
    removeEvent(MagicalArchive.previewLoopEvent)
    MagicalArchive.previewLoopEvent = nil
    MagicalArchive.cachedPreviewWidget = nil
end