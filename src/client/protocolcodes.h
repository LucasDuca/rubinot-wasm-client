/*
 * Copyright (c) 2010-2017 OTClient <https://github.com/edubart/otclient>
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 * OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 * THE SOFTWARE.
 */

#ifndef PROTOCOLCODES_H
#define PROTOCOLCODES_H

#include "global.h"

namespace Proto {
    enum LoginServerOpts {
        LoginServerError = 10,
        LoginServerMotd = 20,
        LoginServerUpdateNeeded = 30,
        LoginServerCharacterList = 100
    };

    enum ItemOpcode {
        StaticText = 96,
        UnknownCreature = 97,
        OutdatedCreature = 98,
        Creature = 99
    };

    enum GameServerOpcodes : uint8
    {
        GameServerLoginOrPendingState       = 10,
        GameServerGMActions                 = 11,
        GameServerEnterGame                 = 15,
        GameServerUpdateNeeded              = 17,
        GameServerLoginError                = 20,
        GameServerLoginAdvice               = 21,
        GameServerLoginWait                 = 22,
        GameServerLoginSuccess              = 23,
        GameServerLoginToken                = 24,
        GameServerStoreButtonIndicators     = 25, // 1097
        GameServerPingBack                  = 29,
        GameServerPing                      = 30,
        GameServerChallenge                 = 31,
        GameServerDeath                     = 40,
        GameServerSupplyStash               = 41,
        GameServerSpecialContainer          = 42,

        // all in game opcodes must be greater than 50
        GameServerFirstGameOpcode           = 50,

        // otclient ONLY
        GameServerExtendedOpcode            = 50,
        GameServerProgressBar               = 59,

        // NOTE: add any custom opcodes in this range
        // OTClientV8 64-79
        GameServerNewPing                   = 64,
        GameServerChangeMapAwareRange       = 66,

        GameServerFeatures                  = 67,

        GameServerNewCancelWalk             = 69,
        GameServerPredictiveCancelWalk      = 70,
        GameServerWalkId                    = 71,

        GameServerFloorDescription          = 75,

        GameServerProcessesRequest          = 80,
        GameServerDllsRequest               = 81,
        GameServerWindowsRequests           = 82,

        GameServerClientCheck               = 99,

        // original tibia ONLY
        GameServerFullMap                   = 100,
        GameServerMapTopRow                 = 101,
        GameServerMapRightRow               = 102,
        GameServerMapBottomRow              = 103,
        GameServerMapLeftRow                = 104,
        GameServerUpdateTile                = 105,
        GameServerCreateOnMap               = 106,
        GameServerChangeOnMap               = 107,
        GameServerDeleteOnMap               = 108,
        GameServerMoveCreature              = 109,
        GameServerOpenContainer             = 110,
        GameServerCloseContainer            = 111,
        GameServerCreateContainer           = 112,
        GameServerChangeInContainer         = 113,
        GameServerDeleteInContainer         = 114,
        GameServerItemDetail                = 118,
        GameServerSetInventory              = 120,
        GameServerDeleteInventory           = 121,
        GameServerOpenNpcTrade              = 122,
        GameServerPlayerGoods               = 123,
        GameServerCloseNpcTrade             = 124,
        GameServerOwnTrade                  = 125,
        GameServerCounterTrade              = 126,
        GameServerCloseTrade                = 127,
        GameServerAmbient                   = 130,
        GameServerGraphicalEffect           = 131,
        GameServerTextEffect                = 132,
        GameServerMissleEffect              = 133,
        GameServerMarkCreature              = 134,
        GameServerTrappers                  = 135,
        GameServerCreatureHealth            = 140,
        GameServerCreatureLight             = 141,
        GameServerCreatureOutfit            = 142,
        GameServerCreatureSpeed             = 143,
        GameServerCreatureSkull             = 144,
        GameServerCreatureParty             = 145,
        GameServerCreatureUnpass            = 146,
        GameServerCreatureMarks             = 147,
        GameServerPlayerHelpers             = 148,
        GameServerCreatureType              = 149,
        GameServerEditText                  = 150,
        GameServerEditList                  = 151,
        GameServerNews                      = 152,
        GameUnkown154                       = 154,
        GameServerBlessDialog               = 155,
        GameServerBlessings                 = 156,
        GameServerPreset                    = 157,
        GameServerPremiumTrigger            = 158, // 1038
        GameServerPlayerDataBasic           = 159, // 950
        GameServerPlayerData                = 160,
        GameServerPlayerSkills              = 161,
        GameServerPlayerState               = 162,
        GameServerClearTarget               = 163,
        GameServerPlayerModes               = 167,
        GameServerSpellDelay                = 164, // 870
        GameServerSpellGroupDelay           = 165, // 870
        GameServerMultiUseDelay             = 166, // 870
        GameServerSetStoreDeepLink          = 168, // 1097
        GameServerRestingAreaState          = 169,
        GameServerTalk                      = 170,
        GameServerChannels                  = 171,
        GameServerOpenChannel               = 172,
        GameServerOpenPrivateChannel        = 173,
        GameServerRuleViolationChannel      = 174,
        GameServerRuleViolationRemove       = 175,
        GameServerRuleViolationCancel       = 176,
        GameServerRuleViolationLock         = 177,
        GameServerOpenOwnChannel            = 178,
        GameServerCloseChannel              = 179,
        GameServerTextMessage               = 180,
        GameServerCancelWalk                = 181,
        GameServerWalkWait                  = 182,
        GameServerUnjustifiedStats          = 183,
        GameServerPvpSituations             = 184,
        GameServerHunting                   = 187,
        GameServerFloorChangeUp             = 190,
        GameServerFloorChangeDown           = 191,
        GameServerLootContainers            = 192,
        GameServerTournamentLeaderboard     = 197,
        GameServerChooseOutfit              = 200,
        GameServerImpactTracker             = 204,
        GameServerItemsPrices               = 205,
        GameServerSupplyTracker             = 206,
        GameServerLootTracker               = 207,
        GameServerQuestTracker              = 208,
        GameServerKillTracker               = 209,
        GameServerVipAdd                    = 210,
        GameServerVipState                  = 211,
        GameServerVipLogoutOrGroupData      = 212,
        // [BESTIARY] 0xD5: lista de racas da Bestiary. Formato confirmado no wire:
        // u16 quantidade | por raca: string nome + u16 total + u16 conhecidos.
        GameServerRubinotBestiaryRaces      = 213,
        // [BESTIARY] 0xD6: lista de monstros de UMA raca (resposta ao clique).
        // Formato do wire: string nomeDaRaca | u16 quantidade | por monstro 8
        // bytes: u16 id, u8 (0), u8 nivel, u8 dificuldade, u8 ocorrencia, u16 extra.
        GameServerRubinotBestiaryOverview   = 214,
        // [BESTIARY] 0xD7: dados de UM monstro (resposta ao clique). Traz o NOME,
        // progresso de kills e a lista de loot. Formato do wire ja lido:
        //   u16 raceId | string nome | u32 nivel | u8 | u32 kills |
        //   u16 primeiro | u16 segundo | u16 terceiro | u8 dificuldade |
        //   u16 ocorrencia | u8 nLoot | por loot: u32 itemId u16 raridade string u8
        GameServerRubinotBestiaryMonster    = 215,
        GameServerCyclopediaNewDetails      = 217,
        GameServerCyclopedia                = 218,
        GameServerTutorialHint              = 220,
        GameServerCyclopediaMapData         = 221,
        GameServerDailyRewardState          = 222,
        GameServerCoinBalance               = 223,
        GameServerStoreError                = 224, // 1080
        GameServerRequestPurchaseData       = 225, // 1080
        GameServerOpenRewardWall            = 226,
        GameServerDailyReward               = 228,
        GameServerDailyRewardHistory        = 229,
        GameServerPreyFreeRolls             = 230,
        GameServerPreyTimeLeft              = 231,
        GameServerPreyData                  = 232,
        GameServerPreyPrices                = 233,
        GameServerStoreOfferDescription     = 234,
        GameServerImbuementWindow           = 235,
        GameServerCloseImbuementWindow      = 236,
        GameServerMessageDialog             = 237,
        GameServerResourceBalance           = 238,
        GameServerTime                      = 239,
        GameServerQuestLog                  = 240,
        GameServerQuestLine                 = 241,
        GameServerCoinBalanceUpdate         = 242,
        GameServerChannelEvent              = 243, // 910
        GameServerItemInfo                  = 244, // 910
        GameServerPlayerInventory           = 245, // 910
        GameServerMarketEnter               = 246, // 944
        GameServerMarketLeave               = 247, // 944
        GameServerMarketDetail              = 248, // 944
        GameServerMarketBrowse              = 249, // 944
        GameServerModalDialog               = 250, // 960
        GameServerStore                     = 251, // 1080
        GameServerStoreOffers               = 252, // 1080
        GameServerStoreTransactionHistory   = 253, // 1080
        GameServerStoreCompletePurchase     = 254  // 1080
    };

    enum ClientOpcodes : uint8
    {
        ClientEnterAccount                  = 1,
        ClientPendingGame                   = 10,
        ClientEnterGame                     = 15,
        ClientLeaveGame                     = 20,
        ClientPing                          = 29,
        ClientPingBack                      = 30,
        
        // all in game opcodes must be equal or greater than 50
        ClientFirstGameOpcode               = 50,

        // otclient ONLY
        ClientExtendedOpcode                = 50,

        // NOTE: add any custom opcodes in this range

        // OTClientV8 64-79
        ClientNewPing                       = 64,
        ClientChangeMapAwareRange           = 66,

        ClientNewWalk                       = 69,

        ClientProcessesResponse             = 80,
        ClientDllsResponse                  = 81,
        ClientWindowsResponse               = 82,

        // original tibia ONLY
        ClientAutoWalk                      = 100,
        ClientWalkNorth                     = 101,
        ClientWalkEast                      = 102,
        ClientWalkSouth                     = 103,
        ClientWalkWest                      = 104,
        ClientStop                          = 105,
        ClientWalkNorthEast                 = 106,
        ClientWalkSouthEast                 = 107,
        ClientWalkSouthWest                 = 108,
        ClientWalkNorthWest                 = 109,
        // RubinOT (Cellenium): botao "Select <vocacao>" da TVocationWindow, que
        // no client oficial e C++ nativo. 110 e buraco no protocolo padrao e o
        // sitio e unico em toda a .text do rubinot_dx.exe (escrito em 0x1406794EE).
        ClientRubinotSelectVocation         = 110,
        ClientTurnNorth                     = 111,
        ClientTurnEast                      = 112,
        ClientTurnSouth                     = 113,
        ClientTurnWest                      = 114,
        ClientEquipItem                     = 119, // 910
        ClientMove                          = 120,
        ClientInspectNpcTrade               = 121,
        ClientBuyItem                       = 122,
        ClientSellItem                      = 123,
        ClientCloseNpcTrade                 = 124,
        ClientRequestTrade                  = 125,
        ClientInspectTrade                  = 126,
        ClientAcceptTrade                   = 127,
        ClientRejectTrade                   = 128,
        ClientUseItem                       = 130,
        ClientUseItemWith                   = 131,
        ClientUseOnCreature                 = 132,
        ClientRotateItem                    = 133,
        ClientCloseContainer                = 135,
        ClientUpContainer                   = 136,
        ClientEditText                      = 137,
        ClientEditList                      = 138,
        ClientWrapableItem                  = 139,
        ClientLook                          = 140,
        ClientLookCreature                  = 141,
        ClientTalk                          = 150,
        ClientRequestChannels               = 151,
        ClientJoinChannel                   = 152,
        ClientLeaveChannel                  = 153,
        ClientOpenPrivateChannel            = 154,
        ClientOpenRuleViolation             = 155,
        ClientCloseRuleViolation            = 156,
        ClientCancelRuleViolation           = 157,
        ClientCloseNpcChannel               = 158,
        ClientChangeFightModes              = 160,
        ClientAttack                        = 161,
        ClientFollow                        = 162,
        ClientInviteToParty                 = 163,
        ClientJoinParty                     = 164,
        ClientRevokeInvitation              = 165,
        ClientPassLeadership                = 166,
        ClientLeaveParty                    = 167,
        ClientShareExperience               = 168,
        ClientDisbandParty                  = 169,
        ClientOpenOwnChannel                = 170,
        ClientInviteToOwnChannel            = 171,
        ClientExcludeFromOwnChannel         = 172,
        ClientCancelAttackAndFollow         = 190,
        ClientUpdateTile                    = 201,
        ClientRefreshContainer              = 202,
        ClientBrowseField                   = 203,
        ClientSeekInContainer               = 204,
        ClientRequestOutfit                 = 210,
        ClientChangeOutfit                  = 211,
        ClientMount                         = 212, // 870
        ApplyImbuemente                     = 213,
        ClearingImbuement                   = 214,
        CloseImbuingWindow                  = 215,
        // Daily reward (RubinOT). Lidos do binario oficial (rubinot_dx.exe) com
        // IDA: a regiao de registro dos binds Lua tem, por bloco,
        // "lea rdx,<nome>" seguido de "lea r9,<funcao>" e o call. As funcoes
        // gravam o opcode com "mov byte ptr [rax+rbx+64h], <imm>":
        //   openDailyReward    -> sub_14086EDB0, 0xD8
        //   dailyRewardHistory -> sub_14086EE80, 0xD9
        //   dailyRewardConfirm -> sub_14086EF50, 0xDA
        // Sao contiguos, o que bate com um grupo de feature. NAO chutados.
        ClientOpenRewardWall                = 216, // 0xD8
        ClientDailyRewardHistory            = 217, // 0xD9
        ClientDailyRewardConfirm            = 218, // 0xDA
        ClientAddVip                        = 220,
        ClientRemoveVip                     = 221,
        ClientEditVip                       = 222,
        ClientBugReport                     = 230,
        ClientRuleViolation                 = 231,
        ClientDebugReport                   = 232,
        ClientPreyAction                    = 235,
        ClientPreyRequest                   = 237,
        ClientTransferCoins                 = 239, // 1080
        ClientRequestQuestLog               = 240,
        ClientRequestQuestLine              = 241,
        ClientNewRuleViolation              = 242, // 910
        ClientRequestItemInfo               = 243, // 910
        ClientMarketLeave                   = 244, // 944
        ClientMarketBrowse                  = 245, // 944
        ClientMarketCreate                  = 246, // 944
        ClientMarketCancel                  = 247, // 944
        ClientMarketAccept                  = 248, // 944
        ClientAnswerModalDialog             = 249, // 960
        ClientOpenStore                     = 250, // 1080
        ClientRequestStoreOffers            = 251, // 1080
        ClientBuyStoreOffer                 = 252, // 1080
        ClientOpenTransactionHistory        = 253, // 1080
        ClientRequestTransactionHistory     = 254, // 1080

        // ---- RubinOT ----------------------------------------------------
        // Extraidos do rubinot_dx.exe por analise estatica; o metodo e a
        // tabela completa estao em docs/OPCODES-RUBINOT-EXTRAIDOS.md.
        //
        // ATENCAO ao 0xED: na base OTCv8 esse valor e ClientPreyRequest. No
        // RubinOT ele e "requestResource". Sao servidores diferentes com o
        // mesmo numero, entao a constante vai separada de proposito -- nao
        // unifique com a de cima.
        ClientRubinotRequestResource        = 0xED,
        ClientRubinotForgeAction            = 0xBF, // sub 0x00 fusion, 0x01 transfer
        ClientRubinotForgeHistory           = 0xC0,
        // Inspecao de objeto (cyclopedia/npctrade). Formato revertido do
        // rubinot_dx.exe (Game::sendInspectionObject @0x140872F90):
        // [0xCD][type u8][itemId u32][subtype u8]. type=3 = item; a resposta
        // vem no 0x76 (Inspection), parseado em modules/game_protocol.
        ClientRubinotInspectObject          = 0xCD,
        ClientRubinotOpenDestinyWheel       = 0x61,
        ClientRubinotApplyWheelPoints       = 0x62,
        ClientRubinotGemAtelierAction       = 0xE7,
        ClientRubinotHighscores             = 0xB1,
        ClientRubinotWeaponProficiency      = 0xB3,
        ClientRubinotOpenCyclopedia         = 0xE1,
        ClientRubinotCyclopediaData         = 0xE5,
        ClientRubinotBestiaryOverview       = 0xE2, // sub 0x01 = busca
        ClientRubinotBestiaryMonsterData    = 0xE3,
        ClientRubinotCharmAction            = 0xE4, // sub 0 unlock, 1 select, 2 remove, 3 reset
        ClientRubinotOpenBosstiary          = 0xAE,
        ClientRubinotOpenBosstiarySlots     = 0xAF,
        ClientRubinotBosstiarySlotAction    = 0xB0
    };

    enum CreatureType {
        CreatureTypePlayer = 0,
        CreatureTypeMonster,
        CreatureTypeNpc,
        CreatureTypeSummonOwn,
        CreatureTypeSummonOther,
        CreatureTypeUnknown = 0xFF
    };

    enum CreaturesIdRange {
        PlayerStartId = 0x10000000,
        PlayerEndId = 0x40000000,
        MonsterStartId = 0x40000000,
        MonsterEndId = 0x80000000,
        NpcStartId = 0x80000000,
        NpcEndId = 0xffffffff
    };

    void buildMessageModesMap(int version);
    Otc::MessageMode translateMessageModeFromServer(uint8 mode);
    uint8 translateMessageModeToServer(Otc::MessageMode mode);
}

#endif
