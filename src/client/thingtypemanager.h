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

#ifndef THINGTYPEMANAGER_H
#define THINGTYPEMANAGER_H

#include <algorithm>
#include <framework/global.h>
#include <framework/core/declarations.h>
#include <framework/core/eventdispatcher.h>

#include "thingtype.h"
#include "itemtype.h"

class ThingTypeManager
{
public:
    void init();
    void terminate();
    void check();

    bool loadDat(std::string file);
    bool loadAppearances(std::string file);
    bool loadOtml(std::string file);
    void loadOtb(const std::string& file);
    void loadXml(const std::string& file);
    void parseItemType(uint16 id, TiXmlElement *elem);

#ifdef WITH_ENCRYPTION
    void saveDat(std::string fileName);
    void dumpTextures(std::string dir);
    void replaceTextures(std::string dir);
#endif

    void addItemType(const ItemTypePtr& itemType);
    const ItemTypePtr& findItemTypeByClientId(uint32 id);
    const ItemTypePtr& findItemTypeByName(std::string name);
    ItemTypeList findItemTypesByName(std::string name);
    ItemTypeList findItemTypesByString(std::string str);

    // [PRECO] Precos do opcode 0xCD (GameServerItemsPrices), que chega no login
    // com ~10 mil itens. O parse ja estava certo, mas o u64 era descartado --
    // por isso "Average Market Price" da Cyclopedia mostrava sempre 0.
    // [MONSTROS] Nao existe base de monstros neste port (o client original tem
    // g_things.getMonsterList nativo, e o dado NAO esta nos assets extraidos:
    // procurei em Rubinot.dat, appearances.dat, staticdata.dat e nos JSONs).
    // Entao o nome e aprendido em jogo: toda criatura que o servidor apresenta
    // COM nome registra aqui (lookType -> nome). O id do Bestiary E o id de
    // outfit do .dat, entao a IMAGEM sai completa mesmo sem nome.
    // Dois dicionarios DIFERENTES, com chaves de universos diferentes:
    //   m_monsterNames -> raceId (0xD7 do Bestiary)
    //   m_lookNames    -> lookType (aprendido vendo a criatura no mundo)
    // Misturar os dois fazia um Dragon (raca 34) casar com o outfit 34.
    void setMonsterName(int raceId, const std::string& nome)
    {
        if (raceId > 0 && !nome.empty()) m_monsterNames[raceId] = nome;
    }
    void setLookName(int look, const std::string& nome)
    {
        if (look > 0 && !nome.empty()) m_lookNames[look] = nome;
    }
    std::string getLookName(int look)
    {
        auto it = m_lookNames.find(look);
        return it == m_lookNames.end() ? std::string() : it->second;
    }
    std::string getMonsterName(int look)
    {
        auto it = m_monsterNames.find(look);
        return it == m_monsterNames.end() ? std::string() : it->second;
    }
    // Formato que mods/game_cyclopedia/classes/bestiary.lua espera:
    // monster[1]=nome, [2]=lookType, [3]=lookTypeEx, [4..7]=cores, [8]=addons.
    // ATENCAO: o lookType vai ZERO de proposito. A chave aqui e o raceId do
    // SERVIDOR (vem do 0xD7), que NAO e id de outfit do .dat -- usa-lo como
    // outfit mostrava a criatura errada (Dragons virando tentaculos e polvo).
    // A tabela real de raceId -> outfit so existe montada em memoria no client
    // original (exe VMProtect; conferi o PE: nao ha lookType/raceId/JSON no
    // arquivo, so strings de locais de caca).
    // [JUNCAO] Nao existe tabela raceId -> outfit em lugar nenhum que o port
    // alcance (nao esta no .dat, nem nos assets extraidos, e no client original
    // so se materializa em memoria). Mas da para DEDUZI-LA cruzando duas coisas
    // que o proprio jogo entrega:
    //   raceId -> nome   vem do 0xD7 (Bestiary)
    //   nome   -> outfit vem de ver a criatura no mundo (0x61 traz nome + outfit)
    // A juncao pelo NOME devolve raceId -> outfit. Assim o monstro que o jogador
    // ja encontrou aparece com a imagem certa, sem inventar nada.
    std::map<int, std::tuple<std::string, int, int, int, int, int, int, int>> getMonsterList()
    {
        // indice reverso nome -> lookType (minusculo, para casar sem depender de caixa)
        std::map<std::string, int> porNome;
        for (const auto& par : m_lookNames) {
            std::string n = par.second;
            std::transform(n.begin(), n.end(), n.begin(), ::tolower);
            porNome[n] = par.first;
        }
        std::map<int, std::tuple<std::string, int, int, int, int, int, int, int>> lista;
        for (const auto& par : m_monsterNames) {
            std::string n = par.second;
            std::transform(n.begin(), n.end(), n.begin(), ::tolower);
            const auto it = porNome.find(n);
            const int look = (it == porNome.end()) ? 0 : it->second;
            lista[par.first] = std::make_tuple(par.second, look, 0, 0, 0, 0, 0, 0);
        }
        return lista;
    }

    void setItemPrice(uint32 itemId, uint64 price) { m_itemsPrice[itemId] = price; }
    uint64 getItemPrice(uint32 itemId)
    {
        auto it = m_itemsPrice.find(itemId);
        return it == m_itemsPrice.end() ? 0 : it->second;
    }
    // Copia por valor de proposito: mods/game_cyclopedia/classes/items.lua
    // ESCREVE na tabela devolvida (customPrice[key] = v).
    std::map<uint32, uint64> getItemsPrice() { return m_itemsPrice; }
    void clearItemsPrice() { m_itemsPrice.clear(); }

    std::set<int> getMarketCategories()
    {
        return m_marketCategories;
    }

    const ThingTypePtr& getNullThingType() { return m_nullThingType; }
    const ItemTypePtr& getNullItemType() { return m_nullItemType; }

    // uint32, nao uint16: o .dat do RubinOT declara 66125 itens, entao 590 ids
    // ficam acima de 65535. Com o parametro em uint16 o id 65896 virava 360 em
    // silencio (o bounds check via o valor JA truncado), o getItem lia os
    // atributos do item errado e o tile stream desandava -- mapa preto no
    // login, e so em lugares onde esses itens aparecem.
    const ThingTypePtr& getThingType(uint32 id, ThingCategory category);
    const ItemTypePtr& getItemType(uint16 id);
    ThingType* rawGetThingType(uint32 id, ThingCategory category) {
        VALIDATE(id < m_thingTypes[category].size());
        return m_thingTypes[category][id].get();
    }
    ItemType* rawGetItemType(uint16 id) { 
        VALIDATE(id < m_itemTypes.size());
        return m_itemTypes[id].get();
    }

    ThingTypeList findThingTypeByAttr(ThingAttr attr, ThingCategory category);
    // [PROFICIENCY] O modulo game_proficiency chama g_things.getProficiencyThings()
    // -- nativo no client oficial, inexistente aqui (havia um shim devolvendo
    // lista vazia, por isso a grade da janela ficava em branco). A proficiencia
    // vale para ARMAS, e o .dat ja diz a categoria de mercado de cada item:
    // 16 Ammunition, 17 Axes, 18 Clubs, 19 DistanceWeapons, 20 Swords, 21 WandsRods.
    ThingTypeList getProficiencyThings();
    std::string getCyclopediaItemName(uint32 id);
    ItemTypeList findItemTypeByCategory(ItemCategory category);

    const ThingTypeList& getThingTypes(ThingCategory category);
    const ItemTypeList& getItemTypes() { return m_itemTypes; }

    uint32 getDatSignature() { return m_datSignature; }
    uint32 getOtbMajorVersion() { return m_otbMajorVersion; }
    uint32 getOtbMinorVersion() { return m_otbMinorVersion; }
    uint16 getContentRevision() { return m_contentRevision; }

    bool isDatLoaded() { return m_datLoaded; }
    bool isXmlLoaded() { return m_xmlLoaded; }
    bool isOtbLoaded() { return m_otbLoaded; }

    bool isValidDatId(uint32 id, ThingCategory category) { return id >= 1 && id < m_thingTypes[category].size(); }
    bool isValidOtbId(uint16 id) { return id >= 1 && id < m_itemTypes.size(); }

private:
    ThingTypeList m_thingTypes[ThingLastCategory];
    ItemTypeList m_reverseItemTypes;
    ItemTypeList m_itemTypes;
    std::set<int> m_marketCategories;
    std::map<uint32, uint64> m_itemsPrice;
    std::map<int, std::string> m_monsterNames;
    std::map<int, std::string> m_lookNames;

    ThingTypePtr m_nullThingType;
    ItemTypePtr m_nullItemType;

    bool m_datLoaded;
    bool m_xmlLoaded;
    bool m_otbLoaded;

    uint32 m_otbMinorVersion;
    uint32 m_otbMajorVersion;
    uint32 m_datSignature;
    uint16 m_contentRevision;

    ScheduledEventPtr m_checkEvent;
    size_t m_checkIndex[ThingLastCategory];
};

extern ThingTypeManager g_things;

#endif
