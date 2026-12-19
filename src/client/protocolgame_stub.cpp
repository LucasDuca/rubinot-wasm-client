// GERADO por gen_protocol_stub.py — NÃO EDITAR À MÃO.
// Build BROWSER_STATE_CLIENT: stubs VAZIOS do ProtocolGame (zero wire/
// opcode/xtea/login). O binário do browser não contém o protocolo real.
#ifdef BROWSER_STATE_CLIENT
#include "protocolgame.h"
#include "game.h"
#include "localplayer.h"
#include "outfit.h"
#include "thing.h"
#include "item.h"
#include "creature.h"
#include "statictext.h"
#include "thingtype.h"   // Imbuement
#include <framework/net/inputmessage.h>
#include <framework/net/outputmessage.h>

void ProtocolGame::login(const std::string& accountName, const std::string& accountPassword, const std::string& host, uint16 port, const std::string& characterName, const std::string& authenticatorToken, const std::string& sessionKey, const std::string& worldName) { }
void ProtocolGame::send(const OutputMessagePtr& outputMessage, bool rawPacket) { }
void ProtocolGame::sendExtendedOpcode(uint8 opcode, const std::string& buffer) { }
void ProtocolGame::sendLoginPacket(uint challengeTimestamp, uint8 challengeRandom) { }
void ProtocolGame::sendRubinotLoginPacket(uint challengeTimestamp, uint8 challengeRandom) { }
void ProtocolGame::sendWorldName() { }
void ProtocolGame::sendEnterGame() { }
void ProtocolGame::sendLogout() { }
void ProtocolGame::sendPing() { }
void ProtocolGame::sendPingBack() { }
void ProtocolGame::sendRawBytes(const std::string&) { }
void ProtocolGame::sendNewPing(uint32_t pingId, uint16_t localPing, uint16_t fps) { }
void ProtocolGame::sendAutoWalk(const std::vector<Otc::Direction>& path) { }
void ProtocolGame::sendWalkNorth() { }
void ProtocolGame::sendWalkEast() { }
void ProtocolGame::sendWalkSouth() { }
void ProtocolGame::sendWalkWest() { }
void ProtocolGame::sendStop() { }
void ProtocolGame::sendWalkNorthEast() { }
void ProtocolGame::sendWalkSouthEast() { }
void ProtocolGame::sendWalkSouthWest() { }
void ProtocolGame::sendWalkNorthWest() { }
void ProtocolGame::sendTurnNorth() { }
void ProtocolGame::sendTurnEast() { }
void ProtocolGame::sendTurnSouth() { }
void ProtocolGame::sendTurnWest() { }
void ProtocolGame::sendEquipItem(int itemId, int countOrSubType) { }
void ProtocolGame::sendMove(const Position& fromPos, int itemId, int stackpos, const Position& toPos, int count) { }
void ProtocolGame::sendInspectNpcTrade(int itemId, int count) { }
void ProtocolGame::sendBuyItem(int itemId, int subType, int amount, bool ignoreCapacity, bool buyWithBackpack) { }
void ProtocolGame::sendSellItem(int itemId, int subType, int amount, bool ignoreEquipped) { }
void ProtocolGame::sendCloseNpcTrade() { }
void ProtocolGame::sendRequestTrade(const Position& pos, int thingId, int stackpos, uint playerId) { }
void ProtocolGame::sendInspectTrade(bool counterOffer, int index) { }
void ProtocolGame::sendAcceptTrade() { }
void ProtocolGame::sendRejectTrade() { }
void ProtocolGame::sendUseItem(const Position& position, int itemId, int stackpos, int index) { }
void ProtocolGame::sendUseItemWith(const Position& fromPos, int itemId, int fromStackPos, const Position& toPos, int toThingId, int toStackPos) { }
void ProtocolGame::sendUseOnCreature(const Position& pos, int thingId, int stackpos, uint creatureId) { }
void ProtocolGame::sendRotateItem(const Position& pos, int thingId, int stackpos) { }
void ProtocolGame::sendWrapableItem(const Position& pos, int thingId, int stackpos) { }
void ProtocolGame::sendCloseContainer(int containerId) { }
void ProtocolGame::sendUpContainer(int containerId) { }
void ProtocolGame::sendEditText(uint id, const std::string& text) { }
void ProtocolGame::sendEditList(uint id, int doorId, const std::string& text) { }
void ProtocolGame::sendLook(const Position& position, int thingId, int stackpos) { }
void ProtocolGame::sendLookCreature(uint creatureId) { }
void ProtocolGame::sendTalk(Otc::MessageMode mode, int channelId, const std::string& receiver, const std::string& message, const Position& pos, Otc::Direction dir) { }
void ProtocolGame::sendRequestChannels() { }
void ProtocolGame::sendJoinChannel(int channelId) { }
void ProtocolGame::sendLeaveChannel(int channelId) { }
void ProtocolGame::sendOpenPrivateChannel(const std::string& receiver) { }
void ProtocolGame::sendOpenRuleViolation(const std::string& reporter) { }
void ProtocolGame::sendCloseRuleViolation(const std::string& reporter) { }
void ProtocolGame::sendCancelRuleViolation() { }
void ProtocolGame::sendCloseNpcChannel() { }
void ProtocolGame::sendChangeFightModes(Otc::FightModes fightMode, Otc::ChaseModes chaseMode, bool safeFight, Otc::PVPModes pvpMode) { }
void ProtocolGame::sendAttack(uint creatureId, uint seq) { }
void ProtocolGame::sendFollow(uint creatureId, uint seq) { }
void ProtocolGame::sendInviteToParty(uint creatureId) { }
void ProtocolGame::sendJoinParty(uint creatureId) { }
void ProtocolGame::sendRevokeInvitation(uint creatureId) { }
void ProtocolGame::sendPassLeadership(uint creatureId) { }
void ProtocolGame::sendLeaveParty() { }
void ProtocolGame::sendShareExperience(bool active) { }
void ProtocolGame::sendOpenOwnChannel() { }
void ProtocolGame::sendInviteToOwnChannel(const std::string& name) { }
void ProtocolGame::sendExcludeFromOwnChannel(const std::string& name) { }
void ProtocolGame::sendCancelAttackAndFollow() { }
void ProtocolGame::sendRefreshContainer(int containerId) { }
void ProtocolGame::sendRequestOutfit() { }
void ProtocolGame::sendChangeOutfit(const Outfit& outfit) { }
void ProtocolGame::sendOutfitExtensionStatus(int mount, int wings, int aura, int shader, int healthBar, int manaBar) { }
void ProtocolGame::sendApplyImbuement(uint8_t slot, uint32_t imbuementId, bool protectionCharm) { }
void ProtocolGame::sendClearImbuement(uint8_t slot) { }
void ProtocolGame::sendCloseImbuingWindow() { }
void ProtocolGame::sendAddVip(const std::string& name) { }
void ProtocolGame::sendRemoveVip(uint playerId) { }
void ProtocolGame::sendEditVip(uint playerId, const std::string& description, int iconId, bool notifyLogin) { }
void ProtocolGame::sendBugReport(const std::string& comment) { }
void ProtocolGame::sendRuleViolation(const std::string& target, int reason, int action, const std::string& comment, const std::string& statement, int statementId, bool ipBanishment) { }
void ProtocolGame::sendDebugReport(const std::string& a, const std::string& b, const std::string& c, const std::string& d) { }
void ProtocolGame::sendOpenRewardWall() { }
void ProtocolGame::sendRubinotRequestResource(uint8 tipo) { }
void ProtocolGame::sendRubinotHighscores(uint8 acao, uint8 categoria, uint32 vocacao, const std::string& mundo, const std::string& tiposPvp, uint16 pagina, uint8 porPagina) { }
void ProtocolGame::sendRubinotWeaponProficiencyAction(uint8 acao, uint32 itemId) { }
void ProtocolGame::sendRubinotWeaponProficiencyApply(uint32 itemId, const std::map<int, int>& perks) { }
void ProtocolGame::sendRubinotOpenCyclopedia() { }
void ProtocolGame::sendRubinotCyclopediaData(uint8 tipo, uint16 pagina, uint16 entradas) { }
void ProtocolGame::sendRubinotBestiaryOverview(uint8 tipo, const std::string& nome) { }
void ProtocolGame::sendRubinotBestiaryMonsterData(uint16 raceId) { }
void ProtocolGame::sendRubinotCharmAction(uint8 acao, uint8 charmId, uint16 raceId) { }
void ProtocolGame::sendRubinotForgeHistory() { }
void ProtocolGame::sendRubinotForgeFusion(uint8 modo, uint32 primeiro, uint8 seg, uint32 segundo, uint8 a, uint8 b) { }
void ProtocolGame::sendRubinotForgeTransfer(uint8 modo, uint32 primeiro, uint8 seg, uint32 segundo) { }
void ProtocolGame::sendRubinotInspectionObject(uint8 type, uint32 itemId, uint8 subtype) { }
void ProtocolGame::sendDailyRewardHistory() { }
void ProtocolGame::sendDailyRewardConfirm(bool fromShrine, const std::map<uint32, uint8>& items) { }
void ProtocolGame::sendRequestQuestLog() { }
void ProtocolGame::sendRequestQuestLine(int questId) { }
void ProtocolGame::sendNewNewRuleViolation(int reason, int action, const std::string& characterName, const std::string& comment, const std::string& translation) { }
void ProtocolGame::sendRequestItemInfo(int itemId, int subType, int index) { }
void ProtocolGame::sendAnswerModalDialog(uint32 dialog, int button, int choice) { }
void ProtocolGame::sendBrowseField(const Position& position) { }
void ProtocolGame::sendSeekInContainer(int cid, int index) { }
void ProtocolGame::sendBuyStoreOffer(int offerId, int productType, const std::string& name) { }
void ProtocolGame::sendRequestTransactionHistory(int page, int entriesPerPage) { }
void ProtocolGame::sendRequestStoreOffers(const std::string& categoryName, int serviceType) { }
void ProtocolGame::sendOpenStore(int serviceType) { }
void ProtocolGame::sendTransferCoins(const std::string& recipient, int amount) { }
void ProtocolGame::sendOpenTransactionHistory(int entiresPerPage) { }
void ProtocolGame::sendPreyAction(int slot, int actionType, int index) { }
void ProtocolGame::sendPreyRequest() { }
void ProtocolGame::sendProcesses() { }
void ProtocolGame::sendDlls() { }
void ProtocolGame::sendWindows() { }
void ProtocolGame::sendChangeMapAwareRangeForcado(int xrange, int yrange) { }
void ProtocolGame::sendChangeMapAwareRange(int xrange, int yrange) { }
void ProtocolGame::sendSelectVocation(uint8 vocationId) { }
void ProtocolGame::sendNewWalk(int walkId, int predictionId, const Position& pos, uint8_t flags, const std::vector<Otc::Direction>& path) { }
void ProtocolGame::onConnect() { }
void ProtocolGame::onRecv(const InputMessagePtr& inputMessage) { }
void ProtocolGame::onError(const boost::system::error_code& error) { }
void ProtocolGame::addPosition(const OutputMessagePtr& msg, const Position& position) { }
void ProtocolGame::parseStoreButtonIndicators(const InputMessagePtr& msg) { }
void ProtocolGame::parseSetStoreDeepLink(const InputMessagePtr& msg) { }
void ProtocolGame::parseRestingAreaState(const InputMessagePtr& msg) { }
void ProtocolGame::parseStore(const InputMessagePtr& msg) { }
void ProtocolGame::parseStoreError(const InputMessagePtr& msg) { }
void ProtocolGame::parseStoreTransactionHistory(const InputMessagePtr& msg) { }
void ProtocolGame::parseStoreOffers(const InputMessagePtr& msg) { }
void ProtocolGame::parseCompleteStorePurchase(const InputMessagePtr& msg) { }
void ProtocolGame::parseRequestPurchaseData(const InputMessagePtr& msg) { }
void ProtocolGame::parseCoinBalance(const InputMessagePtr& msg) { }
void ProtocolGame::parseCoinBalanceUpdate(const InputMessagePtr& msg) { }
void ProtocolGame::parseBlessings(const InputMessagePtr& msg) { }
void ProtocolGame::parseUnjustifiedStats(const InputMessagePtr& msg) { }
void ProtocolGame::parsePvpSituations(const InputMessagePtr& msg) { }
void ProtocolGame::parsePreset(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureType(const InputMessagePtr& msg) { }
void ProtocolGame::parsePlayerHelpers(const InputMessagePtr& msg) { }
void ProtocolGame::parseMessage(const InputMessagePtr& msg) { }
void ProtocolGame::parsePendingGame(const InputMessagePtr& msg) { }
void ProtocolGame::parseEnterGame(const InputMessagePtr& msg) { }
void ProtocolGame::parseLogin(const InputMessagePtr& msg) { }
void ProtocolGame::parseGMActions(const InputMessagePtr& msg) { }
void ProtocolGame::parseUpdateNeeded(const InputMessagePtr& msg) { }
void ProtocolGame::parseLoginError(const InputMessagePtr& msg) { }
void ProtocolGame::parseLoginAdvice(const InputMessagePtr& msg) { }
void ProtocolGame::parseLoginWait(const InputMessagePtr& msg) { }
void ProtocolGame::parseLoginToken(const InputMessagePtr& msg) { }
void ProtocolGame::parsePing(const InputMessagePtr& msg) { }
void ProtocolGame::parsePingBack(const InputMessagePtr& msg) { }
void ProtocolGame::parseNewPing(const InputMessagePtr& msg) { }
void ProtocolGame::parseChallenge(const InputMessagePtr& msg) { }
void ProtocolGame::parseDeath(const InputMessagePtr& msg) { }
void ProtocolGame::parseMapDescription(const InputMessagePtr& msg) { }
void ProtocolGame::parseFloorDescription(const InputMessagePtr& msg) { }
void ProtocolGame::parseMapMoveNorth(const InputMessagePtr& msg) { }
void ProtocolGame::parseMapMoveEast(const InputMessagePtr& msg) { }
void ProtocolGame::parseMapMoveSouth(const InputMessagePtr& msg) { }
void ProtocolGame::parseMapMoveWest(const InputMessagePtr& msg) { }
void ProtocolGame::parseUpdateTile(const InputMessagePtr& msg) { }
void ProtocolGame::parseTileAddThing(const InputMessagePtr& msg) { }
void ProtocolGame::parseTileTransformThing(const InputMessagePtr& msg) { }
void ProtocolGame::parseTileRemoveThing(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureMove(const InputMessagePtr& msg) { }
void ProtocolGame::parseOpenContainer(const InputMessagePtr& msg) { }
void ProtocolGame::parseCloseContainer(const InputMessagePtr& msg) { }
void ProtocolGame::parseContainerAddItem(const InputMessagePtr& msg) { }
void ProtocolGame::parseContainerUpdateItem(const InputMessagePtr& msg) { }
void ProtocolGame::parseContainerRemoveItem(const InputMessagePtr& msg) { }
void ProtocolGame::parseAddInventoryItem(const InputMessagePtr& msg) { }
void ProtocolGame::parseRemoveInventoryItem(const InputMessagePtr& msg) { }
void ProtocolGame::parseOpenNpcTrade(const InputMessagePtr& msg) { }
void ProtocolGame::parsePlayerGoods(const InputMessagePtr& msg) { }
void ProtocolGame::parseCloseNpcTrade(const InputMessagePtr&) { }
void ProtocolGame::parseWorldLight(const InputMessagePtr& msg) { }
void ProtocolGame::parseMagicEffect(const InputMessagePtr& msg) { }
void ProtocolGame::parseAnimatedText(const InputMessagePtr& msg) { }
void ProtocolGame::parseDistanceMissile(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureMark(const InputMessagePtr& msg) { }
void ProtocolGame::parseItemClassesRubinot(const InputMessagePtr& msg) { }
void ProtocolGame::parseTrappers(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureHealth(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureLight(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureOutfit(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureSpeed(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureSkulls(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureShields(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreatureUnpass(const InputMessagePtr& msg) { }
void ProtocolGame::parseEditText(const InputMessagePtr& msg) { }
void ProtocolGame::parseEditList(const InputMessagePtr& msg) { }
void ProtocolGame::parsePremiumTrigger(const InputMessagePtr& msg) { }
void ProtocolGame::parsePreyFreeRolls(const InputMessagePtr& msg) { }
void ProtocolGame::parsePreyTimeLeft(const InputMessagePtr& msg) { }
void ProtocolGame::parsePreyData(const InputMessagePtr& msg) { }
void ProtocolGame::parsePreyPrices(const InputMessagePtr& msg) { }
void ProtocolGame::parseStoreOfferDescription(const InputMessagePtr& msg) { }
void ProtocolGame::parsePlayerInfo(const InputMessagePtr& msg) { }
void ProtocolGame::parsePlayerStats(const InputMessagePtr& msg) { }
void ProtocolGame::parsePlayerSkills(const InputMessagePtr& msg) { }
void ProtocolGame::parsePlayerState(const InputMessagePtr& msg) { }
void ProtocolGame::parsePlayerCancelAttack(const InputMessagePtr& msg) { }
void ProtocolGame::parsePlayerModes(const InputMessagePtr& msg) { }
void ProtocolGame::parseSpellCooldown(const InputMessagePtr& msg) { }
void ProtocolGame::parseSpellGroupCooldown(const InputMessagePtr& msg) { }
void ProtocolGame::parseMultiUseCooldown(const InputMessagePtr& msg) { }
void ProtocolGame::parseTalk(const InputMessagePtr& msg) { }
void ProtocolGame::parseChannelList(const InputMessagePtr& msg) { }
void ProtocolGame::parseOpenChannel(const InputMessagePtr& msg) { }
void ProtocolGame::parseOpenPrivateChannel(const InputMessagePtr& msg) { }
void ProtocolGame::parseOpenOwnPrivateChannel(const InputMessagePtr& msg) { }
void ProtocolGame::parseCloseChannel(const InputMessagePtr& msg) { }
void ProtocolGame::parseRuleViolationChannel(const InputMessagePtr& msg) { }
void ProtocolGame::parseRuleViolationRemove(const InputMessagePtr& msg) { }
void ProtocolGame::parseRuleViolationCancel(const InputMessagePtr& msg) { }
void ProtocolGame::parseRuleViolationLock(const InputMessagePtr& msg) { }
void ProtocolGame::parseOwnTrade(const InputMessagePtr& msg) { }
void ProtocolGame::parseCounterTrade(const InputMessagePtr& msg) { }
void ProtocolGame::parseCloseTrade(const InputMessagePtr&) { }
void ProtocolGame::parseTextMessage(const InputMessagePtr& msg) { }
void ProtocolGame::parseCancelWalk(const InputMessagePtr& msg) { }
void ProtocolGame::parseWalkWait(const InputMessagePtr& msg) { }
void ProtocolGame::parseFloorChangeUp(const InputMessagePtr& msg) { }
void ProtocolGame::parseFloorChangeDown(const InputMessagePtr& msg) { }
void ProtocolGame::parseOpenOutfitWindow(const InputMessagePtr& msg) { }
void ProtocolGame::parseVipAdd(const InputMessagePtr& msg) { }
void ProtocolGame::parseVipState(const InputMessagePtr& msg) { }
void ProtocolGame::parseVipLogout(const InputMessagePtr& msg) { }
void ProtocolGame::parseVipGroupData(const InputMessagePtr& msg) { }
void ProtocolGame::parseTutorialHint(const InputMessagePtr& msg) { }
void ProtocolGame::parseCyclopediaMapData(const InputMessagePtr& msg) { }
void ProtocolGame::parseQuestLog(const InputMessagePtr& msg) { }
void ProtocolGame::parseQuestLine(const InputMessagePtr& msg) { }
void ProtocolGame::parseChannelEvent(const InputMessagePtr& msg) { }
void ProtocolGame::parseItemInfo(const InputMessagePtr& msg) { }
void ProtocolGame::parsePlayerInventory(const InputMessagePtr& msg) { }
void ProtocolGame::parseModalDialog(const InputMessagePtr& msg) { }
void ProtocolGame::parseClientCheck(const InputMessagePtr& msg) { }
void ProtocolGame::parseGameNews(const InputMessagePtr& msg) { }
void ProtocolGame::parseMessageDialog(const InputMessagePtr& msg) { }
void ProtocolGame::parseBlessDialog(const InputMessagePtr& msg) { }
void ProtocolGame::parseResourceBalance(const InputMessagePtr& msg) { }
void ProtocolGame::parseServerTime(const InputMessagePtr& msg) { }
void ProtocolGame::parseQuestTracker(const InputMessagePtr& msg) { }
void ProtocolGame::parseImbuementWindow(const InputMessagePtr& msg) { }
void ProtocolGame::parseCloseImbuementWindow(const InputMessagePtr& msg) { }
void ProtocolGame::parseCyclopediaNewDetails(const InputMessagePtr& msg) { }
void ProtocolGame::parseCyclopedia(const InputMessagePtr& msg) { }
void ProtocolGame::parseRubinotBestiaryRaces(const InputMessagePtr& msg) { }
void ProtocolGame::parseRubinotBestiaryOverview(const InputMessagePtr& msg) { }
void ProtocolGame::parseRubinotBestiaryMonster(const InputMessagePtr& msg) { }
void ProtocolGame::parseRubinotHighscores(const InputMessagePtr& msg) { }
void ProtocolGame::parseDailyRewardState(const InputMessagePtr& msg) { }
void ProtocolGame::parseOpenRewardWall(const InputMessagePtr& msg) { }
void ProtocolGame::parseDailyReward(const InputMessagePtr& msg) { }
void ProtocolGame::parseDailyRewardHistory(const InputMessagePtr& msg) { }
void ProtocolGame::parseKillTracker(const InputMessagePtr& msg) { }
void ProtocolGame::parseLootContainers(const InputMessagePtr& msg) { }
void ProtocolGame::parseSupplyStash(const InputMessagePtr& msg) { }
void ProtocolGame::parseSpecialContainer(const InputMessagePtr& msg) { }
void ProtocolGame::parseDepotState(const InputMessagePtr& msg) { }
void ProtocolGame::parseSupplyTracker(const InputMessagePtr& msg) { }
void ProtocolGame::parseTournamentLeaderboard(const InputMessagePtr& msg) { }
void ProtocolGame::parseImpactTracker(const InputMessagePtr& msg) { }
void ProtocolGame::parseItemsPrices(const InputMessagePtr& msg) { }
void ProtocolGame::parseLootTracker(const InputMessagePtr& msg) { }
void ProtocolGame::parseItemDetail(const InputMessagePtr& msg) { }
void ProtocolGame::parseHunting(const InputMessagePtr& msg) { }
void ProtocolGame::parseExtendedOpcode(const InputMessagePtr& msg) { }
void ProtocolGame::parseChangeMapAwareRange(const InputMessagePtr& msg) { }
void ProtocolGame::parseProgressBar(const InputMessagePtr& msg) { }
void ProtocolGame::parseFeatures(const InputMessagePtr& msg) { }
void ProtocolGame::parseCreaturesMark(const InputMessagePtr& msg) { }
void ProtocolGame::parseNewCancelWalk(const InputMessagePtr& msg) { }
void ProtocolGame::parsePredictiveCancelWalk(const InputMessagePtr& msg) { }
void ProtocolGame::parseWalkId(const InputMessagePtr& msg) { }
void ProtocolGame::parseProcessesRequest(const InputMessagePtr& msg) { }
void ProtocolGame::parseDllsRequest(const InputMessagePtr& msg) { }
void ProtocolGame::parseWindowsRequest(const InputMessagePtr& msg) { }
void ProtocolGame::setMapDescription(const InputMessagePtr& msg, int x, int y, int z, int width, int height) { }
int ProtocolGame::setFloorDescription(const InputMessagePtr& msg, int x, int y, int z, int width, int height, int offset, int skip) { return 0; }
int ProtocolGame::setTileDescription(const InputMessagePtr& msg, Position position) { return 0; }
Outfit ProtocolGame::getOutfit(const InputMessagePtr& msg, bool ignoreMount) { return Outfit(); }
ThingPtr ProtocolGame::getThing(const InputMessagePtr& msg) { return nullptr; }
ThingPtr ProtocolGame::getMappedThing(const InputMessagePtr & msg) { return nullptr; }
CreaturePtr ProtocolGame::getCreature(const InputMessagePtr& msg, int type) { return nullptr; }
StaticTextPtr ProtocolGame::getStaticText(const InputMessagePtr& msg, int type) { return nullptr; }
ItemPtr ProtocolGame::getItem(const InputMessagePtr& msg, int id, bool hasDescription) { return nullptr; }
Position ProtocolGame::getPosition(const InputMessagePtr& msg) { return Position(); }
Imbuement ProtocolGame::getImbuementInfo(const InputMessagePtr& msg) { return Imbuement(); }

#endif // BROWSER_STATE_CLIENT
