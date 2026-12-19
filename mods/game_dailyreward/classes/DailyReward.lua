DailyReward = {}
DailyReward.__index = DailyReward

DailyReward.freeRewards = {}
DailyReward.premiumRewards = {}
DailyReward.descriptions = {}

local rewardFreeBase = "Rewards for Free Account: %s"
local rewardPremiumBase = "Rewards for Premium Account: %s"
local potionList = "\nPick %d item from the list. Among \nother items it contains: %s"
local preyText = "<li>%dx Prey Wildcard</li>"
local boostText = "<li>%d minutes 50%% XP Boost</li>"

local function makeDailyRewardText(dailyReward)
  local text = ''
  if dailyReward.type == 1 then
    local ss = ''
    for i, items in pairs(dailyReward.items) do
      if ss == '' then
        ss = '\n' .. items.name
      elseif i < 3 then
        ss = ss .. ', ' .. (i % 2 == 0 and '\n' or '') .. items.name
      else
        ss = ss .. '...'
        break
      end
    end

    return string.format(potionList, dailyReward.amount, ss)
  else
    if dailyReward.preyCount > 0 then
      return string.format(preyText, dailyReward.preyCount)
    elseif dailyReward.xpboost > 0 then
      return string.format(boostText, dailyReward.xpboost)
    end
  end
  return text
end

function DailyReward:onDailyReward(freeRewards, premiumRewards, descriptions )
    DailyReward.freeRewards = freeRewards
    DailyReward.premiumRewards = premiumRewards
    DailyReward.descriptions = descriptions

    DailyReward:configureRewardDescriptions()
end

function DailyReward:configureRewardDescriptions()
    for i = 0, 6 do
        local widget = dailyRewardWindow.miniWindowDailyReward.dailyReward:recursiveGetChildById("dailyButton_".. i)
        if widget then
            widget.freeRewards = DailyReward.freeRewards[i + 1]
            widget.premiumRewards = DailyReward.premiumRewards[i + 1]

            local reward = widget.freeRewards or { type = 0, items = {}, preyCount = 0, xpboost = 0 }

            -- [ANGULO-C] "as imagens nao carregam": os icones icon-reward-* sao
            -- quadrados de cor solida (placeholder por TIPO), nunca a arte do
            -- premio. Quando o premio E um item (dia de "escolha 1" ou item
            -- fixo, ambos vem com reward.items preenchido pelo adaptador), da pra
            -- mostrar o SPRITE REAL do item -- id 35290 = "lasting exercise
            -- wand", etc. -- usando um UIItem display-only por cima do botao.
            -- Prey/xp boost nao sao itens, entao seguem com o icone de tipo.
            local firstItem = reward.items and reward.items[1] and reward.items[1].item
            local itemBox = widget:getChildById("rewardItem")
            if firstItem and firstItem > 0 then
                if not itemBox then
                    itemBox = g_ui.createWidget("Item", widget)
                    itemBox:setId("rewardItem")
                    itemBox:setVirtual(true)    -- so exibicao, nao arrasta
                    itemBox:setShowCount(false)
                    itemBox:setPhantom(true)    -- clique atravessa pro botao do dia
                    itemBox:addAnchor(AnchorHorizontalCenter, "parent", AnchorHorizontalCenter)
                    itemBox:addAnchor(AnchorVerticalCenter, "parent", AnchorVerticalCenter)
                end
                itemBox:setItemId(firstItem)
                itemBox:show()
                widget:setIcon("")
            else
                if itemBox then itemBox:hide() end
                if reward.type == 1 then
                    widget:setIcon("/images/dailyreward/icon-reward-pickitems")
                elseif reward.preyCount > 0 then
                    widget:setIcon("/images/dailyreward/icon-reward-fixeditems")
                elseif reward.xpboost > 0 then
                    widget:setIcon("/images/dailyreward/icon-reward-xpboost")
                end
            end


            widget.onHoverChange =
            function(selfWidget, hovered)
                dailyRewardWindow.Description.tooltipTodo:setText("")
                dailyRewardWindow.Description.freeDesc.freeDescLabel:setText("")
                dailyRewardWindow.Description.freeDesc.freeDescLabel:setFormatedText("")
                dailyRewardWindow.Description.premDesc.premiumDescLabel:setText("")
                dailyRewardWindow.Description.premDesc.premiumDescLabel:setFormatedText("")
                if hovered then
                    dailyRewardWindow.Description.freeDesc.freeDescLabel:setFormatedText(string.format(rewardFreeBase, makeDailyRewardText(selfWidget.freeRewards)))
                    dailyRewardWindow.Description.premDesc.premiumDescLabel:setFormatedText(string.format(rewardPremiumBase, makeDailyRewardText(selfWidget.premiumRewards)))
                end
            end
        end
    end

    for i = 0, 5 do
        local widget = dailyRewardWindow.miniWindowBonuses.preyBonus:recursiveGetChildById("bonusStreak_".. i)
        if widget then
            widget.textTooltip = DailyReward.descriptions[i + 1]
            widget.onHoverChange =
            function(selfWidget, hovered)
                dailyRewardWindow.Description.tooltipTodo:setText("")
                dailyRewardWindow.Description.freeDesc.freeDescLabel:setText("")
                dailyRewardWindow.Description.premDesc.premiumDescLabel:setText("")
                dailyRewardWindow.Description.premDesc.premiumDescLabel:setFormatedText("")
                if hovered then
                    dailyRewardWindow.Description.tooltipTodo:setText(selfWidget.textTooltip)
                end
            end
        end
    end
end

function DailyReward:onOpenRewardWall(fromShrine, nextRewardTime, currentIndex, message, jokerToken, serverSave, dayStreakLevel)
end

