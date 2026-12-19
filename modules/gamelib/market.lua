MarketMaxAmount = 2000
MarketMaxAmountStackable = 64000
MarketMaxPrice = 999999999
MarketMaxOffers = 100

MarketAction = {
  Buy = 0,
  Sell = 1
}

MarketRequest = {
  MyOffers = 0xFFFE,
  MyHistory = 0xFFFF
}

MarketOfferState = {
  Active = 0,
  Cancelled = 1,
  Expired = 2,
  Accepted = 3,
  AcceptedEx = 255
}

MarketCategory = {
  All = 0,
  Armors = 1,
  Amulets = 2,
  Boots = 3,
  Containers = 4,
  Decoration = 5,
  Food = 6,
  HelmetsHats = 7,
  Legs = 8,
  Others = 9,
  Potions = 10,
  Rings = 11,
  Runes = 12,
  Shields = 13,
  Tools = 14,
  Valuables = 15,
  Ammunition = 16,
  Axes = 17,
  Clubs = 18,
  DistanceWeapons = 19,
  Swords = 20,
  WandsRods = 21,
  PremiumScrolls = 22,
  TibiaCoins = 23,
  CreatureProducs = 24,
  Unknown1 = 25,
  Unknown2 = 26,
  StashRetrieve = 27,
  Unknown3 = 28,
  Unknown4 = 29,
  Gold = 30,
  Unassigned = 31,
  MetaWeapons = 255
}

MarketCategory.First = MarketCategory.Armors
MarketCategory.Last = MarketCategory.Unassigned

MarketCategoryWeapons = {
  [MarketCategory.Ammunition] = { slots = {255} },
  [MarketCategory.Axes] = { slots = {255, InventorySlotOther, InventorySlotLeft} },
  [MarketCategory.Clubs] = { slots = {255, InventorySlotOther, InventorySlotLeft} },
  [MarketCategory.DistanceWeapons] = { slots = {255, InventorySlotOther, InventorySlotLeft} },
  [MarketCategory.Swords] = { slots = {255, InventorySlotOther, InventorySlotLeft} },
  [MarketCategory.WandsRods] = { slots = {255, InventorySlotOther, InventorySlotLeft} }
}

MarketCategoryStrings = {
  [0] = 'All',
  [1] = 'Armors',
  [2] = 'Amulets',
  [3] = 'Boots',
  [4] = 'Containers',
  [5] = 'Decoration',
  [6] = 'Food',
  [7] = 'Helmets and Hats',
  [8] = 'Legs',
  [9] = 'Others',
  [10] = 'Potions',
  [11] = 'Rings',
  [12] = 'Runes',
  [13] = 'Shields',
  [14] = 'Tools',
  [15] = 'Valuables',
  [16] = 'Ammunition',
  [17] = 'Axes',
  [18] = 'Clubs',
  [19] = 'Distance Weapons',
  [20] = 'Swords',
  [21] = 'Wands and Rods',
  [22] = 'Premium Scrolls',
  [23] = 'Tibia Coins',
  [24] = 'Creature Products',
  [25] = 'Unknown 1',
  [26] = 'Unknown 2',
  [27] = 'Stash Retrieve',
  [28] = 'Unknown 3',
  [29] = 'Unknown 4',
  [30] = 'Gold',
  [31] = 'Unassigned',  
  [255] = 'Weapons'
}

function getMarketCategoryName(id)
  if table.haskey(MarketCategoryStrings, id) then
    return MarketCategoryStrings[id]
  end
end

function getMarketCategoryId(name)
  local id = table.find(MarketCategoryStrings, name)
  if id then
    return id
  end
end

MarketItemDescription = {
  Armor = 1,
  Attack = 2,
  Container = 3,
  Defense = 4,
  General = 5,
  DecayTime = 6,
  Combat = 7,
  MinLevel = 8,
  MinMagicLevel = 9,
  Vocation = 10,
  Rune = 11,
  Ability = 12,
  Charges = 13,
  WeaponName = 14,
  Weight = 15,
  Imbuements = 16
}

MarketItemDescription.First = MarketItemDescription.Armor
MarketItemDescription.Last = MarketItemDescription.Weight

MarketItemDescriptionStrings = {
  [1] = 'Armor',
  [2] = 'Attack',
  [3] = 'Container',
  [4] = 'Defense',
  [5] = 'Description',
  [6] = 'Use Time',
  [7] = 'Combat',
  [8] = 'Min Level',
  [9] = 'Min Magic Level',
  [10] = 'Vocation',
  [11] = 'Rune',
  [12] = 'Ability',
  [13] = 'Charges',
  [14] = 'Weapon Type',
  [15] = 'Weight',
  [16] = 'Imbuements'
}

-- RubinOT: o 0xF8 (MarketDetail) deste fork manda 25 campos de texto, nao 16, e
-- a partir do indice 16 os nomes DIVERGEM do OTCv8 -- o 16 aqui e "Augments" e
-- nao "Imbuements", e o slot de imbuimento e o 17. Copiado do client oficial
-- decifrado (rubinot-lua-clear-may/modules/gamelib/market.lua, MarketDetailNames);
-- os dois pontos do original foram tirados porque quem monta a linha em
-- game_market/market.lua ja concatena ':'.
MarketDetailNamesRubinot = {
  [1] = 'Armor',
  [2] = 'Attack',
  [3] = 'Capacity',
  [4] = 'Defence',
  [5] = 'Description',
  [6] = 'Expires after',
  [7] = 'Protection',
  [8] = 'Minimum Required Level',
  [9] = 'Minimum Required Magic Level',
  [10] = 'Vocations',
  [11] = 'Spell',
  [12] = 'Skill Boost',
  [13] = 'Charges',
  [14] = 'Weapon Type',
  [15] = 'Weight',
  [16] = 'Augments',
  [17] = 'Imbuement Slots',
  [18] = 'Magic Shield Capacity',
  [19] = 'Cleave',
  [20] = 'Damage Reflection',
  [21] = 'Perfect Shot',
  [22] = 'Classification',
  [23] = 'Elemental Bond',
  [24] = 'Mantra',
  [25] = 'Tier'
}

function getMarketDescriptionName(id)
  -- No fork os nomes certos sao outros a partir do 16 (ver acima). Fora dele
  -- nada muda: cai na tabela do OTCv8 exatamente como antes.
  if g_game.getFeature(GameRubinotProtocol) and MarketDetailNamesRubinot[id] then
    return MarketDetailNamesRubinot[id]
  end
  if table.haskey(MarketItemDescriptionStrings, id) then
    return MarketItemDescriptionStrings[id]
  end
  -- NUNCA devolver nil: game_market/market.lua:431 faz
  -- getMarketDescriptionName(desc[1])..':' sem checar, entao um indice
  -- desconhecido estourava "attempt to concatenate a nil value" e o painel de
  -- detalhes do market ficava truncado no meio (o erro morre no pcall do
  -- signalcall, entao so aparecia no log). Acontecia com toda arma imbuivel,
  -- que manda o indice 17.
  return 'Info ' .. tostring(id)
end

function getMarketDescriptionId(name)
  local id = table.find(MarketItemDescriptionStrings, name)
  if id then
    return id
  end
end

MarketSlotFilters = {
  [InventorySlotOther] = "Two-Handed",
  [InventorySlotLeft] = "One-Handed",
  [255] = "Any"
}

MarketFilters = {
  Vocation = 1,
  Level = 2,
  Depot = 3,
  SearchAll = 4
}

MarketFilters.First = MarketFilters.Vocation
MarketFilters.Last = MarketFilters.Depot

function getMarketSlotFilterId(name)
  local id = table.find(MarketSlotFilters, name)
  if id then
    return id
  end
end

function getMarketSlotFilterName(id)
  if table.haskey(MarketSlotFilters, id) then
    return MarketSlotFilters[id]
  end
end
