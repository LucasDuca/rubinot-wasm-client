MarketProtocol = {}

-- private functions

local silent
local protocol
local statistics = runinsandbox('offerstatistic')

local function send(msg)
  if protocol and not silent then
    protocol:send(msg)
  end
end

-- ===========================================================================
-- RubinOT (protocolo 1520)
-- ===========================================================================
-- Os OPCODES sao os mesmos do OTCv8 (server 246..249 = 0xF6..0xF9, client
-- 244..248 = 0xF4..0xF8), mas os LAYOUTS sao outros. Tudo abaixo veio da
-- decompilacao do client oficial (rubinot_dx.exe), tabela de salto do parser
-- em 0x140514c24 com indice = opcode - 9:
--
--   0xF6 -> FUN_14055e4d0  -> signal "onMarketEnter"
--   0xF7 -> FUN_140560480  -> signal "onMarketLeave" (corpo vazio)
--   0xF8 -> FUN_14055e8d0  -> signal "onMarketDetail"
--   0xF9 -> FUN_14055f1b0  -> um SO opcode para browse/my-offers/history,
--                             discriminado por um u8 no inicio do corpo:
--                               1 -> "onParseMarketHistory"
--                               2 -> "onParseMyOffers"
--                               3 -> "onMarketBrowse"
--
-- Os bindings de envio (lua_binding -> ProtocolGame::send*) sao:
--   sendMarketAction      FUN_14033e830 -> opcode 0xF5
--   sendMarketCreateOffer FUN_14033eb90 -> opcode 0xF6
--   sendMarketCancelOffer FUN_14033edd0 -> opcode 0xF7
--   sendMarketAcceptOffer FUN_14033ea30 -> opcode 0xF8
--   sendMarketLeave       FUN_14033ef30 -> opcode 0xF4
--
-- Escritores/leitores identificados (conferidos byte a byte):
--   FUN_140513550 addU8   FUN_140b6e6e0 addU16
--   FUN_140b6e750 addU32  FUN_140b6e7e0 addU64
--   FUN_140513470 getU8   FUN_140b6e170 getU32
--   FUN_140b6e1c0 getU64  FUN_140b6e250 getString ([u16 len][bytes])
--
-- REGRA DO TIER: em TODO lugar onde aparece um itemId, o client oficial faz
--   hasAttr = FUN_140355b30(thingtype[itemId] + 0x68, 0x2e)
-- e SO le/escreve o byte de tier se o resultado for != 0. O atributo 0x2e (46,
-- ja com o remapeamento >16 -> -1 do .dat) e a "classification" do item, que o
-- port agora expoe via ThingType:getClassification().
-- ===========================================================================

local function isRubinot()
  return g_game.getFeature(GameRubinotProtocol)
end

local classificationCache = {}

-- true quando o wire carrega o byte de tier para este item
local function itemHasTier(itemId)
  itemId = tonumber(itemId) or 0
  if itemId <= 0 then
    return false
  end
  local cached = classificationCache[itemId]
  if cached == nil then
    cached = false
    local thingType = g_things.getThingType(itemId, ThingCategoryItem)
    if thingType and thingType.getClassification then
      cached = thingType:getClassification() > 0
    end
    classificationCache[itemId] = cached
  end
  return cached
end

function MarketProtocol.clearClassificationCache()
  classificationCache = {}
end

-- Uma entrada de oferta do RubinOT. Os tres formatos compartilham o mesmo
-- struct de 0x40 bytes no client oficial (FUN_1405b5250 empurra os campos com
-- os nomes timestamp/counter/amount/price/holder/itemId/itemTier/state); o que
-- muda e QUAIS campos vem no wire:
--
--   kind 3 (browse):     u32 timestamp, u32 counter, u16 amount, u64 price,
--                        string holder                     (itemId = o browseado)
--   kind 2 (my offers):  u32 timestamp, u32 counter, u32 itemId, [u8 tier],
--                        u16 amount, u64 price
--   kind 1 (history):    u32 timestamp, u32 counter, u32 itemId, [u8 tier],
--                        u16 amount, u64 price, u8 state
--
-- O layout e escolhido pelo KIND lido no inicio do 0xF9, nunca pelo valor de
-- `var`: os ids de item deste fork chegam a 66125 e colidiriam com os sentinelas
-- MarketRequest.MyOffers (0xFFFE) / MyHistory (0xFFFF) do OTCv8.
local function readRubinotOffer(msg, action, kind, browseItemId, var)
  local timestamp = msg:getU32()
  local counter = msg:getU32()

  local itemId = browseItemId
  local tier = 0
  if kind ~= 3 then
    itemId = msg:getU32()
    if itemHasTier(itemId) then
      tier = msg:getU8()
    end
  end

  local amount = msg:getU16()
  local price = msg:getU64()

  local playerName = nil
  local state = MarketOfferState.Active
  if kind == 1 then
    state = msg:getU8()
  elseif kind == 3 then
    playerName = msg:getString()
  end

  g_logger.error(string.format('[MKT-PARSE] kind=%d action=%d ts=%u ctr=%u amt=%d price=%s holder=%s item=%d',
    kind, action, timestamp, counter, amount, tostring(price), tostring(playerName), itemId))

  local offer = MarketOffer.new({timestamp, counter}, action, Item.create(itemId), amount, price,
                                playerName, state, var)
  offer.tier = tier
  return offer
end

local function parseRubinotMarketEnter(protocol, msg)
  -- FUN_14055e4d0: u8 offerCount, u16 depotCount, depotCount x
  -- { u32 itemId, [u8 tier se classification e itemId ~= 0xCF9], u16 count }.
  -- NAO ha balance nem lista de itens aqui (o saldo vem pelo 0xEE
  -- onResourceBalance; a lista de itens sai do .dat).
  local offers = msg:getU8()

  local depotItems = {}
  local depotCount = msg:getU16()
  for i = 1, depotCount do
    local itemId = msg:getU32()
    if itemId ~= 3321 and itemHasTier(itemId) then
      msg:getU8() -- tier (o widget de deposito do port nao separa por tier)
    end
    local itemCount = msg:getU16()
    depotItems[itemId] = (depotItems[itemId] or 0) + itemCount
  end

  local balance = 0
  if Market and Market.getMoney then
    balance = Market.getMoney()
  end

  signalcall(Market.onMarketEnter, depotItems, offers, balance, -1, nil)
  return true
end

local function parseRubinotMarketDetail(protocol, msg)
  -- FUN_14055e8d0: u32 itemId, [u8 tier], 25 x string, u8 nBuyStats,
  -- nBuyStats x { u32 transactions, u64 total, u64 highest, u64 lowest },
  -- u8 nSellStats, idem. As 25 strings sao SEMPRE lidas (podem vir vazias) --
  -- nao existe o "peekU16 == 0" do OTCv8.
  local itemId = msg:getU32()
  if itemHasTier(itemId) then
    msg:getU8()
  end

  local descriptions = {}
  for i = 0, 24 do
    local text = msg:getString()
    if text and #text > 0 then
      -- indice 0 no wire = primeiro nome da tabela (MarketDetailNames[i+1] no
      -- client oficial); aqui reaproveitamos MarketItemDescriptionStrings, que
      -- cobre so os 16 primeiros -- o resto cai no fallback numerico.
      table.insert(descriptions, {i + 1, text})
    end
  end

  local time = (os.time() / 1000) * statistics.SECONDS_PER_DAY

  local purchaseStats = {}
  local count = msg:getU8()
  for i = 1, count do
    local transactions = msg:getU32()
    local totalPrice = msg:getU64()
    local highestPrice = msg:getU64()
    local lowestPrice = msg:getU64()
    table.insert(purchaseStats, OfferStatistic.new(time - statistics.SECONDS_PER_DAY,
      MarketAction.Buy, transactions, totalPrice, highestPrice, lowestPrice))
  end

  local saleStats = {}
  count = msg:getU8()
  for i = 1, count do
    local transactions = msg:getU32()
    local totalPrice = msg:getU64()
    local highestPrice = msg:getU64()
    local lowestPrice = msg:getU64()
    table.insert(saleStats, OfferStatistic.new(time - statistics.SECONDS_PER_DAY,
      MarketAction.Sell, transactions, totalPrice, highestPrice, lowestPrice))
  end

  signalcall(Market.onMarketDetail, itemId, descriptions, purchaseStats, saleStats)
  return true
end

local function parseRubinotMarketBrowse(protocol, msg)
  -- FUN_14055f1b0: u8 kind + (buyList, sellList), contadores em u32.
  local kind = msg:getU8()
  local var
  local browseItemId = 0

  if kind == 3 then
    browseItemId = msg:getU32()   -- itemId browseado (id do .dat, u32)
    if itemHasTier(browseItemId) then
      msg:getU8()                 -- tier browseado
    end
    var = browseItemId
  elseif kind == 2 then
    var = MarketRequest.MyOffers
  elseif kind == 1 then
    var = MarketRequest.MyHistory
  else
    g_logger.warning('parseRubinotMarketBrowse: kind desconhecido ' .. tostring(kind))
    return true
  end

  local offers = {}
  local buyCount = msg:getU32()
  for i = 1, buyCount do
    table.insert(offers, readRubinotOffer(msg, MarketAction.Buy, kind, browseItemId, var))
  end
  local sellCount = msg:getU32()
  for i = 1, sellCount do
    table.insert(offers, readRubinotOffer(msg, MarketAction.Sell, kind, browseItemId, var))
  end

  signalcall(Market.onMarketBrowse, offers, var)
  return true
end

-- ===========================================================================
-- OTCv8 / Tibia padrao
-- ===========================================================================

local function readMarketOffer(msg, action, var)
  local timestamp = msg:getU32()
  local counter = msg:getU16()

  local itemId = 0
  if var == MarketRequest.MyOffers or var == MarketRequest.MyHistory then
    itemId = msg:getU16()
  else
    itemId = var
  end

  local amount = msg:getU16()
  local price = msg:getU32()
  local playerName
  local state = MarketOfferState.Active
  if var == MarketRequest.MyHistory then
    state = msg:getU8()
  elseif var == MarketRequest.MyOffers then
  else
    playerName = msg:getString()
  end

  return MarketOffer.new({timestamp, counter}, action, Item.create(itemId), amount, price, playerName, state, var)
end

-- parsing protocols
local function parseMarketEnter(protocol, msg)
  if isRubinot() then
    return parseRubinotMarketEnter(protocol, msg)
  end

  local items
  if g_game.getClientVersion() < 944 then
    items = {}
    local itemsCount = msg:getU16()
    for i = 1, itemsCount do
      local itemId = msg:getU16()
      local category = msg:getU8()
      local name = msg:getString()
      table.insert(items, {
        id = itemId,
        category = category,
        name = name
      })
    end
  end

  local balance = 0
  if g_game.getProtocolVersion() <= 1250 or not g_game.getFeature(GameTibia12Protocol) then
    if g_game.getProtocolVersion() >= 981 or g_game.getProtocolVersion() < 944 then
      balance = msg:getU64()
    else
      balance = msg:getU32()
    end
  end

  local vocation = -1
  if g_game.getProtocolVersion() >= 944 and g_game.getProtocolVersion() < 950 then
    vocation = msg:getU8() -- get vocation id
  end
  local offers = msg:getU8()

  local depotItems = {}
  local depotCount = msg:getU16()
  for i = 1, depotCount do
    local itemId = msg:getU16() -- item id
    local itemCount = msg:getU16() -- item count

    depotItems[itemId] = itemCount
  end

  signalcall(Market.onMarketEnter, depotItems, offers, balance, vocation, items)
  return true
end

local function parseMarketLeave(protocol, msg)
  Market.onMarketLeave()
  return true
end

local function parseMarketDetail(protocol, msg)
  if isRubinot() then
    return parseRubinotMarketDetail(protocol, msg)
  end

  local itemId = msg:getU16()

  local descriptions = {}
  for i = MarketItemDescription.First, MarketItemDescription.Last do
    if msg:peekU16() ~= 0x00 then
      table.insert(descriptions, {i, msg:getString()}) -- item descriptions
    else
      msg:getU16()
    end
  end

  if g_game.getProtocolVersion() >= 1100 then -- imbuements
    if msg:peekU16() ~= 0x00 then
      table.insert(descriptions, {MarketItemDescription.Last + 1, msg:getString()})
    else
      msg:getU16()
    end
  end

  local time = (os.time() / 1000) * statistics.SECONDS_PER_DAY;

  local purchaseStats = {}
  local count = msg:getU8()
  for i=1, count do
    local transactions = msg:getU32() -- transaction count
    local totalPrice = msg:getU32() -- total price
    local highestPrice = msg:getU32() -- highest price
    local lowestPrice = msg:getU32() -- lowest price

    local tmp = time - statistics.SECONDS_PER_DAY
    table.insert(purchaseStats, OfferStatistic.new(tmp, MarketAction.Buy, transactions, totalPrice, highestPrice, lowestPrice))
  end

  local saleStats = {}
  count = msg:getU8()
  for i=1, count do
    local transactions = msg:getU32() -- transaction count
    local totalPrice = msg:getU32() -- total price
    local highestPrice = msg:getU32() -- highest price
    local lowestPrice = msg:getU32() -- lowest price

    local tmp = time - statistics.SECONDS_PER_DAY
    table.insert(saleStats, OfferStatistic.new(tmp, MarketAction.Sell, transactions, totalPrice, highestPrice, lowestPrice))
  end

  signalcall(Market.onMarketDetail, itemId, descriptions, purchaseStats, saleStats)
  return true
end

local function parseMarketBrowse(protocol, msg)
  if isRubinot() then
    return parseRubinotMarketBrowse(protocol, msg)
  end

  local var = msg:getU16()
  local offers = {}

  local buyOfferCount = msg:getU32()
  for i = 1, buyOfferCount do
    table.insert(offers, readMarketOffer(msg, MarketAction.Buy, var))
  end

  local sellOfferCount = msg:getU32()
  for i = 1, sellOfferCount do
    table.insert(offers, readMarketOffer(msg, MarketAction.Sell, var))
  end

  signalcall(Market.onMarketBrowse, offers, var)
  return true
end

-- public functions
function initProtocol()
  connect(g_game, { onGameStart = MarketProtocol.registerProtocol,
                    onGameEnd = MarketProtocol.unregisterProtocol })

  -- reloading module
  if g_game.isOnline() then
    MarketProtocol.registerProtocol()
  end

  MarketProtocol.silent(false)
end

function terminateProtocol()
  disconnect(g_game, { onGameStart = MarketProtocol.registerProtocol,
                       onGameEnd = MarketProtocol.unregisterProtocol })

  -- reloading module
  MarketProtocol.unregisterProtocol()
  MarketProtocol = nil
end

function MarketProtocol.updateProtocol(_protocol)
  protocol = _protocol
end

function MarketProtocol.registerProtocol()
  if g_game.getFeature(GamePlayerMarket) then
    ProtocolGame.registerOpcode(GameServerOpcodes.GameServerMarketEnter, parseMarketEnter)
    ProtocolGame.registerOpcode(GameServerOpcodes.GameServerMarketLeave, parseMarketLeave)
    ProtocolGame.registerOpcode(GameServerOpcodes.GameServerMarketDetail, parseMarketDetail)
    ProtocolGame.registerOpcode(GameServerOpcodes.GameServerMarketBrowse, parseMarketBrowse)
  end
  MarketProtocol.updateProtocol(g_game.getProtocolGame())
end

function MarketProtocol.unregisterProtocol()
  if g_game.getFeature(GamePlayerMarket) then
    ProtocolGame.unregisterOpcode(GameServerOpcodes.GameServerMarketEnter, parseMarketEnter)
    ProtocolGame.unregisterOpcode(GameServerOpcodes.GameServerMarketLeave, parseMarketLeave)
    ProtocolGame.unregisterOpcode(GameServerOpcodes.GameServerMarketDetail, parseMarketDetail)
    ProtocolGame.unregisterOpcode(GameServerOpcodes.GameServerMarketBrowse, parseMarketBrowse)
  end
  MarketProtocol.updateProtocol(nil)
end

function MarketProtocol.silent(mode)
  silent = mode
end

-- sending protocols

function MarketProtocol.sendMarketLeave()
  if g_game.getFeature(GamePlayerMarket) then
    local msg = OutputMessage.create()
    msg:addU8(ClientOpcodes.ClientMarketLeave)
    send(msg)
  else
    g_logger.error('MarketProtocol.sendMarketLeave does not support the current protocol.')
  end
end

function MarketProtocol.sendMarketBrowse(browseId, tier)
  if not g_game.getFeature(GamePlayerMarket) then
    g_logger.error('MarketProtocol.sendMarketBrowse does not support the current protocol.')
    return
  end

  local msg = OutputMessage.create()
  msg:addU8(ClientOpcodes.ClientMarketBrowse)   -- 0xF5

  if isRubinot() then
    -- FUN_14033e830: u8 action; se action == 3 -> u32 itemId [+ u8 tier].
    --   1 = historico, 2 = minhas ofertas, 3 = browse de um item
    if browseId == MarketRequest.MyHistory then
      msg:addU8(1)
    elseif browseId == MarketRequest.MyOffers then
      msg:addU8(2)
    else
      msg:addU8(3)
      msg:addU32(browseId)
      if itemHasTier(browseId) then
        msg:addU8(tier or 0)
      end
    end
  else
    msg:addU16(browseId)
  end

  send(msg)
end

function MarketProtocol.sendMarketBrowseMyOffers()
  MarketProtocol.sendMarketBrowse(MarketRequest.MyOffers)
end

function MarketProtocol.sendMarketBrowseMyHistory()
  MarketProtocol.sendMarketBrowse(MarketRequest.MyHistory)
end

function MarketProtocol.sendMarketCreateOffer(type, spriteId, amount, price, anonymous, tier)
  if not g_game.getFeature(GamePlayerMarket) then
    g_logger.error('MarketProtocol.sendMarketCreateOffer does not support the current protocol.')
    return
  end

  local msg = OutputMessage.create()
  msg:addU8(ClientOpcodes.ClientMarketCreate)   -- 0xF6
  msg:addU8(type)

  if isRubinot() then
    -- FUN_14033eb90: u8 type, u32 itemId, [u8 tier], u16 amount, u64 price,
    -- u8 anonymous.
    msg:addU32(spriteId)
    if itemHasTier(spriteId) then
      msg:addU8(tier or 0)
    end
    msg:addU16(amount)
    msg:addU64(price)
  else
    msg:addU16(spriteId)
    msg:addU16(amount)
    msg:addU32(price)
  end

  msg:addU8(anonymous)
  send(msg)
end

function MarketProtocol.sendMarketCancelOffer(timestamp, counter)
  if not g_game.getFeature(GamePlayerMarket) then
    g_logger.error('MarketProtocol.sendMarketCancelOffer does not support the current protocol.')
    return
  end

  local msg = OutputMessage.create()
  msg:addU8(ClientOpcodes.ClientMarketCancel)   -- 0xF7
  msg:addU32(timestamp)
  if isRubinot() then
    msg:addU32(counter)   -- FUN_14033edd0: counter e u32 neste fork
  else
    msg:addU16(counter)
  end
  send(msg)
end

function MarketProtocol.sendMarketAcceptOffer(timestamp, counter, amount)
  if not g_game.getFeature(GamePlayerMarket) then
    g_logger.error('MarketProtocol.sendMarketAcceptOffer does not support the current protocol.')
    return
  end

  local msg = OutputMessage.create()
  msg:addU8(ClientOpcodes.ClientMarketAccept)   -- 0xF8
  msg:addU32(timestamp)
  if isRubinot() then
    msg:addU32(counter)   -- FUN_14033ea30: u32 timestamp, u32 counter, u16 amount
  else
    msg:addU16(counter)
  end
  msg:addU16(amount)
  send(msg)
end
