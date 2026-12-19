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

#include "thingtype.h"
#include "spritemanager.h"
#include "game.h"
#include "lightview.h"

#include <framework/graphics/graphics.h>
#include <framework/graphics/texture.h>
#include <framework/graphics/image.h>
#include <framework/graphics/texturemanager.h>
#include <framework/graphics/framebuffermanager.h>
#include <framework/graphics/shadermanager.h>
#include <framework/core/filestream.h>
#include <framework/otml/otml.h>

ThingType::ThingType()
{
    m_category = ThingInvalidCategory;
    m_id = 0;
    m_null = true;
    m_exactSize = 0;
    m_realSize = 0;
    m_animator = nullptr;
    m_numPatternX = m_numPatternY = m_numPatternZ = 0;
    m_animationPhases = 0;
    m_layers = 0;
    m_elevation = 0;
    m_opacity = 1.0f;
}

void ThingType::serialize(const FileStreamPtr& fin)
{
    for(int i = 0; i < ThingLastAttr; ++i) {
        if(!hasAttr((ThingAttr)i))
            continue;

        int attr = i;
        if(g_game.getClientVersion() >= 780) {
            if(attr == ThingAttrChargeable)
                attr = ThingAttrWritable;
            else if(attr >= ThingAttrWritable)
                attr += 1;
        } else if(g_game.getClientVersion() >= 1000) {
            if(attr == ThingAttrNoMoveAnimation)
                attr = 16;
            else if(attr >= ThingAttrPickupable)
                attr += 1;
        }

        fin->addU8(attr);
        switch(attr) {
            case ThingAttrDisplacement: {
                fin->addU16(m_displacement.x);
                fin->addU16(m_displacement.y);
                break;
            }
            case ThingAttrLight: {
                Light light = m_attribs.get<Light>(attr);
                fin->addU16(light.intensity);
                fin->addU16(light.color);
                break;
            }
            case ThingAttrMarket: {
                MarketData market = m_attribs.get<MarketData>(attr);
                fin->addU16(market.category);
                fin->addU16(market.tradeAs);
                fin->addU16(market.showAs);
                fin->addString(market.name);
                fin->addU16(market.restrictVocation);
                fin->addU16(market.requiredLevel);
                break;
            }
            case ThingAttrUsable:
            case ThingAttrElevation:
            case ThingAttrGround:
            case ThingAttrWritable:
            case ThingAttrWritableOnce:
            case ThingAttrMinimapColor:
            case ThingAttrCloth:
            case ThingAttrLensHelp:
                fin->addU16(m_attribs.get<uint16>(attr));
                break;
            default:
                break;
        };
    }
    fin->addU8(ThingLastAttr);

    fin->addU8(m_size.width());
    fin->addU8(m_size.height());

    if(m_size.width() > 1 || m_size.height() > 1)
        fin->addU8(m_realSize);

    fin->addU8(m_layers);
    fin->addU8(m_numPatternX);
    fin->addU8(m_numPatternY);
    fin->addU8(m_numPatternZ);
    fin->addU8(m_animationPhases);

    if(g_game.getFeature(Otc::GameEnhancedAnimations)) {
        if(m_animationPhases > 1 && m_animator != nullptr)  {
            m_animator->serialize(fin);
        }
    }

    for(uint i = 0; i < m_spritesIndex.size(); i++) {
        if(g_game.getFeature(Otc::GameSpritesU32))
            fin->addU32(m_spritesIndex[i]);
        else
            fin->addU16(m_spritesIndex[i]);
    }
}

// Formato do .dat do RubinOT. Reconstruido a partir do ThingType::unserialize
// do rubinot_dx.exe (Ghidra: FUN_1405ce6d0) e validado byte a byte: o parser
// consome os 9768166 bytes do arquivo exatamente, sem sobra, e o maior sprite
// id referenciado (1170729) bate com os 1170730 sprites do .spr mesclado.
//
// Diferencas em relacao ao OTCv8 padrao:
//   - market: tradeAs/showAs em u32 (sao 66125 itens), e no fim vem uma lista
//     de vocacoes (u8 n + n bytes) seguida do nivel em u16 — nao os dois u16
//     de restrictVocation/requiredLevel;
//   - atributo 38: tabela de NPCs que vendem o item (nome, cidade, precos);
//   - atributos 42, 54..61 e 150: campos proprios do fork;
//   - bloco de sprite: depois de patternZ vem [u8 flag][u8 nBoxes][nBoxes*4]
//     de bounding box (o Rubinot.otfi declara "bounding-box: true");
//   - animator com cabecalho de 8 bytes;
//   - sem o teto de 4096 sprites por thing (creatures passam disso).
void ThingType::unserializeRubinot(uint32 clientId, ThingCategory category, const FileStreamPtr& fin)
{
    m_null = false;
    m_id = clientId;
    m_category = category;

    int count = 0, attr = -1;
    bool done = false;
    for(int i = 0; i < ThingLastAttr; ++i) {
        count++;
        attr = fin->getU8();
        if(attr == ThingLastAttr) { done = true; break; }

        // mesmo remapeamento do 10.10+: 16 vira NoMoveAnimation e o resto anda 1
        if(attr == 16) attr = ThingAttrNoMoveAnimation;
        else if(attr > 16) attr -= 1;

        switch(attr) {
            case ThingAttrDisplacement:
                m_displacement.x = fin->getU16();
                m_displacement.y = fin->getU16();
                m_attribs.set(attr, true);
                break;
            case ThingAttrLight: {
                Light light;
                light.intensity = fin->getU16();
                light.color = fin->getU16();
                m_attribs.set(attr, light);
                break;
            }
            case ThingAttrMarket: {
                MarketData market;
                market.category = fin->getU16();
                market.tradeAs = fin->getU32();
                market.showAs = fin->getU32();
                market.name = fin->getString();
                // As vocacoes SEMPRE foram lidas e jogadas fora. E uma LISTA de
                // ids (medido no .dat: tamanhos {0:4781, 1:526, 2:119, 3:2, 4:2},
                // conjuntos como (3,4) e (1,2)), e e assim que os modulos
                // portados do RubinOT a tratam -- table.contains, nao bitmask.
                // Guardo em campo NOVO: o restrictVocation continua sendo o
                // inteiro de sempre, senao eu quebraria o Market da base, do
                // Miracle e do Netunia, que ainda leem como bitmask.
                uint8 vocations = fin->getU8();
                market.restrictVocationList.clear();
                market.restrictVocationList.reserve(vocations);
                for(uint8 v = 0; v < vocations; ++v)
                    market.restrictVocationList.push_back(fin->getU8());
                market.restrictVocation = 0;
                market.requiredLevel = fin->getU16();
                m_attribs.set(attr, market);
                break;
            }
            case ThingAttrBones: {           // 38: tabela de NPCs no fork
                // [NPC-SALE] Os 6 campos eram lidos e jogados fora -- e sao
                // exatamente a origem de "Sell To"/"Buy From" da Cyclopedia.
                // Guardo em m_npcSaleData (sem m_attribs.set: o slot e o mesmo
                // de m_bones, que getBones indexa direto).
                uint8 entries = fin->getU8();
                m_npcSaleData.reserve(entries);
                for(uint8 e = 0; e < entries; ++e) {
                    NPCSaleData d;
                    d.name = fin->getString();                 // nome do NPC
                    d.location = fin->getString();             // cidade
                    d.salePrice = fin->getU32();
                    d.buyPrice = fin->getU32();
                    d.currencyObjectTypeId = fin->getU32();
                    d.currencyQuestFlagDisplayName = fin->getString();  // moeda
                    m_npcSaleData.push_back(d);
                }
                break;
            }
            case ThingAttrElevation:
                m_elevation = fin->getU16();
                m_attribs.set(attr, m_elevation);
                break;
            case ThingAttrGround:
            case ThingAttrWritable:
            case ThingAttrWritableOnce:
            case ThingAttrMinimapColor:
            case ThingAttrCloth:
            case ThingAttrLensHelp:
            case ThingAttrUsable:
            case 39: case 57:
                m_attribs.set(attr, fin->getU16());
                break;
            case ThingAttrClassification:   // 46: classification/tier
                m_classification = fin->getU16();
                m_attribs.set(attr, (uint16)m_classification);
                break;
            case 42:
                fin->getU32(); fin->getString();
                break;
            case 54: case 60:
                fin->getU32();
                break;
            // [PROFICIENCY] O atributo 55 e o ProficiencyId, e era descartado
            // junto dos vizinhos. Revertido do exe: os thunks lua de
            // 'getProficiencyId' fazem m_attribs.get(0x37 = 55). Conferido no
            // .dat real: 643 itens carregam esse attr, com 407 ids distintos
            // (faixa 6..463), e 407 de 407 casam com os ProficiencyId de
            // data/json/proficiencies.json -- nomes batendo item a item
            // (item 3065 -> pid 293 -> "Rod 1H Terra Rod" / market "terra rod").
            case 55:
                m_proficiencyId = (uint16)fin->getU32();
                break;
            case 56: {
                uint8 n = fin->getU8();
                for(uint8 k = 0; k < n; ++k) fin->getU8();
                break;
            }
            case 59:
                fin->getU8();
                break;
            // [PROFICIENCY] Atributo 58 = tipo de arma REAL (thunk de
            // 'getWeaponType' no exe usa 0x3a = 58). 929 itens no .dat, e por
            // categoria da exatamente {17:2, 18:3, 19:{5,6,8}, 20:1, 21:7,
            // 27:4} -- ou seja o palpite por categoria que eu fazia errava em
            // 5 das 7, e a curva de XP da proficiency saia da tabela errada.
            case 58:
                m_weaponTypeRaw = fin->getU8();
                break;
            case 61:
                fin->getU16(); fin->getU16();
                break;
            case 150:                        // bones (4 pontos x,y)
                m_bones.resize(4);
                for(int b = 0; b < 4; ++b) {
                    uint16 x = fin->getU16(), y = fin->getU16();
                    m_bones[b] = Point(x, y);
                }
                break;
            default:
                m_attribs.set(attr, true);
                break;
        }
    }

    if(!done)
        stdext::throw_exception(stdext::format("corrupt data (id: %d, category: %d, count: %d, lastAttr: %d)",
            m_id, m_category, count, attr));

    bool hasFrameGroups = (category == ThingCategoryCreature && g_game.getFeature(Otc::GameIdleAnimations));
    uint8 groupCount = hasFrameGroups ? fin->getU8() : 1;

    m_animationPhases = 0;
    int totalSpritesCount = 0;
    std::vector<Size> sizes;
    std::vector<int> total_sprites;

    for(int i = 0; i < groupCount; ++i) {
        uint8 frameGroupType = FrameGroupDefault;
        if(hasFrameGroups)
            frameGroupType = fin->getU8();

        uint8 width = fin->getU8();
        uint8 height = fin->getU8();
        m_size = Size(width, height);
        sizes.push_back(m_size);
        if(width > 1 || height > 1) {
            m_realSize = fin->getU8();
            m_exactSize = std::min<int>(m_realSize, std::max<int>(width * g_sprites.spriteSize(), height * g_sprites.spriteSize()));
        } else
            m_exactSize = g_sprites.spriteSize();

        m_layers = fin->getU8();
        m_numPatternX = fin->getU8();
        m_numPatternY = fin->getU8();
        m_numPatternZ = fin->getU8();

        // bounding boxes: [u8 flag][u8 quantidade][x,y,w,h por caixa]
        fin->getU8();
        uint8 boxes = fin->getU8();
        for(uint8 b = 0; b < boxes; ++b) {
            fin->getU8(); fin->getU8(); fin->getU8(); fin->getU8();
        }

        int groupAnimationsPhases = fin->getU8();
        m_animationPhases += groupAnimationsPhases;

        if(groupAnimationsPhases > 1 && g_game.getFeature(Otc::GameEnhancedAnimations)) {
            AnimatorPtr animator = AnimatorPtr(new Animator);
            animator->unserializeRubinot(groupAnimationsPhases, fin);
            if(frameGroupType == FrameGroupIdle) m_idleAnimator = animator;
            else m_animator = animator;
        }

        int totalSprites = m_size.area() * m_layers * m_numPatternX * m_numPatternY * m_numPatternZ * groupAnimationsPhases;
        total_sprites.push_back(totalSprites);
        m_spritesIndex.resize(totalSpritesCount + totalSprites);
        for(int s = totalSpritesCount; s < (totalSpritesCount + totalSprites); ++s)
            m_spritesIndex[s] = fin->getU32();
        totalSpritesCount += totalSprites;
    }

    // Reconciliacao de grupos de quadros com tamanhos diferentes. Faltava aqui:
    // existia so em ThingType::unserialize. Quando o grupo ocioso e 1x1 e o de
    // andar e 2x2 (Minotaur Archer, outfit 24), m_size fica com o do ultimo
    // grupo e m_spritesIndex vira a concatenacao crua — 132 entradas — enquanto
    // getSpriteIndex calcula como se as 9 fases fossem todas 2x2, esperando 144.
    // A diferenca de 12 e exatamente 3 direcoes (cada direcao ocupa os 4
    // quadrantes), e 3 adiante em 4 direcoes equivale a -1: por isso a criatura
    // andava virada para a direcao anterior, e no North a leitura saia da fatia
    // e os 4 quadrantes puxavam imagens desencontradas (os "4 minotauros").
    // Aqui os grupos menores sao repaginados para a grade de m_size, com 0 nos
    // quadrantes que nao existem, deixando o indice plano valido de novo.
    if(sizes.size() > 1) {
        for (auto& s : sizes) {
            m_size.setWidth(std::max<int>(m_size.width(), s.width()));
            m_size.setHeight(std::max<int>(m_size.height(), s.height()));
        }
        size_t expectedSize = m_size.area() * m_layers * m_numPatternX * m_numPatternY * m_numPatternZ * m_animationPhases;
        if (expectedSize != m_spritesIndex.size()) {
            std::vector<int> sprites(std::move(m_spritesIndex));
            m_spritesIndex.clear();
            m_spritesIndex.reserve(expectedSize);
            for (size_t i = 0, idx = 0; i < sizes.size(); ++i) {
                int totalSprites = total_sprites[i];
                if (m_size == sizes[i]) {
                    for (int j = 0; j < totalSprites; ++j)
                        m_spritesIndex.push_back(sprites[idx++]);
                    continue;
                }
                size_t patterns = (totalSprites / sizes[i].area());
                for (size_t p = 0; p < patterns; ++p) {
                    for (int x = 0; x < m_size.width(); ++x) {
                        for (int y = 0; y < m_size.height(); ++y) {
                            if (x < sizes[i].width() && y < sizes[i].height()) {
                                m_spritesIndex.push_back(sprites[idx++]);
                                continue;
                            }
                            m_spritesIndex.push_back(0);
                        }
                    }
                }
            }
        }
    }

    if(m_idleAnimator && !m_animator) {
        m_animator = m_idleAnimator;
        m_idleAnimator = nullptr;
    }

    m_textures.resize(m_animationPhases);
    m_texturesFramesRects.resize(m_animationPhases);
    m_texturesFramesOriginRects.resize(m_animationPhases);
    m_texturesFramesOffsets.resize(m_animationPhases);

    m_lastUsage = g_clock.seconds();
}

// clientId e uint32 porque o .dat do RubinOT declara 66125 itens — nao cabe em
// uint16. m_id continua uint16 (o protocolo manda id de item em u16); os ids
// acima de 65535 sao parseados so para nao desalinhar o stream.
void ThingType::unserialize(uint32 clientId, ThingCategory category, const FileStreamPtr& fin)
{
    m_null = false;
    m_id = clientId;
    m_category = category;

    int count = 0, attr = -1;
    bool done = false;
    for(int i = 0 ; i < ThingLastAttr;++i) {
        count++;
        attr = fin->getU8();
        if(attr == ThingLastAttr) {
            done = true;
            break;
        }

        if(g_game.getClientVersion() >= 1000) {
            /* In 10.10+ all attributes from 16 and up were
             * incremented by 1 to make space for 16 as
             * "No Movement Animation" flag.
             */
            if(attr == 16)
                attr = ThingAttrNoMoveAnimation;
            else if(attr > 16)
                attr -= 1;
        } else if(g_game.getClientVersion() >= 860) {
            /* Default attribute values follow
             * the format of 8.6-9.86.
             * Therefore no changes here.
             */
        } else if(g_game.getClientVersion() >= 780) {
            /* In 7.80-8.54 all attributes from 8 and higher were
             * incremented by 1 to make space for 8 as
             * "Item Charges" flag.
             */
            if(attr == 8) {
                m_attribs.set(ThingAttrChargeable, true);
                continue;
            } else if(attr > 8)
                attr -= 1;
        } else if(g_game.getClientVersion() >= 755) {
            /* In 7.55-7.72 attributes 23 is "Floor Change". */
            if(attr == 23)
                attr = ThingAttrFloorChange;
        } else if(g_game.getClientVersion() >= 740) {
            /* In 7.4-7.5 attribute "Ground Border" did not exist
             * attributes 1-15 have to be adjusted.
             * Several other changes in the format.
             */
            if(attr > 0 && attr <= 15)
                attr += 1;
            else if(attr == 16)
                attr = ThingAttrLight;
            else if(attr == 17)
                attr = ThingAttrFloorChange;
            else if(attr == 18)
                attr = ThingAttrFullGround;
            else if(attr == 19)
                attr = ThingAttrElevation;
            else if(attr == 20)
                attr = ThingAttrDisplacement;
            else if(attr == 22)
                attr = ThingAttrMinimapColor;
            else if(attr == 23)
                attr = ThingAttrRotateable;
            else if(attr == 24)
                attr = ThingAttrLyingCorpse;
            else if(attr == 25)
                attr = ThingAttrHangable;
            else if(attr == 26)
                attr = ThingAttrHookSouth;
            else if(attr == 27)
                attr = ThingAttrHookEast;
            else if(attr == 28)
                attr = ThingAttrAnimateAlways;

            /* "Multi Use" and "Force Use" are swapped */
            if(attr == ThingAttrMultiUse)
                attr = ThingAttrForceUse;
            else if(attr == ThingAttrForceUse)
                attr = ThingAttrMultiUse;
        }

        switch(attr) {
            case ThingAttrDisplacement: {
                if(g_game.getClientVersion() >= 755) {
                    m_displacement.x = fin->getU16();
                    m_displacement.y = fin->getU16();
                } else {
                    m_displacement.x = 8;
                    m_displacement.y = 8;
                }
                m_attribs.set(attr, true);
                break;
            }
            case ThingAttrLight: {
                Light light;
                light.intensity = fin->getU16();
                light.color = fin->getU16();
                m_attribs.set(attr, light);
                break;
            }
            case ThingAttrMarket: {
                MarketData market;
                market.category = fin->getU16();
                market.tradeAs = fin->getU16();
                market.showAs = fin->getU16();
                market.name = fin->getString();
                market.restrictVocation = fin->getU16();
                market.requiredLevel = fin->getU16();
                m_attribs.set(attr, market);
                break;
            }
            case ThingAttrElevation: {
                m_elevation = fin->getU16();
                m_attribs.set(attr, m_elevation);
                break;
            }
            case ThingAttrUsable:
            case ThingAttrGround:
            case ThingAttrWritable:
            case ThingAttrWritableOnce:
            case ThingAttrMinimapColor:
            case ThingAttrCloth:
            case ThingAttrLensHelp:
                m_attribs.set(attr, fin->getU16());
                break;
            case ThingAttrBones: {
                m_bones.resize(4);
                uint16 x = fin->getU16(), y = fin->getU16();
                m_bones[Otc::North] = Point(x, y);
                x = fin->getU16(), y = fin->getU16();
                m_bones[Otc::South] = Point(x, y);
                x = fin->getU16(), y = fin->getU16();
                m_bones[Otc::East] = Point(x, y);
                x = fin->getU16(), y = fin->getU16();
                m_bones[Otc::West] = Point(x, y);
                m_attribs.set(attr, true);
                break;
            }
            default:
                m_attribs.set(attr, true);
                break;
        };
    }

    if(!done)
        stdext::throw_exception(stdext::format("corrupt data (id: %d, category: %d, count: %d, lastAttr: %d)",
            m_id, m_category, count, attr));

    bool hasFrameGroups = (category == ThingCategoryCreature && g_game.getFeature(Otc::GameIdleAnimations));
    uint8 groupCount = hasFrameGroups ? fin->getU8() : 1;

    m_animationPhases = 0;
    int totalSpritesCount = 0;

    std::vector<Size> sizes;
    std::vector<int> total_sprites;

    for(int i = 0; i < groupCount; ++i) {
        uint8 frameGroupType = FrameGroupDefault;
        if(hasFrameGroups)
            frameGroupType = fin->getU8();

        uint8 width = fin->getU8();
        uint8 height = fin->getU8();
        m_size = Size(width, height);
        sizes.push_back(m_size);
        if(width > 1 || height > 1) {
            m_realSize = fin->getU8();
            m_exactSize = std::min<int>(m_realSize, std::max<int>(width * g_sprites.spriteSize(), height * g_sprites.spriteSize()));
        }
        else
            m_exactSize = g_sprites.spriteSize();

        m_layers = fin->getU8();
        m_numPatternX = fin->getU8();
        m_numPatternY = fin->getU8();
        if(g_game.getClientVersion() >= 755)
            m_numPatternZ = fin->getU8();
        else
            m_numPatternZ = 1;
        
        int groupAnimationsPhases = fin->getU8();
        m_animationPhases += groupAnimationsPhases;

        if(groupAnimationsPhases > 1 && g_game.getFeature(Otc::GameEnhancedAnimations)) {
            AnimatorPtr animator = AnimatorPtr(new Animator);
            animator->unserialize(groupAnimationsPhases, fin);

            switch (frameGroupType) {
            case FrameGroupIdle:
                m_idleAnimator = animator;
                break;
            case FrameGroupMoving:
                m_animator = animator;
                break;
            }
        }

        int totalSprites = m_size.area() * m_layers * m_numPatternX * m_numPatternY * m_numPatternZ * groupAnimationsPhases;
        total_sprites.push_back(totalSprites);

        if((totalSpritesCount+totalSprites) > 4096)
            stdext::throw_exception("a thing type has more than 4096 sprites");

        m_spritesIndex.resize((totalSpritesCount+totalSprites));
        for(int i = totalSpritesCount; i < (totalSpritesCount+totalSprites); i++)
            m_spritesIndex[i] = g_game.getFeature(Otc::GameSpritesU32) ? fin->getU32() : fin->getU16();

        totalSpritesCount += totalSprites;
    }

    if(sizes.size() > 1) {
        // correction for some sprites
        for (auto& s : sizes) {
            m_size.setWidth(std::max<int>(m_size.width(), s.width()));
            m_size.setHeight(std::max<int>(m_size.height(), s.height()));
        }
        size_t expectedSize = m_size.area() * m_layers * m_numPatternX * m_numPatternY * m_numPatternZ * m_animationPhases;
        if (expectedSize != m_spritesIndex.size()) {
            std::vector<int> sprites(std::move(m_spritesIndex));
            m_spritesIndex.clear();
            m_spritesIndex.reserve(expectedSize);
            for (size_t i = 0, idx = 0; i < sizes.size(); ++i) {
                int totalSprites = total_sprites[i];
                if (m_size == sizes[i]) {
                    for (int j = 0; j < totalSprites; ++j) {
                        m_spritesIndex.push_back(sprites[idx++]);
                    }
                    continue;
                }
                size_t patterns = (totalSprites / sizes[i].area());
                for (size_t p = 0; p < patterns; ++p) {
                    for (int x = 0; x < m_size.width(); ++x) {
                        for (int y = 0; y < m_size.height(); ++y) {
                            if (x < sizes[i].width() && y < sizes[i].height()) {
                                m_spritesIndex.push_back(sprites[idx++]);
                                continue;
                            }
                            m_spritesIndex.push_back(0);
                        }
                    }
                }
            }
            //if (m_spritesIndex.size() != expectedSize) {
            //    g_logger.warning(stdext::format("Wrong thingtype: %i - %i - %i", clientId, m_spritesIndex.size(), expectedSize));
            //}
        }
    }

    if (m_idleAnimator && !m_animator) {
        m_animator = m_idleAnimator;
        m_idleAnimator = nullptr;
    }

    m_textures.resize(m_animationPhases);
    m_texturesFramesRects.resize(m_animationPhases);
    m_texturesFramesOriginRects.resize(m_animationPhases);
    m_texturesFramesOffsets.resize(m_animationPhases);

    m_lastUsage = g_clock.seconds();
}

// ===========================================================================
// RubinOT / Cellenium: Tibia 12+ "appearances.dat" (protobuf) support.
// Converts each protobuf Appearance into the classic ThingType model so the
// existing renderer (which draws from classic .spr sprites) can use it.
// ===========================================================================
namespace {

// Reads a protobuf varint, advancing p (clamped to end).
uint64_t pbVarint(const uint8*& p, const uint8* end)
{
    uint64_t result = 0;
    int shift = 0;
    while(p < end && shift < 64) {
        uint8 b = *p++;
        result |= (uint64_t)(b & 0x7f) << shift;
        if(!(b & 0x80))
            break;
        shift += 7;
    }
    return result;
}

// Skips one field body of the given wire type. Returns false if malformed.
bool pbSkip(const uint8*& p, const uint8* end, int wire)
{
    if(wire == 0) { pbVarint(p, end); }
    else if(wire == 2) { uint64_t len = pbVarint(p, end); if(p + len > end) return false; p += len; }
    else if(wire == 5) { if(p + 4 > end) return false; p += 4; }
    else if(wire == 1) { if(p + 8 > end) return false; p += 8; }
    else return false;
    return true;
}

} // namespace

void ThingType::unserializeAppearance(uint16 clientId, ThingCategory category, const uint8* data, size_t size)
{
    m_null = false;
    m_id = clientId;
    m_category = category;

    const uint8* p = data;
    const uint8* end = data + size;

    struct FrameGroupInfo {
        int patX = 1, patY = 1, patZ = 1, layers = 1, phases = 1, boundSquare = 0;
        uint8 fixedType = 0;
        std::vector<int> sprites;
    };
    std::vector<FrameGroupInfo> groups;

    while(p < end) {
        uint64_t tag = pbVarint(p, end);
        int field = (int)(tag >> 3), wire = (int)(tag & 7);
        if(field == 0)
            break;

        if(field == 2 && wire == 2) {                       // frame_group (repeated)
            uint64_t len = pbVarint(p, end);
            if(p + len > end) break;
            const uint8* gend = p + len;
            const uint8* gp = p;
            FrameGroupInfo fg;
            while(gp < gend) {
                uint64_t gtag = pbVarint(gp, gend);
                int gf = (int)(gtag >> 3), gw = (int)(gtag & 7);
                if(gf == 1 && gw == 0) {
                    fg.fixedType = (uint8)pbVarint(gp, gend);   // fixed_frame_group
                } else if(gf == 3 && gw == 2) {                 // sprite_info
                    uint64_t slen = pbVarint(gp, gend);
                    if(gp + slen > gend) break;
                    const uint8* send = gp + slen;
                    const uint8* sp = gp;
                    while(sp < send) {
                        uint64_t stag = pbVarint(sp, send);
                        int sf = (int)(stag >> 3), sw = (int)(stag & 7);
                        if(sf == 1 && sw == 0)      fg.patX = (int)pbVarint(sp, send);
                        else if(sf == 2 && sw == 0) fg.patY = (int)pbVarint(sp, send);
                        else if(sf == 3 && sw == 0) fg.patZ = (int)pbVarint(sp, send);
                        else if(sf == 4 && sw == 0) fg.layers = (int)pbVarint(sp, send);
                        else if(sf == 5 && sw == 0) fg.sprites.push_back((int)pbVarint(sp, send));
                        else if(sf == 7 && sw == 0) fg.boundSquare = (int)pbVarint(sp, send);
                        else if(sf == 6 && sw == 2) {           // animation -> count phases
                            uint64_t alen = pbVarint(sp, send);
                            if(sp + alen > send) break;
                            const uint8* aend = sp + alen;
                            const uint8* ap = sp;
                            int phases = 0;
                            while(ap < aend) {
                                uint64_t atag = pbVarint(ap, aend);
                                int af = (int)(atag >> 3), aw = (int)(atag & 7);
                                if(af == 6 && aw == 2)
                                    phases++;
                                if(!pbSkip(ap, aend, aw)) break;
                            }
                            if(phases > 0) fg.phases = phases;
                            sp = aend;
                        }
                        else if(!pbSkip(sp, send, sw)) break;
                    }
                    gp = send;
                } else {
                    if(!pbSkip(gp, gend, gw)) break;
                }
            }
            groups.push_back(fg);
            p = gend;
        }
        else if(field == 3 && wire == 2) {                  // flags
            uint64_t len = pbVarint(p, end);
            if(p + len > end) break;
            const uint8* fend = p + len;
            const uint8* fp = p;
            while(fp < fend) {
                uint64_t ftag = pbVarint(fp, fend);
                int ff = (int)(ftag >> 3), fw = (int)(ftag & 7);
                if(fw == 2) {                               // message-typed flag
                    uint64_t mlen = pbVarint(fp, fend);
                    if(fp + mlen > fend) break;
                    const uint8* mend = fp + mlen;
                    const uint8* mp = fp;
                    int v1 = 0, v2 = 0, v3 = 0, v5 = 0, v6 = 0;
                    std::string vname;
                    while(mp < mend) {
                        uint64_t mtag = pbVarint(mp, mend);
                        int mf = (int)(mtag >> 3), mw = (int)(mtag & 7);
                        if(mw == 0) {
                            int v = (int)pbVarint(mp, mend);
                            if(mf == 1) v1 = v; else if(mf == 2) v2 = v; else if(mf == 3) v3 = v;
                            else if(mf == 5) v5 = v; else if(mf == 6) v6 = v;
                        } else if(mw == 2) {
                            uint64_t l = pbVarint(mp, mend);
                            if(mp + l > mend) break;
                            if(mf == 4) vname.assign((const char*)mp, (size_t)l);
                            mp += l;
                        } else if(!pbSkip(mp, mend, mw)) break;
                    }
                    switch(ff) {
                        case 1:  m_attribs.set(ThingAttrGround, (uint16)v1); break;          // bank
                        case 10: m_attribs.set(ThingAttrWritable, (uint16)v1); break;        // write
                        case 11: m_attribs.set(ThingAttrWritableOnce, (uint16)v1); break;    // write_once
                        case 21: m_attribs.set(v1 == 3 ? ThingAttrHookEast : ThingAttrHookSouth, true); break;
                        case 23: { Light light; light.intensity = (uint8)v1; light.color = (uint8)v2; m_attribs.set(ThingAttrLight, light); break; }
                        case 26: m_displacement = Point(v1, v2); m_attribs.set(ThingAttrDisplacement, true); break;
                        case 27: m_elevation = v1; m_attribs.set(ThingAttrElevation, (uint16)v1); break;
                        case 30: m_attribs.set(ThingAttrMinimapColor, (uint16)v1); break;    // automap
                        case 31: m_attribs.set(ThingAttrLensHelp, (uint16)v1); break;        // lenshelp
                        case 34: m_attribs.set(ThingAttrCloth, (uint16)v1); break;           // clothes
                        case 36: { MarketData md; md.category = v1; md.tradeAs = (uint16)v2; md.showAs = (uint16)v3; md.name = vname; md.restrictVocation = (uint16)v5; md.requiredLevel = (uint16)v6; m_attribs.set(ThingAttrMarket, md); break; }
                        default: break;
                    }
                    fp = mend;
                }
                else if(fw == 0) {                          // boolean flag
                    pbVarint(fp, fend);
                    switch(ff) {
                        case 2:  m_attribs.set(ThingAttrGroundBorder, true); break;
                        case 3:  m_attribs.set(ThingAttrOnBottom, true); break;
                        case 4:  m_attribs.set(ThingAttrOnTop, true); break;
                        case 5:  m_attribs.set(ThingAttrContainer, true); break;
                        case 6:  m_attribs.set(ThingAttrStackable, true); break;
                        case 7:  m_attribs.set(ThingAttrUsable, true); break;
                        case 8:  m_attribs.set(ThingAttrForceUse, true); break;
                        case 9:  m_attribs.set(ThingAttrMultiUse, true); break;
                        case 12: m_attribs.set(ThingAttrSplash, true); break;
                        case 13: m_attribs.set(ThingAttrNotWalkable, true); break;
                        case 14: m_attribs.set(ThingAttrNotMoveable, true); break;
                        case 15: m_attribs.set(ThingAttrBlockProjectile, true); break;
                        case 16: m_attribs.set(ThingAttrNotPathable, true); break;
                        case 17: m_attribs.set(ThingAttrNoMoveAnimation, true); break;
                        case 18: m_attribs.set(ThingAttrPickupable, true); break;
                        case 19: m_attribs.set(ThingAttrFluidContainer, true); break;
                        case 20: m_attribs.set(ThingAttrHangable, true); break;
                        case 22: m_attribs.set(ThingAttrRotateable, true); break;
                        case 24: m_attribs.set(ThingAttrDontHide, true); break;
                        case 25: m_attribs.set(ThingAttrTranslucent, true); break;
                        case 28: m_attribs.set(ThingAttrLyingCorpse, true); break;
                        case 29: m_attribs.set(ThingAttrAnimateAlways, true); break;
                        case 32: m_attribs.set(ThingAttrFullGround, true); break;
                        case 33: m_attribs.set(ThingAttrLook, true); break;
                        case 37: m_attribs.set(ThingAttrWrapable, true); break;
                        case 38: m_attribs.set(ThingAttrUnwrapable, true); break;
                        case 39: m_attribs.set(ThingAttrTopEffect, true); break;
                        default: break;
                    }
                }
                else {
                    if(!pbSkip(fp, fend, fw)) break;
                }
            }
            p = fend;
        }
        else {
            if(field == 1 && wire == 0) pbVarint(p, end);   // id (already known)
            else if(!pbSkip(p, end, wire)) break;
        }
    }

    // Pick a single frame group: prefer the "moving" group for outfits, else
    // the one with the most sprites. The classic renderer handles one group.
    int chosen = 0;
    for(size_t i = 1; i < groups.size(); ++i) {
        int score = (int)groups[i].sprites.size() + (groups[i].fixedType == 1 ? 1000000 : 0);
        int best  = (int)groups[chosen].sprites.size() + (groups[chosen].fixedType == 1 ? 1000000 : 0);
        if(score > best)
            chosen = (int)i;
    }

    if(groups.empty()) {
        m_size = Size(1, 1);
        m_layers = 1;
        m_numPatternX = m_numPatternY = m_numPatternZ = 1;
        m_animationPhases = 1;
        m_spritesIndex.assign(1, 0);
        m_realSize = 32;
        m_exactSize = 32;
    } else {
        FrameGroupInfo& fg = groups[chosen];
        if(fg.patX < 1) fg.patX = 1;
        if(fg.patY < 1) fg.patY = 1;
        if(fg.patZ < 1) fg.patZ = 1;
        if(fg.layers < 1) fg.layers = 1;
        if(fg.phases < 1) fg.phases = 1;

        m_layers = fg.layers;
        m_numPatternX = fg.patX;
        m_numPatternY = fg.patY;
        m_numPatternZ = fg.patZ;
        m_animationPhases = fg.phases;

        int divisor = fg.layers * fg.patX * fg.patY * fg.patZ * fg.phases;
        int tileArea = (divisor > 0) ? (int)(fg.sprites.size() / (size_t)divisor) : 1;
        if(tileArea < 1) tileArea = 1;

        int w = 1, h = 1;
        bool squared = false;
        for(int n = 1; n <= 8; ++n) {
            if(n * n == tileArea) { w = h = n; squared = true; break; }
        }
        if(!squared) {
            int b = fg.boundSquare / 32;
            if(b >= 1 && b * b == tileArea)
                w = h = b;
            else { w = tileArea; h = 1; }
        }
        m_size = Size(w, h);

        if(w > 1 || h > 1) {
            m_realSize = (fg.boundSquare > 0) ? fg.boundSquare : std::max(w, h) * 32;
            m_exactSize = std::min<int>(m_realSize, std::max<int>(w * 32, h * 32));
        } else {
            m_realSize = 32;
            m_exactSize = 32;
        }

        size_t expected = (size_t)m_size.area() * m_layers * m_numPatternX * m_numPatternY * m_numPatternZ * m_animationPhases;
        if(expected == 0) expected = 1;
        m_spritesIndex = fg.sprites;
        if(m_spritesIndex.size() < expected)
            m_spritesIndex.resize(expected, 0);
        else if(m_spritesIndex.size() > expected)
            m_spritesIndex.resize(expected);
    }

    if(m_animationPhases < 1)
        m_animationPhases = 1;

    m_textures.resize(m_animationPhases);
    m_texturesFramesRects.resize(m_animationPhases);
    m_texturesFramesOriginRects.resize(m_animationPhases);
    m_texturesFramesOffsets.resize(m_animationPhases);
    m_lastUsage = g_clock.seconds();
}

void ThingType::exportImage(std::string fileName)
{
    if (m_null)
        stdext::throw_exception("cannot export null thingtype");

    if (m_spritesIndex.size() == 0)
        stdext::throw_exception("cannot export thingtype without sprites");

    size_t spriteSize = g_sprites.spriteSize();

    ImagePtr image(new Image(Size(spriteSize * m_size.width() * m_layers * m_numPatternX, spriteSize * m_size.height() * m_animationPhases * m_numPatternY * m_numPatternZ)));
    for (int z = 0; z < m_numPatternZ; ++z) {
        for (int y = 0; y < m_numPatternY; ++y) {
            for (int x = 0; x < m_numPatternX; ++x) {
                for (int l = 0; l < m_layers; ++l) {
                    for (int a = 0; a < m_animationPhases; ++a) {
                        for (int w = 0; w < m_size.width(); ++w) {
                            for (int h = 0; h < m_size.height(); ++h) {
                                image->blit(Point(spriteSize * (m_size.width() - w - 1 + m_size.width() * x + m_size.width() * m_numPatternX * l),
                                    spriteSize * (m_size.height() - h - 1 + m_size.height() * y + m_size.height() * m_numPatternY * a + m_size.height() * m_numPatternY * m_animationPhases * z)),
                                    g_sprites.getSpriteImage(m_spritesIndex[getSpriteIndex(w, h, l, x, y, z, a)]));
                            }
                        }
                    }
                }
            }
        }
    }

    image->savePNG(fileName);
}

void ThingType::replaceSprites(std::map<uint32_t, ImagePtr>& replacements, std::string fileName)
{
    if (m_null)
        stdext::throw_exception("cannot export null thingtype");

    if (m_spritesIndex.size() == 0)
        stdext::throw_exception("cannot export thingtype without sprites");

    size_t spriteSize = g_sprites.spriteSize();

    ImagePtr image = Image::loadPNG(fileName);
    if (!image)
        stdext::throw_exception(stdext::format("can't load image from %s", fileName));

    for (int z = 0; z < m_numPatternZ; ++z) {
        for (int y = 0; y < m_numPatternY; ++y) {
            for (int x = 0; x < m_numPatternX; ++x) {
                for (int l = 0; l < m_layers; ++l) {
                    for (int a = 0; a < m_animationPhases; ++a) {
                        for (int w = 0; w < m_size.width(); ++w) {
                            for (int h = 0; h < m_size.height(); ++h) {
                                uint32_t sprite = m_spritesIndex[getSpriteIndex(w, h, l, x, y, z, a)];
                                ImagePtr orgSprite = g_sprites.getSpriteImage(m_spritesIndex[getSpriteIndex(w, h, l, x, y, z, a)]);
                                if (!orgSprite) continue;
                                Point src(spriteSize * (m_size.width() - w - 1 + m_size.width() * x + m_size.width() * m_numPatternX * l),
                                    spriteSize * (m_size.height() - h - 1 + m_size.height() * y + m_size.height() * m_numPatternY * a + m_size.height() * m_numPatternY * m_animationPhases * z));
                                src = src * 2;
                                ImagePtr newSprite(new Image(Size(orgSprite->getSize() * 2)));
                                for (int x = 0; x < newSprite->getSize().width(); ++x) {
                                    for (int y = 0; y < newSprite->getSize().height(); ++y) {
                                        newSprite->setPixel(x, y, image->getPixel(src.x + x, src.y + y));
                                    }
                                }
                                replacements[sprite] = newSprite;
                            }
                        }
                    }
                }
            }
        }
    }
}

void ThingType::unserializeOtml(const OTMLNodePtr& node)
{
    for(const OTMLNodePtr& node2 : node->children()) {
        if(node2->tag() == "opacity")
            m_opacity = node2->value<float>();
        else if(node2->tag() == "notprewalkable")
            m_attribs.set(ThingAttrNotPreWalkable, node2->value<bool>());
        else if(node2->tag() == "image")
            m_customImage = node2->value();
        else if(node2->tag() == "full-ground") {
            if(node2->value<bool>())
                m_attribs.set(ThingAttrFullGround, true);
            else
                m_attribs.remove(ThingAttrFullGround);
        }
    }
}

void ThingType::unload()
{
    m_textures.clear();
    m_texturesFramesRects.clear();
    m_texturesFramesOriginRects.clear();
    m_texturesFramesOffsets.clear();

    m_textures.resize(m_animationPhases);
    m_texturesFramesRects.resize(m_animationPhases);
    m_texturesFramesOriginRects.resize(m_animationPhases);
    m_texturesFramesOffsets.resize(m_animationPhases);

    m_loaded = false;
}

DrawQueueItem* ThingType::draw(const Point& dest, int layer, int xPattern, int yPattern, int zPattern, int animationPhase, Color color, LightView* lightView)
{
    if (m_null)
        return nullptr;

    if (animationPhase < 0 || animationPhase >= m_animationPhases)
        return nullptr;

    const TexturePtr& texture = getTexture(animationPhase); // texture might not exists, neither its rects.
    if (!texture)
        return nullptr;

    uint frameIndex = getTextureIndex(layer, xPattern, yPattern, zPattern);
    if (frameIndex >= m_texturesFramesRects[animationPhase].size())
        return nullptr;

    Point textureOffset = m_texturesFramesOffsets[animationPhase][frameIndex];
    Rect textureRect = m_texturesFramesRects[animationPhase][frameIndex];

    Rect screenRect(dest + (textureOffset - m_displacement * g_sprites.getOffsetFactor() - (m_size.toPoint() - Point(1, 1)) * g_sprites.spriteSize()), textureRect.size());

    bool useOpacity = m_opacity < 1.0f;
    if (useOpacity)
        color.setAlpha(m_opacity);

    if (lightView && hasLight())
        lightView->addLight(screenRect.center(), getLight());

    return g_drawQueue->addTexturedRect(screenRect, texture, textureRect, color);
}

DrawQueueItem* ThingType::draw(const Rect& dest, int layer, int xPattern, int yPattern, int zPattern, int animationPhase, Color color)
{
    if (m_null)
        return nullptr;

    if (animationPhase < 0 || animationPhase >= m_animationPhases)
        return nullptr;

    const TexturePtr& texture = getTexture(animationPhase); // texture might not exists, neither its rects.
    if (!texture)
        return nullptr;

    uint frameIndex = getTextureIndex(layer, xPattern, yPattern, zPattern);
    if (frameIndex >= m_texturesFramesRects[animationPhase].size())
        return nullptr;

    Point textureOffset = m_texturesFramesOffsets[animationPhase][frameIndex];
    Rect textureRect = m_texturesFramesRects[animationPhase][frameIndex];

    bool useOpacity = m_opacity < 1.0f;
    if (useOpacity)
        color.setAlpha(m_opacity);

    Size size = m_size * g_sprites.spriteSize();
    if (!size.isValid())
        return nullptr;

    // size correction for some too big items
    if ((m_size.width() > 1 || m_size.height() > 1) &&
        textureRect.width() <= g_sprites.spriteSize() && textureRect.height() <= g_sprites.spriteSize()) {
        size = Size(g_sprites.spriteSize(), g_sprites.spriteSize());
        textureOffset = Point((g_sprites.spriteSize() - textureRect.width()) / m_size.width(),
                              (g_sprites.spriteSize() - textureRect.height()) / m_size.height());
    }

    float scale = std::min<float>((float)dest.width() / size.width(), (float)dest.height() / size.height());
    return g_drawQueue->addTexturedRect(Rect(dest.topLeft() + (textureOffset * scale), textureRect.size() * scale), texture, textureRect, color);
}

std::shared_ptr<DrawOutfitParams> ThingType::drawOutfit(const Point& dest, int maskLayer, int xPattern, int yPattern, int zPattern, int animationPhase, Color color, LightView* lightView)
{
    if (m_null)
        return nullptr;

    if (animationPhase < 0 || animationPhase >= m_animationPhases)
        return nullptr;

    const TexturePtr& texture = getTexture(animationPhase); // texture might not exists, neither its rects.
    if (!texture)
        return nullptr;

    uint frameIndex = getTextureIndex(0, xPattern, yPattern, zPattern);
    uint frameIndex2 = getTextureIndex(maskLayer, xPattern, yPattern, zPattern);
    if (frameIndex >= m_texturesFramesRects[animationPhase].size() || frameIndex2 >= m_texturesFramesRects[animationPhase].size())
        return nullptr;

    Point textureOffset = m_texturesFramesOffsets[animationPhase][frameIndex];
    Point textureOffset2 = m_texturesFramesOffsets[animationPhase][frameIndex2];
    Rect textureRect = m_texturesFramesRects[animationPhase][frameIndex];
    Rect textureRect2 = m_texturesFramesRects[animationPhase][frameIndex2];
    Size size = textureRect.size();
    if (!size.isValid())
        return nullptr;
    Rect screenRect(dest + (textureOffset - m_displacement * g_sprites.getOffsetFactor() - (m_size.toPoint() - Point(1, 1)) * g_sprites.spriteSize()), textureRect.size());

    bool useOpacity = m_opacity < 1.0f;
    if (useOpacity)
        color.setAlpha(m_opacity);

    if (lightView && hasLight())
        lightView->addLight(screenRect.center(), getLight());

    Point offset = textureOffset - textureOffset2;
    offset += textureRect2.topLeft() - textureRect.topLeft();

    return std::shared_ptr< DrawOutfitParams>(new DrawOutfitParams
                           { screenRect, texture, textureRect, offset, color});
}

Rect ThingType::getDrawSize(const Point& dest, int layer, int xPattern, int yPattern, int zPattern, int animationPhase)
{
    if (m_null)
        return Rect(0, 0, 1, 1);

    if (animationPhase < 0 || animationPhase >= m_animationPhases)
        return Rect(0, 0, 1, 1);

    const TexturePtr& texture = getTexture(animationPhase); // texture might not exists, neither its rects.
    if (!texture)
        return Rect(0, 0, 1, 1);

    uint frameIndex = getTextureIndex(layer, xPattern, yPattern, zPattern);
    if (frameIndex >= m_texturesFramesRects[animationPhase].size())
        return Rect(0, 0, 1, 1);

    Point textureOffset = m_texturesFramesOffsets[animationPhase][frameIndex];
    Rect textureRect = m_texturesFramesRects[animationPhase][frameIndex];
    return Rect(dest + textureOffset - m_displacement - (m_size.toPoint() - Point(1, 1)) * g_sprites.spriteSize(), textureRect.size());
}

void ThingType::drawWithShader(const Point& dest, int layer, int xPattern, int yPattern, int zPattern, int animationPhase, const std::string& shader, Color color, LightView* lightView)
{
    if (m_null)
        return;

    if (animationPhase < 0 || animationPhase >= m_animationPhases)
        return;

    const TexturePtr& texture = getTexture(animationPhase); // texture might not exists, neither its rects.
    if (!texture)
        return;

    uint frameIndex = getTextureIndex(layer, xPattern, yPattern, zPattern);
    if (frameIndex >= m_texturesFramesRects[animationPhase].size())
        return;

    Point textureOffset = m_texturesFramesOffsets[animationPhase][frameIndex];
    Rect textureRect = m_texturesFramesRects[animationPhase][frameIndex];

    Rect screenRect(dest + (textureOffset - m_displacement * g_sprites.getOffsetFactor() - (m_size.toPoint() - Point(1, 1)) * g_sprites.spriteSize()), textureRect.size());

    bool useOpacity = m_opacity < 1.0f;
    if (useOpacity)
        color.setAlpha(m_opacity);

    if (lightView && hasLight())
        lightView->addLight(screenRect.center(), getLight());

    DrawQueueItemTexturedRect* thing = new DrawQueueItemThingWithShader(screenRect, texture, textureRect, textureOffset, screenRect.center(), 0, shader);
    g_drawQueue->add(thing);

    //return g_drawQueue->addTexturedRect(screenRect, texture, textureRect, color);
}

void ThingType::drawWithShader(const Rect& dest, int layer, int xPattern, int yPattern, int zPattern, int animationPhase, const std::string& shader, Color color)
{
    if (m_null)
        return;

    if (animationPhase < 0 || animationPhase >= m_animationPhases)
        return;

    const TexturePtr& texture = getTexture(animationPhase); // texture might not exists, neither its rects.
    if (!texture)
        return;

    uint frameIndex = getTextureIndex(layer, xPattern, yPattern, zPattern);
    if (frameIndex >= m_texturesFramesRects[animationPhase].size())
        return;

    Point textureOffset = m_texturesFramesOffsets[animationPhase][frameIndex];
    Rect textureRect = m_texturesFramesRects[animationPhase][frameIndex];

    bool useOpacity = m_opacity < 1.0f;
    if (useOpacity)
        color.setAlpha(m_opacity);

    Size size = m_size * g_sprites.spriteSize();
    if (!size.isValid())
        return;

    // size correction for some too big items
    if ((m_size.width() > 1 || m_size.height() > 1) &&
        textureRect.width() <= g_sprites.spriteSize() && textureRect.height() <= g_sprites.spriteSize()) {
        size = Size(g_sprites.spriteSize(), g_sprites.spriteSize());
        textureOffset = Point((g_sprites.spriteSize() - textureRect.width()) / m_size.width(),
            (g_sprites.spriteSize() - textureRect.height()) / m_size.height());
    }

    float scale = std::min<float>((float)dest.width() / size.width(), (float)dest.height() / size.height());

    Rect screenRect = Rect(dest.topLeft() + (textureOffset * scale), textureRect.size() * scale);
    DrawQueueItemTexturedRect* thing = new DrawQueueItemThingWithShader(screenRect, texture, textureRect, textureOffset, screenRect.center(), 0, shader);
    g_drawQueue->add(thing);

    //return g_drawQueue->addTexturedRect(Rect(dest.topLeft() + (textureOffset * scale), textureRect.size() * scale), texture, textureRect, color);
}

const TexturePtr& ThingType::getTexture(int animationPhase)
{
    m_lastUsage = g_clock.seconds();

    int spriteSize = g_sprites.spriteSize();
    TexturePtr& animationPhaseTexture = m_textures[animationPhase];
    if(!animationPhaseTexture) {
        bool useCustomImage = false; 
        if(animationPhase == 0 && !m_customImage.empty())
            useCustomImage = true;

        // we don't need layers in common items, they will be pre-drawn
        int textureLayers = 1;
        int numLayers = m_layers;
        if(m_category == ThingCategoryCreature && numLayers >= 2) {
            // otcv8 optimization from 5 to 2 layers
            textureLayers = 2;
            numLayers = 2;
        }

        int indexSize = textureLayers * m_numPatternX * m_numPatternY * m_numPatternZ;
        Size textureSize = getBestTextureDimension(m_size.width(), m_size.height(), indexSize);
        ImagePtr fullImage;

        if(useCustomImage)
            fullImage = Image::load(m_customImage);
        else
            fullImage = ImagePtr(new Image(textureSize * spriteSize));

        m_texturesFramesRects[animationPhase].resize(indexSize);
        m_texturesFramesOriginRects[animationPhase].resize(indexSize);
        m_texturesFramesOffsets[animationPhase].resize(indexSize);

        for(int z = 0; z < m_numPatternZ; ++z) {
            for(int y = 0; y < m_numPatternY; ++y) {
                for(int x = 0; x < m_numPatternX; ++x) {
                    for(int l = 0; l < numLayers; ++l) {
                        bool spriteMask = (m_category == ThingCategoryCreature && l > 0);
                        int frameIndex = getTextureIndex(l % textureLayers, x, y, z);
                        Point framePos = Point(frameIndex % (textureSize.width() / m_size.width()) * m_size.width(),
                                               frameIndex / (textureSize.width() / m_size.width()) * m_size.height()) * spriteSize;

                        if (!useCustomImage) {
                            for (int h = 0; h < m_size.height(); ++h) {
                                for (int w = 0; w < m_size.width(); ++w) {
                                    uint spriteIndex = getSpriteIndex(w, h, spriteMask ? 1 : l, x, y, z, animationPhase);
                                    ImagePtr spriteImage = g_sprites.getSpriteImage(m_spritesIndex[spriteIndex]);
                                    if (!spriteImage) {
                                        continue;
                                    }
                                    Point spritePos = Point(m_size.width() - w - 1,
                                                            m_size.height() - h - 1) * spriteSize;
                                    fullImage->blit(framePos + spritePos, spriteImage);
                                }
                            }
                        }

                        Rect drawRect(framePos + Point(m_size.width(), m_size.height()) * spriteSize - Point(1,1), framePos);
                        for(int x = framePos.x; x < framePos.x + m_size.width() * spriteSize; ++x) {
                            for(int y = framePos.y; y < framePos.y + m_size.height() * spriteSize; ++y) {
                                uint8 *p = fullImage->getPixel(x,y);
                                if(p[3] != 0x00) {
                                    drawRect.setTop   (std::min<int>(y, (int)drawRect.top()));
                                    drawRect.setLeft  (std::min<int>(x, (int)drawRect.left()));
                                    drawRect.setBottom(std::max<int>(y, (int)drawRect.bottom()));
                                    drawRect.setRight (std::max<int>(x, (int)drawRect.right()));
                                }
                            }
                        }

                        m_texturesFramesRects[animationPhase][frameIndex] = drawRect;
                        m_texturesFramesOriginRects[animationPhase][frameIndex] = Rect(framePos, Size(m_size.width(), m_size.height()) * spriteSize);// *0.5;
                        m_texturesFramesOffsets[animationPhase][frameIndex] = (drawRect.topLeft() - framePos);
                    }
                }
            }
        }
        animationPhaseTexture = TexturePtr(new Texture(fullImage, true, false, true));
        m_loaded = true;
    }
    return animationPhaseTexture;
}

Size ThingType::getBestTextureDimension(int w, int h, int count)
{
    const int MAX = g_sprites.spriteSize();

    int k = 1;
    while(k < w)
        k<<=1;
    w = k;

    k = 1;
    while(k < h)
        k<<=1;
    h = k;

    int numSprites = w*h*count;
    VALIDATE(numSprites <= MAX*MAX);
    VALIDATE(w <= MAX);
    VALIDATE(h <= MAX);

    Size bestDimension = Size(MAX, MAX);
    for(int i=w;i<=MAX;i<<=1) {
        for(int j=h;j<=MAX;j<<=1) {
            Size candidateDimension = Size(i, j);
            if(candidateDimension.area() < numSprites)
                continue;
            if((candidateDimension.area() < bestDimension.area()) ||
               (candidateDimension.area() == bestDimension.area() && candidateDimension.width() + candidateDimension.height() < bestDimension.width() + bestDimension.height()))
                bestDimension = candidateDimension;
        }
    }

    return bestDimension;
}

uint ThingType::getSpriteIndex(int w, int h, int l, int x, int y, int z, int a) {
    uint index =
        ((((((a % m_animationPhases)
        * m_numPatternZ + z)
        * m_numPatternY + y)
        * m_numPatternX + x)
        * m_layers + l)
        * m_size.height() + h)
        * m_size.width() + w;
    VALIDATE(index < m_spritesIndex.size());
    return index;
}

uint ThingType::getTextureIndex(int l, int x, int y, int z) {
    return ((l * m_numPatternZ + z)
               * m_numPatternY + y)
               * m_numPatternX + x;
}

int ThingType::getExactSize(int layer, int xPattern, int yPattern, int zPattern, int animationPhase)
{
    if(m_null)
        return 0;

    getTexture(animationPhase); // we must calculate it anyway.
    int frameIndex = getTextureIndex(layer, xPattern, yPattern, zPattern);
    Size size = m_texturesFramesOriginRects[animationPhase][frameIndex].size() - m_texturesFramesOffsets[animationPhase][frameIndex].toSize();
    return std::max<int>(size.width(), size.height());
}

void ThingType::setPathable(bool var)
{
    if(var == true)
        m_attribs.remove(ThingAttrNotPathable);
    else
        m_attribs.set(ThingAttrNotPathable, true);
}

void DrawQueueItemThingWithShader::draw()
{
    if (!m_texture) return;
    PainterShaderProgramPtr shader = g_shaders.getShader(m_shader);
    if (!shader) return DrawQueueItemTexturedRect::draw();
    bool useFramebuffer = m_dest.size() != m_src.size();

    if (useFramebuffer) {
        g_framebuffers.getTemporaryFrameBuffer()->resize(m_src.size());
        g_framebuffers.getTemporaryFrameBuffer()->bind();
        g_painter->clear(Color::alpha);
    }

    g_painter->setShaderProgram(shader);
    g_painter->setOffset(m_offset);
    shader->setCenter(m_center);
    shader->bindMultiTextures();
    if (useFramebuffer) {
        g_painter->drawTexturedRect(Rect(0, 0, m_src.size()), m_texture, m_src);
    }
    else {
        g_painter->drawTexturedRect(m_dest, m_texture, m_src);
    }
    g_painter->resetShaderProgram();

    if (useFramebuffer) {
        g_framebuffers.getTemporaryFrameBuffer()->release();
        g_painter->resetColor();
        g_framebuffers.getTemporaryFrameBuffer()->draw(m_dest);
    }
}