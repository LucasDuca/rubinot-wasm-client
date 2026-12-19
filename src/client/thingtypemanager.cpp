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

#include <set>
#include "thingtypemanager.h"
#include "spritemanager.h"
#include "thing.h"
#include "thingtype.h"
#include "itemtype.h"
#include "creature.h"
#include "creatures.h"
#include "game.h"

#include <framework/core/resourcemanager.h>
#include <framework/core/filestream.h>
#include <framework/core/binarytree.h>
#include <framework/xml/tinyxml.h>
#include <framework/otml/otml.h>
#include <framework/util/stats.h>

ThingTypeManager g_things;

void ThingTypeManager::init()
{
    m_nullThingType = ThingTypePtr(new ThingType);
    m_nullItemType = ItemTypePtr(new ItemType);
    m_datSignature = 0;
    m_contentRevision = 0;
    m_otbMinorVersion = 0;
    m_otbMajorVersion = 0;
    m_datLoaded = false;
    m_xmlLoaded = false;
    m_otbLoaded = false;
    for (int i = 0; i < ThingLastCategory; ++i) {
        m_thingTypes[i].resize(1, m_nullThingType);
        m_checkIndex[i] = 0;
    }
    m_itemTypes.resize(1, m_nullItemType);

    check();
}

void ThingTypeManager::terminate()
{
    for(int i = 0; i < ThingLastCategory; ++i)
        m_thingTypes[i].clear();
    m_itemTypes.clear();
    m_reverseItemTypes.clear();
    m_marketCategories.clear();
    m_nullThingType = nullptr;
    m_nullItemType = nullptr;

    if (m_checkEvent) {
        m_checkEvent->cancel();
        m_checkEvent = nullptr;
    }
}

void ThingTypeManager::check()
{    
    // removes unused textures from memory after 60s, 500 checks / s
    m_checkEvent = g_dispatcher.scheduleEvent(std::bind(&ThingTypeManager::check, &g_things), 1000);

    for (size_t i = 0; i < ThingLastCategory; ++i) {
        size_t limit = std::min<size_t>(m_checkIndex[i] + 100, m_thingTypes[i].size());
        for (size_t j = m_checkIndex[i]; j < limit; ++j) {
            if (m_thingTypes[i][j]->isLoaded() && m_thingTypes[i][j]->getLastUsage() + 60 < g_clock.seconds()) {
                m_thingTypes[i][j]->unload();
            }
        }
        m_checkIndex[i] = limit;
        if (m_checkIndex[i] >= m_thingTypes[i].size()) {
            m_checkIndex[i] = 0;
        }
    }
}

#ifdef WITH_ENCRYPTION
void ThingTypeManager::saveDat(std::string fileName)
{
    if(!m_datLoaded)
        stdext::throw_exception("failed to save, dat is not loaded");

    try {
        FileStreamPtr fin = g_resources.createFile(fileName);
        if(!fin)
            stdext::throw_exception(stdext::format("failed to open file '%s' for write", fileName));

        fin->addU32(m_datSignature);

        for(int category = 0; category < ThingLastCategory; ++category)
            fin->addU16(m_thingTypes[category].size() - 1);

        for(int category = 0; category < ThingLastCategory; ++category) {
            uint16 firstId = 1;
            if(category == ThingCategoryItem)
                firstId = 100;

            for(uint16 id = firstId; id < m_thingTypes[category].size(); ++id)
                m_thingTypes[category][id]->serialize(fin);
        }


        fin->flush();
        fin->close();
    } catch(std::exception& e) {
        g_logger.error(stdext::format("Failed to save '%s': %s", fileName, e.what()));
    }
}

void ThingTypeManager::dumpTextures(std::string dir) 
{
    if (dir.empty()) {
        g_logger.error("Empty dir for sprites dump");
        return;
    }
    g_resources.makeDir(dir);
    for (int category = 0; category < ThingLastCategory; ++category) {
        g_resources.makeDir(dir + "/" + std::to_string((int)category));

        uint16 firstId = 1;
        if (category == ThingCategoryItem)
            firstId = 100;

        for (uint16 id = firstId; id < m_thingTypes[category].size(); ++id)
            m_thingTypes[category][id]->exportImage(dir + "/" + std::to_string((int)category) + "/" + std::to_string(id) + ".png");
    }
}

void ThingTypeManager::replaceTextures(std::string dir) {
    if (dir.empty()) {
        g_logger.error("Empty dir for sprites dump");
        return;
    }

    std::map<uint32_t, ImagePtr> replacements;
    for (int category = 0; category < ThingLastCategory; ++category) {
        uint16 firstId = 1;
        if (category == ThingCategoryItem)
            firstId = 100;

        for (uint16 id = firstId; id < m_thingTypes[category].size(); ++id) {
            std::string fileName = dir + "/" + std::to_string((int)category) + "/" + std::to_string(id) + "_[][x2.000000].png";
            m_thingTypes[category][id]->replaceSprites(replacements, fileName);
        }
    }
    //g_sprites.saveReplacedSpr(dir + "/sprites.spr", replacements);
}

#endif

bool ThingTypeManager::loadDat(std::string file)
{
    m_datLoaded = false;
    m_datSignature = 0;
    m_contentRevision = 0;
    try {
        file = g_resources.guessFilePath(file, "dat");

        FileStreamPtr fin = g_resources.openFile(file, g_game.getFeature(Otc::GameDontCacheFiles));

        m_datSignature = fin->getU32();
        m_contentRevision = static_cast<uint16_t>(m_datSignature);

        // RubinOT: o .dat declara 66125 itens, entao a contagem da categoria
        // Item vem em u32 (as outras seguem u16). Header:
        //   [u32 sig][u32 items][u16 outfits][u16 effects][u16 missiles]
        // CUIDADO: esta feature normalmente so e ligada em ProtocolGame::login,
        // que roda DEPOIS do loadDat. Quem carrega o .dat do RubinOT precisa
        // liga-la antes (ver cellenium-hybrid/modules/game_things/things.lua),
        // senao cai no unserialize generico e estoura no primeiro item.
        const bool rubinotDat = g_game.getFeature(Otc::GameRubinotProtocol);
        for(int category = 0; category < ThingLastCategory; ++category) {
            int count = ((rubinotDat && category == ThingCategoryItem)
                         ? (int)fin->getU32() : (int)fin->getU16()) + 1;
            m_thingTypes[category].clear();
            m_thingTypes[category].resize(count, m_nullThingType);
        }

        // Diagnostico: se items != 66126 o .dat foi lido com o header errado
        // (rubinot=0 le a contagem em u16 e trunca 66125 para 589).
        g_logger.info(stdext::format("[dat] rubinot=%d items=%d creatures=%d effects=%d missiles=%d",
            (int)rubinotDat, (int)m_thingTypes[0].size(), (int)m_thingTypes[1].size(),
            (int)m_thingTypes[2].size(), (int)m_thingTypes[3].size()));

        m_marketCategories.clear();
        for(int category = 0; category < ThingLastCategory; ++category) {
            uint32 firstId = 1;
            if(category == ThingCategoryItem)
                firstId = 100;
            // uint32: com 66126 entradas um contador uint16 nunca alcanca o
            // fim (da a volta em 65535) e o laco nao termina.
            for(uint32 id = firstId; id < m_thingTypes[category].size(); ++id) {
                ThingTypePtr type(new ThingType);
                if(rubinotDat)
                    type->unserializeRubinot(id, (ThingCategory)category, fin);
                else
                    type->unserialize(id, (ThingCategory)category, fin);
                m_thingTypes[category][id] = type;
                if (type->isMarketable()) {
                    auto marketData = type->getMarketData();
                    m_marketCategories.insert(marketData.category);
                }
            }
        }
        // Netunia hack 2026-05-12: server sends item IDs > 30,699 (like 31999, 32255,
        // 32767, 33023). Resize the item array to u16 max. For each unknown high
        // ID, map it to the first valid GROUND-attributed item so the floor at
        // least shows a tile sprite (better than black void).
        // Netunia hack 2026-05-12: server uses item IDs > 30,699 (max in dat).
        // Pre-allocate item array to u16 max (65536) with 100th ground item as
        // fallback. This gets creatures, mounts, inventory rendering. Floor tiles
        // still don't render because the actual wire format for high-ID items
        // includes data we haven't decoded yet (parser EOFs in subsequent getCreature).
        int origSize = m_thingTypes[ThingCategoryItem].size();
        ThingTypePtr fallbackGround = m_nullThingType;
        int groundCount = 0;
        for (int i = 100; i < origSize; i++) {
            ThingTypePtr t = m_thingTypes[ThingCategoryItem][i];
            if (t && !t->isNull() && t->isGround()) {
                if (groundCount == 100) {
                    fallbackGround = t;
                    break;
                }
                groundCount++;
            }
        }
        // So CRESCE, nunca encolhe. O .dat do RubinOT declara 66125 itens, e o
        // resize fixo em 65536 estava DESCARTANDO as 590 entradas de id alto que
        // acabaram de ser lidas -- o item 65896 virava invalido, o Item::create
        // devolvia id 0 e o tile stream do mapa morria ("unable to create item
        // with invalid id 65896", isValidDatId=0 thingtypes=65536). O hack do
        // Netunia continua valendo la, onde o dat tem menos de 65536 itens.
        if (m_thingTypes[ThingCategoryItem].size() < 65536)
            m_thingTypes[ThingCategoryItem].resize(65536, fallbackGround);

        m_datLoaded = true;

        // [PROFICIENCY] Prova em jogo de que o attr 55 existe mesmo no .dat --
        // TODA a janela de Weapon Proficiency depende disso. Se 'comProf' vier
        // 0, o atributo nao esta onde a engenharia reversa disse e o resto nao
        // vai funcionar; se vier ~643 com ~407 ids distintos, confere com o
        // medido e com data/json/proficiencies.json.
        {
            int comProf = 0, comTipoArma = 0, naGrade = 0;
            std::set<int> pids;
            for(const ThingTypePtr& t : m_thingTypes[ThingCategoryItem]) {
                if(!t) continue;
                if(t->hasProficiency()) { comProf++; pids.insert(t->getProficiencyId()); }
                if(t->getWeaponType() != 0) comTipoArma++;
            }
            naGrade = (int)getProficiencyThings().size();
            g_logger.error(stdext::format(
                "[PROFICIENCY] .dat: %d itens com ProficiencyId (%d ids distintos), "
                "%d com tipo de arma, %d entram na grade",
                comProf, (int)pids.size(), comTipoArma, naGrade));
        }

        g_lua.callGlobalField("g_things", "onLoadDat", file);
        return true;
    } catch(stdext::exception& e) {
        g_logger.error(stdext::format("Failed to read dat '%s': %s'", file, e.what()));
        return false;
    }
}

// RubinOT / Cellenium: load the Tibia 12+ "appearances.dat" (protobuf) instead
// of a classic .dat. Each protobuf Appearance becomes a classic ThingType.
bool ThingTypeManager::loadAppearances(std::string file)
{
    m_datLoaded = false;
    m_datSignature = 0;
    m_contentRevision = 0;
    try {
        file = g_resources.guessFilePath(file, "dat");
        std::string contents = g_resources.readFileContents(file);
        if(contents.empty())
            stdext::throw_exception("appearances file is empty");

        const uint8* buf = (const uint8*)contents.data();
        size_t bufSize = contents.size();

        auto readVarint = [&](size_t& pos) -> uint64_t {
            uint64_t r = 0; int s = 0;
            while(pos < bufSize && s < 64) {
                uint8 b = buf[pos++];
                r |= (uint64_t)(b & 0x7f) << s;
                if(!(b & 0x80)) break;
                s += 7;
            }
            return r;
        };

        // Appearances { repeated Appearance object=1, outfit=2, effect=3, missile=4 }
        struct Entry { ThingCategory cat; uint16 id; size_t off; size_t len; };
        std::vector<Entry> entries;
        uint16 maxId[ThingLastCategory] = { 0, 0, 0, 0 };
        const ThingCategory catMap[5] = {
            ThingInvalidCategory, ThingCategoryItem, ThingCategoryCreature,
            ThingCategoryEffect, ThingCategoryMissile
        };

        size_t p = 0;
        while(p < bufSize) {
            uint64_t tag = readVarint(p);
            int field = (int)(tag >> 3), wire = (int)(tag & 7);
            if(wire != 2) {
                if(wire == 0) readVarint(p);
                else if(wire == 5) p += 4;
                else if(wire == 1) p += 8;
                else break;
                continue;
            }
            uint64_t len = readVarint(p);
            if(p + len > bufSize)
                break;
            if(field >= 1 && field <= 4) {
                ThingCategory cat = catMap[field];
                uint16 id = 0;
                size_t q = p;
                uint64_t stag = readVarint(q);
                if((stag >> 3) == 1 && (stag & 7) == 0)
                    id = (uint16)readVarint(q);
                entries.push_back({ cat, id, p, (size_t)len });
                if(id > maxId[cat])
                    maxId[cat] = id;
            }
            p += len;
        }

        for(int c = 0; c < ThingLastCategory; ++c) {
            m_thingTypes[c].clear();
            m_thingTypes[c].resize((size_t)maxId[c] + 1, m_nullThingType);
        }

        m_marketCategories.clear();
        int loadedCount = 0;
        for(const Entry& e : entries) {
            if(e.id == 0 || e.id >= m_thingTypes[e.cat].size())
                continue;
            try {
                ThingTypePtr type(new ThingType);
                type->unserializeAppearance(e.id, e.cat, buf + e.off, e.len);
                m_thingTypes[e.cat][e.id] = type;
                if(type->isMarketable())
                    m_marketCategories.insert(type->getMarketData().category);
                loadedCount++;
            } catch(std::exception&) {
                // skip a malformed appearance, keep loading the rest
            }
        }

        m_datLoaded = true;
        m_contentRevision = 0;
        g_logger.info(stdext::format("Loaded %d appearances from '%s'", loadedCount, file));
        g_lua.callGlobalField("g_things", "onLoadDat", file);
        return true;
    } catch(stdext::exception& e) {
        g_logger.error(stdext::format("Failed to load appearances '%s': %s", file, e.what()));
        return false;
    }
}

bool ThingTypeManager::loadOtml(std::string file)
{
    try {
        file = g_resources.guessFilePath(file, "otml");

        OTMLDocumentPtr doc = OTMLDocument::parse(file);
        for(const OTMLNodePtr& node : doc->children()) {
            ThingCategory category;
            if(node->tag() == "creatures")
                category = ThingCategoryCreature;
            else if(node->tag() == "items")
                category = ThingCategoryItem;
            else if(node->tag() == "effects")
                category = ThingCategoryEffect;
            else if(node->tag() == "missiles")
                category = ThingCategoryMissile;
            else {
                throw OTMLException(node, "not a valid thing category");
            }

            for(const OTMLNodePtr& node2 : node->children()) {
                uint16 id = stdext::safe_cast<uint16>(node2->tag());
                ThingTypePtr type = getThingType(id, category);
                if(!type)
                    throw OTMLException(node2, "thing not found");
                type->unserializeOtml(node2);
            }
        }
        return true;
    } catch(std::exception& e) {
        g_logger.error(stdext::format("Failed to read dat otml '%s': %s'", file, e.what()));
        return false;
    }
}

void ThingTypeManager::loadOtb(const std::string& file)
{
    try {
        FileStreamPtr fin = g_resources.openFile(file, g_game.getFeature(Otc::GameDontCacheFiles));

        uint signature = fin->getU32();
        if (signature != 0)
            stdext::throw_exception("invalid otb file");

        BinaryTreePtr root = fin->getBinaryTree();
        root->skip(1); // otb first byte is always 0

        signature = root->getU32();
        if (signature != 0)
            stdext::throw_exception("invalid otb file");

        uint8 rootAttr = root->getU8();
        if (rootAttr == 0x01) { // OTB_ROOT_ATTR_VERSION
            uint16 size = root->getU16();
            if (size != 4 + 4 + 4 + 128)
                stdext::throw_exception("invalid otb root attr version size");

            m_otbMajorVersion = root->getU32();
            m_otbMinorVersion = root->getU32();
            root->skip(4); // buildNumber
            root->skip(128); // description
        }

        BinaryTreeVec children = root->getChildren();
        m_reverseItemTypes.clear();
        m_itemTypes.resize(children.size() + 1, m_nullItemType);
        m_reverseItemTypes.resize(children.size() + 1, m_nullItemType);

        for (const BinaryTreePtr& node : children) {
            ItemTypePtr itemType(new ItemType);
            itemType->unserialize(node);
            addItemType(itemType);

            uint16 clientId = itemType->getClientId();
            if (unlikely(clientId >= m_reverseItemTypes.size()))
                m_reverseItemTypes.resize(clientId + 1);
            m_reverseItemTypes[clientId] = itemType;
        }

        m_otbLoaded = true;
        g_lua.callGlobalField("g_things", "onLoadOtb", file);
    } catch (std::exception& e) {
        g_logger.error(stdext::format("Failed to load '%s' (OTB file): %s", file, e.what()));
    }
}


void ThingTypeManager::loadXml(const std::string& file)
{
    try {
        if(!isOtbLoaded())
            stdext::throw_exception("OTB must be loaded before XML");

        TiXmlDocument doc;
        doc.Parse(g_resources.readFileContents(file).c_str());
        if(doc.Error())
            stdext::throw_exception(stdext::format("failed to parse '%s': '%s'", file, doc.ErrorDesc()));

        TiXmlElement* root = doc.FirstChildElement();
        if(!root || root->ValueTStr() != "items")
            stdext::throw_exception("invalid root tag name");

        for(TiXmlElement *element = root->FirstChildElement(); element; element = element->NextSiblingElement()) {
            if(unlikely(element->ValueTStr() != "item"))
                continue;

            uint16 id = element->readType<uint16>("id");
            if(id != 0) {
                std::vector<std::string> s_ids = stdext::split(element->Attribute("id"), ";");
                for(const std::string& s : s_ids) {
                    std::vector<int32> ids = stdext::split<int32>(s, "-");
                    if(ids.size() > 1) {
                        int32 i = ids[0];
                        while(i <= ids[1])
                            parseItemType(i++, element);
                    } else
                        parseItemType(atoi(s.c_str()), element);
                }
            } else {
                std::vector<int32> begin = stdext::split<int32>(element->Attribute("fromid"), ";");
                std::vector<int32> end   = stdext::split<int32>(element->Attribute("toid"), ";");
                if(begin[0] && begin.size() == end.size()) {
                    size_t size = begin.size();
                    for(size_t i = 0; i < size; ++i)
                        while(begin[i] <= end[i])
                            parseItemType(begin[i]++, element);
                }
            }
        }

        doc.Clear();
        m_xmlLoaded = true;
        g_logger.debug("items.xml read successfully.");
    } catch(std::exception& e) {
        g_logger.error(stdext::format("Failed to load '%s' (XML file): %s", file, e.what()));
    }
}

void ThingTypeManager::parseItemType(uint16 serverId, TiXmlElement* elem)
{
    ItemTypePtr itemType = nullptr;

    bool s;
    int d;

    if(g_game.getClientVersion() < 960) {
        s = serverId > 20000 && serverId < 20100;
        d = 20000;
    } else {
        s = serverId > 30000 && serverId < 30100;
        d = 30000;
    }

    if(s) {
        serverId -= d;
        itemType = ItemTypePtr(new ItemType);
        itemType->setServerId(serverId);
        addItemType(itemType);
    } else
        itemType = getItemType(serverId);

    itemType->setName(elem->Attribute("name"));
    for(TiXmlElement* attrib = elem->FirstChildElement(); attrib; attrib = attrib->NextSiblingElement()) {
        std::string key = attrib->Attribute("key");
        if(key.empty())
            continue;

        stdext::tolower(key);
        if(key == "description")
            itemType->setDesc(attrib->Attribute("value"));
        else if(key == "weapontype")
            itemType->setCategory(ItemCategoryWeapon);
        else if(key == "ammotype")
            itemType->setCategory(ItemCategoryAmmunition);
        else if(key == "armor")
            itemType->setCategory(ItemCategoryArmor);
        else if(key == "charges")
            itemType->setCategory(ItemCategoryCharges);
        else if(key == "type") {
            std::string value = attrib->Attribute("value");
            stdext::tolower(value);

            if(value == "key")
                itemType->setCategory(ItemCategoryKey);
            else if(value == "magicfield")
                itemType->setCategory(ItemCategoryMagicField);
            else if(value == "teleport")
                itemType->setCategory(ItemCategoryTeleport);
            else if(value == "door")
                itemType->setCategory(ItemCategoryDoor);
        }
    }
}

void ThingTypeManager::addItemType(const ItemTypePtr& itemType)
{
    uint16 id = itemType->getServerId();
    if(unlikely(id >= m_itemTypes.size()))
        m_itemTypes.resize(id + 1, m_nullItemType);
    m_itemTypes[id] = itemType;
}

const ItemTypePtr& ThingTypeManager::findItemTypeByClientId(uint32 id)
{
    if(id == 0 || id >= m_reverseItemTypes.size())
        return m_nullItemType;

    if(m_reverseItemTypes[id])
        return m_reverseItemTypes[id];
    else
        return m_nullItemType;
}

const ItemTypePtr& ThingTypeManager::findItemTypeByName(std::string name)
{
    for(const ItemTypePtr& it : m_itemTypes)
        if(it->getName() == name)
            return it;
    return m_nullItemType;
}

ItemTypeList ThingTypeManager::findItemTypesByName(std::string name)
{
    ItemTypeList ret;
    for(const ItemTypePtr& it : m_itemTypes)
        if(it->getName() == name)
            ret.push_back(it);
    return ret;
}

ItemTypeList ThingTypeManager::findItemTypesByString(std::string name)
{
    ItemTypeList ret;
    for(const ItemTypePtr& it : m_itemTypes)
        if(it->getName().find(name) != std::string::npos)
            ret.push_back(it);
    return ret;
}

const ThingTypePtr& ThingTypeManager::getThingType(uint32 id, ThingCategory category)
{
    if(category >= ThingLastCategory || id >= m_thingTypes[category].size()) {
        g_logger.error(stdext::format("invalid thing type client id %d in category %d", id, category));
        return m_nullThingType;
    }
    return m_thingTypes[category][id];
}

const ItemTypePtr& ThingTypeManager::getItemType(uint16 id)
{
    if(id >= m_itemTypes.size() || m_itemTypes[id] == m_nullItemType) {
        g_logger.error(stdext::format("invalid thing type, server id: %d", id));
        return m_nullItemType;
    }
    return m_itemTypes[id];
}

ThingTypeList ThingTypeManager::findThingTypeByAttr(ThingAttr attr, ThingCategory category)
{
    ThingTypeList ret;
    for(const ThingTypePtr& type : m_thingTypes[category])
        if(type->hasAttr(attr))
            ret.push_back(type);
    return ret;
}

ThingTypeList ThingTypeManager::getProficiencyThings()
{
    ThingTypeList ret;
    for(const ThingTypePtr& type : m_thingTypes[ThingCategoryItem]) {
        if(!type || !type->hasAttr(ThingAttrMarket))
            continue;
        const MarketData md = type->getMarketData();
        // As categorias que a UI conhece (proficiency.lua ItemCategory). A 16
        // (Ammunition) sai: nao e arma de proficiency. A 27 (FistWeapons) entra,
        // que estava de fora. Itens com ProficiencyId em categoria que a UI NAO
        // conhece ficam de fora de proposito -- eles caem no ramo de remap do
        // createItemCache e derrubam a construcao do cache inteiro.
        switch(md.category) {
            case 17: case 18: case 19: case 20: case 21: case 27:
                ret.push_back(type);
                break;
            default:
                break;
        }
    }
    return ret;
}

std::string ThingTypeManager::getCyclopediaItemName(uint32 id)
{
    if(!isValidDatId(id, ThingCategoryItem))
        return std::string();
    const ThingTypePtr& t = getThingType(id, ThingCategoryItem);
    if(!t || !t->hasAttr(ThingAttrMarket))
        return std::string();
    return t->getMarketData().name;
}

ItemTypeList ThingTypeManager::findItemTypeByCategory(ItemCategory category)
{
    ItemTypeList ret;
    for(const ItemTypePtr& type : m_itemTypes)
        if(type->getCategory() == category)
            ret.push_back(type);
    return ret;
}

const ThingTypeList& ThingTypeManager::getThingTypes(ThingCategory category)
{
    ThingTypeList ret;
    if(category >= ThingLastCategory)
        stdext::throw_exception(stdext::format("invalid thing type category %d", category));
    return m_thingTypes[category];
}

/* vim: set ts=4 sw=4 et: */
