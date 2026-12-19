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


#include "minimap.h"
#include "tile.h"
#include "game.h"
#include "spritemanager.h"

#include <framework/graphics/image.h>
#include <framework/graphics/texture.h>
#include <framework/graphics/painter.h>
#include <framework/graphics/image.h>
#include <framework/graphics/framebuffermanager.h>
#include <framework/core/resourcemanager.h>
#include <framework/core/filestream.h>
#include <zlib.h>

#include <framework/util/stats.h>

Minimap g_minimap;

void MinimapBlock::clean()
{
    m_tiles.fill(MinimapTile());
    m_texture.reset();
    m_mustUpdate = false;
}

void MinimapBlock::update()
{
    if(!m_mustUpdate)
        return;

    ImagePtr image(new Image(Size(MMBLOCK_SIZE, MMBLOCK_SIZE)));

    bool shouldDraw = false;
    for(int x=0;x<MMBLOCK_SIZE;++x) {
        for(int y=0;y<MMBLOCK_SIZE;++y) {
            uint8 c = getTile(x, y).color;
            Color col = Color::alpha;
            if(c != 255) {
                col = Color::from8bit(c);
                shouldDraw = true;
            }
            image->setPixel(x, y, col);
        }
    }

    if(shouldDraw) {
        m_texture = TexturePtr(new Texture(image));
    } else
        m_texture.reset();

    m_mustUpdate = false;
}

void MinimapBlock::updateTile(int x, int y, const MinimapTile& tile)
{
    if(m_tiles[getTileIndex(x,y)].color != tile.color)
        m_mustUpdate = true;

    m_tiles[getTileIndex(x,y)] = tile;
}

void Minimap::init()
{
}

void Minimap::terminate()
{
    clean();
}

void Minimap::clean()
{
    std::lock_guard<std::mutex> lock(m_lock);
    for(int i=0;i<=Otc::MAX_Z;++i)
        m_tileBlocks[i].clear();
}

void Minimap::draw(const Rect& screenRect, const Position& mapCenter, float scale, const Color& color)
{
    if(screenRect.isEmpty())
        return;

    Rect mapRect = calcMapRect(screenRect, mapCenter, scale);
    g_drawQueue->addFilledRect(screenRect, color);

    if(MMBLOCK_SIZE*scale <= 1 || !mapCenter.isMapPosition()) {
        return;
    }

    size_t drawQueueStart = g_drawQueue->size();
    Point blockOff = getBlockOffset(mapRect.topLeft());
    Point off = Point((mapRect.size() * scale).toPoint() - screenRect.size().toPoint())/2;
    Point start = screenRect.topLeft() -(mapRect.topLeft() - blockOff)*scale - off;

    for(int y = blockOff.y, ys = start.y;ys<screenRect.bottom();y += MMBLOCK_SIZE, ys += MMBLOCK_SIZE*scale) {
        if(y < 0 || y >= 65536)
            continue;

        for(int x = blockOff.x, xs = start.x;xs<screenRect.right();x += MMBLOCK_SIZE, xs += MMBLOCK_SIZE*scale) {
            if(x < 0 || x >= 65536)
                continue;

            Position blockPos(x, y, mapCenter.z);
            if(!hasBlock(blockPos))
                continue;

            MinimapBlock& block = getBlock(Position(x, y, mapCenter.z));
            block.update();

            const TexturePtr& tex = block.getTexture();
            if(tex) {
                Rect src(0, 0, MMBLOCK_SIZE, MMBLOCK_SIZE);
                Rect dest(xs, ys, MMBLOCK_SIZE * scale, MMBLOCK_SIZE * scale);

                g_drawQueue->addTexturedRect(dest, tex, src);
            }
        }
    }

    g_drawQueue->setClip(drawQueueStart, screenRect);
}

Point Minimap::getTilePoint(const Position& pos, const Rect& screenRect, const Position& mapCenter, float scale)
{
    if(screenRect.isEmpty() || pos.z != mapCenter.z)
        return Point(-1,-1);

    Rect mapRect = calcMapRect(screenRect, mapCenter, scale);
    Point off = Point((mapRect.size() * scale).toPoint() - screenRect.size().toPoint())/2;
    Point posoff = (Point(pos.x,pos.y) - mapRect.topLeft())*scale;
    return posoff + screenRect.topLeft() - off + (Point(1,1)*scale)/2;
}

Position Minimap::getTilePosition(const Point& point, const Rect& screenRect, const Position& mapCenter, float scale)
{
    if(screenRect.isEmpty())
        return Position();

    Rect mapRect = calcMapRect(screenRect, mapCenter, scale);
    Point off = Point((mapRect.size() * scale).toPoint() - screenRect.size().toPoint())/2;
    Point pos2d = (point - screenRect.topLeft() + off)/scale + mapRect.topLeft();
    return Position(pos2d.x, pos2d.y, mapCenter.z);
}

Rect Minimap::getTileRect(const Position& pos, const Rect& screenRect, const Position& mapCenter, float scale)
{
    if(screenRect.isEmpty() || pos.z != mapCenter.z)
        return Rect();

    int tileSize = g_sprites.spriteSize() * scale;
    Rect tileRect(0,0,tileSize, tileSize);
    tileRect.moveCenter(getTilePoint(pos, screenRect, mapCenter, scale));
    return tileRect;
}

Rect Minimap::calcMapRect(const Rect& screenRect, const Position& mapCenter, float scale)
{
    int w = screenRect.width() / scale, h = std::ceil(screenRect.height() / scale);
    Rect mapRect(0,0,w,h);
    mapRect.moveCenter(Point(mapCenter.x, mapCenter.y));
    return mapRect;
}

void Minimap::updateTile(const Position& pos, const TilePtr& tile)
{
    MinimapTile minimapTile;
    if(tile) {
        minimapTile.color = tile->getMinimapColorByte();
        minimapTile.flags |= MinimapTileWasSeen;
        if(!tile->isWalkable(true))
            minimapTile.flags |= MinimapTileNotWalkable;
        if(!tile->isPathable())
            minimapTile.flags |= MinimapTileNotPathable;
        minimapTile.speed = std::min<int>((int)std::ceil(tile->getGroundSpeed() / 10.0f), 255);
    } else {
        minimapTile.color = 255;
        minimapTile.flags |= MinimapTileEmpty;
        minimapTile.speed = 1;
    }

    if(minimapTile != MinimapTile()) {
        MinimapBlock& block = getBlock(pos);
        Point offsetPos = getBlockOffset(Point(pos.x, pos.y));
        // Conta so mudanca REAL de conteudo. O servidor redescreve tiles o tempo
        // todo; sem esta comparacao o contador nunca zeraria e o autosave viraria
        // um zlib sincrono a cada intervalo, mesmo parado em area conhecida.
        if(block.getTile(pos.x - offsetPos.x, pos.y - offsetPos.y) != minimapTile)
            ++m_dirtyTiles;
        block.updateTile(pos.x - offsetPos.x, pos.y - offsetPos.y, minimapTile);
        block.justSaw();
    }
}

const MinimapTile& Minimap::getTile(const Position& pos)
{
    static MinimapTile nulltile;
    if(pos.z <= Otc::MAX_Z && hasBlock(pos)) {
        MinimapBlock& block = getBlock(pos);
        Point offsetPos = getBlockOffset(Point(pos.x, pos.y));
        return block.getTile(pos.x - offsetPos.x, pos.y - offsetPos.y);
    }
    return nulltile;
}

std::pair<MinimapBlock_ptr, MinimapTile> Minimap::threadGetTile(const Position& pos) {
    std::lock_guard<std::mutex> lock(m_lock);
    static MinimapTile nulltile;
    
    if (pos.z <= Otc::MAX_Z && hasBlock(pos)) {
        MinimapBlock_ptr block = m_tileBlocks[pos.z][getBlockIndex(pos)];
        if (block) {
            Point offsetPos = getBlockOffset(Point(pos.x, pos.y));
            return std::make_pair(block, block->getTile(pos.x - offsetPos.x, pos.y - offsetPos.y));
        }
    }
    return std::make_pair(nullptr, nulltile);
}

bool Minimap::loadImage(const std::string& fileName, const Position& topLeft, float colorFactor)
{
    if(colorFactor <= 0.01f)
        colorFactor = 1.0f;

    try {
        ImagePtr image = Image::load(fileName);

        uint8 waterc = Color::to8bit(std::string("#3300cc"));

        // non pathable colors
        Color nonPathableColors[] = {
            std::string("#ffff00"), // yellow
        };

        // non walkable colors
        Color nonWalkableColors[] = {
            std::string("#000000"), // oil, black
            std::string("#006600"), // trees, dark green
            std::string("#ff3300"), // walls, red
            std::string("#666666"), // mountain, grey
            std::string("#ff6600"), // lava, orange
            std::string("#00ff00"), // positon
            std::string("#ccffff"), // ice, very light blue
        };

        for(int y=0;y<image->getHeight();++y) {
            for(int x=0;x<image->getWidth();++x) {
                Color color = *(uint32*)image->getPixel(x,y);
                uint8 c = Color::to8bit(color * colorFactor);
                int flags = 0;

                if(c == waterc || color.a() == 0) {
                    flags |= MinimapTileNotWalkable;
                    c = 255; // alpha
                }

                if(flags != 0) {
                    for(Color &col : nonWalkableColors) {
                        if(col == color) {
                            flags |= MinimapTileNotWalkable;
                            break;
                        }
                    }
                }

                if(flags != 0) {
                    for(Color &col : nonPathableColors) {
                        if(col == color) {
                            flags |= MinimapTileNotPathable;
                            break;
                        }
                    }
                }

                if(c == 255)
                    continue;

                Position pos(topLeft.x + x, topLeft.y + y, topLeft.z);
                MinimapBlock& block = getBlock(pos);
                Point offsetPos = getBlockOffset(Point(pos.x, pos.y));
                MinimapTile& tile = block.getTile(pos.x - offsetPos.x, pos.y - offsetPos.y);
                if(!(tile.flags & MinimapTileWasSeen)) {
                    tile.color = c;
                    tile.flags = flags;
                    block.mustUpdate();
                }
            }
        }
        return true;
    } catch(stdext::exception& e) {
        g_logger.error(stdext::format("failed to load OTMM minimap: %s", e.what()));
        return false;
    }
}

void Minimap::saveImage(const std::string& fileName, const Rect& mapRect)
{
    //TODO
}

bool Minimap::loadOtmm(const std::string& fileName, bool readOnlyBase)
{
    try {
        FileStreamPtr fin = g_resources.openFile(fileName, g_game.getFeature(Otc::GameDontCacheFiles));
        if(!fin)
            stdext::throw_exception("unable to open file");

        uint32 signature = fin->getU32();
        if(signature != OTMM_SIGNATURE)
            stdext::throw_exception("invalid OTMM file");

        uint16 start = fin->getU16();
        uint16 version = fin->getU16();
        fin->getU32(); // flags

        switch(version) {
            case 1: {
                fin->getString(); // description
                break;
            }
            default:
                stdext::throw_exception("OTMM version not supported");
        }

        fin->seek(start);

        uint blockSize = MMBLOCK_SIZE * MMBLOCK_SIZE * sizeof(MinimapTile);
        std::vector<uchar> compressBuffer(compressBound(blockSize));
        std::vector<uchar> decompressBuffer(blockSize);

        while(true) {
            Position pos;
            pos.x = fin->getU16();
            pos.y = fin->getU16();
            pos.z = fin->getU8();

            // end of file or file is corrupted
            if(!pos.isValid() || pos.z >= Otc::MAX_Z+1)
                break;

            MinimapBlock& block = getBlock(pos);
            ulong len = fin->getU16();
            ulong destLen = blockSize;
            fin->read(compressBuffer.data(), len);
            int ret = uncompress(decompressBuffer.data(), &destLen, compressBuffer.data(), len);
            if(ret != Z_OK || destLen != blockSize)
                break;

            // UNIAO tile a tile, nao memcpy do bloco inteiro.
            //
            // O memcpy trocava os 4096 tiles do bloco pelos do arquivo em carga,
            // entao o ULTIMO arquivo carregado vencia BLOCO A BLOCO e a ordem em
            // minimap.lua virava um campo minado. Medicao do /data/minimap.otmm:
            // 3775 blocos, ocupacao AGREGADA de 37% e MEDIANA de 12,2% por bloco
            // (68% dos blocos com menos da metade preenchida) -- ou seja, um bloco
            // que o jogador tinha explorado inteiro era substituido por um 12%
            // cheio. Com a uniao, quem ja conhece o tile vence e quem nao conhece
            // aceita o que vier; a ordem passa a definir so a PRECEDENCIA por tile.
            //
            // O criterio de "conhece" e `!= MinimapTile()`, o MESMO que
            // Minimap::updateTile usa na linha 204 para decidir se vale guardar o
            // tile. Testar so `flags & MinimapTileWasSeen` seria ERRADO: tile vazio
            // recebe flags = MinimapTileEmpty SEM o bit WasSeen (linha 200), e
            // map.cpp:1531 usa justamente MinimapTileEmpty para bloquear no no A*.
            // Descartar esses tiles faria o cavebot tracar rota por dentro de
            // parede depois de todo reload.
            {
                static const MinimapTile nullTile;
                auto& tiles = block.getTiles();
                const MinimapTile* in = (const MinimapTile*)decompressBuffer.data();
                for(uint i = 0; i < MMBLOCK_SIZE * MMBLOCK_SIZE; ++i) {
                    if(tiles[i] != nullTile) continue;   // destino ja sabe deste tile
                    if(in[i] == nullTile)     continue;  // origem nao sabe nada
                    tiles[i] = in[i];
                }
            }
            block.mustUpdate();
            // wasSeen() tem UM unico consumidor em todo o codebase: o filtro do
            // saveOtmm. Marcar a base fazia cada save recomprimir os 3775 blocos
            // do mundo (44,2 MB de zlib nivel 3, sincrono na thread do jogo).
            // O pathfinder usa a flag por TILE MinimapTileWasSeen, que vive dentro
            // dos bytes copiados acima e nao e afetada por isto.
            if(!readOnlyBase)
                block.justSaw();
        }

        fin->close();
        return true;
    } catch(stdext::exception& e) {
        g_logger.error(stdext::format("failed to load OTMM minimap: %s", e.what()));
        return false;
    }
}

void Minimap::saveOtmm(const std::string& fileName)
{
    try {
        stdext::timer saveTimer;

#ifndef ANDROID
        std::string tmpFileName = fileName;
        tmpFileName += ".tmp";
        const std::string alvoEscrita = tmpFileName;
#else
        const std::string alvoEscrita = fileName;
#endif

        // [MINIMAP-1-ESCRITA] (06/09/2026) Monta o arquivo INTEIRO em memoria e
        // grava numa chamada so. Antes cada campo (addU16/addU8/write) era um
        // PHYSFS_writeBytes; em WASM cada um desses atravessa a camada de
        // arquivos do emscripten, e com ~5 chamadas por bloco o save custava,
        // MEDIDO em producao com 4 slots: 4632 ms (330 blocos), 4463 ms (76),
        // 3211 ms (225) e 2906 ms (68) -- sincrono, na thread que os quatro
        // iframes do painel dividem. Era a maior fonte dos engasgos em que "o
        // fps vai a 1" e que trocam de slot (o autosave e a cada 2 min por
        // slot, em instantes diferentes). O tempo nao estava na compressao:
        // 76 blocos em 4463 ms dao 59 ms por bloco, absurdo para 16 KB de zlib.
        // Os bytes gravados sao os MESMOS: little-endian explicito, mesma ordem
        // de campos e mesmo marcador de fim, entao o loadOtmm nao muda.
        std::string buf;
        buf.reserve(1 << 20);
        auto put8  = [&buf](uint8 v) { buf.push_back((char)v); };
        auto put16 = [&buf](uint16 v) { buf.push_back((char)(v & 0xFF)); buf.push_back((char)((v >> 8) & 0xFF)); };
        auto put32 = [&buf](uint32 v) { for (int i = 0; i < 4; ++i) buf.push_back((char)((v >> (8 * i)) & 0xFF)); };
        auto putRaw = [&buf](const void* p, size_t n) { buf.append((const char*)p, n); };

        //TODO: compression flag with zlib
        uint32 flags = 0;

        // header
        put32(OTMM_SIGNATURE);
        put16(0); // data start, will be overwritten later
        put16(OTMM_VERSION);
        put32(flags);

        // version 1 header
        {
            const std::string desc = "OTMM 1.0";
            put16((uint16)desc.size());
            putRaw(desc.data(), desc.size());
        }

        // go back and rewrite where the map data starts
        uint32 start = (uint32)buf.size();
        buf[4] = (char)(start & 0xFF);
        buf[5] = (char)((start >> 8) & 0xFF);

        uint blockSize = MMBLOCK_SIZE * MMBLOCK_SIZE * sizeof(MinimapTile);
        std::vector<uchar> compressBuffer(compressBound(blockSize));
        const int COMPRESS_LEVEL = 3;
        uint32 written = 0;
        // Reparticao do custo: sem ela, "saveOtmm em 4463 ms" nao diz se o tempo
        // esta no zlib, na montagem do buffer ou na escrita -- e cada palpite
        // errado custa um ciclo de build+deploy+F5 do Lucas.
        int msCompress = 0, msEscrita = 0;

        for(uint8_t z = 0; z <= Otc::MAX_Z; ++z) {
            for(auto& it : m_tileBlocks[z]) {
                int index = it.first;
                MinimapBlock& block = *it.second;
                if(!block.wasSeen())
                    continue;

                Position pos = getIndexPosition(index, z);
                put16(pos.x);
                put16(pos.y);
                put8(pos.z);

                ulong len = blockSize;
                stdext::timer tc;
                int ret = compress2(compressBuffer.data(), &len, (uchar*)&block.getTiles(), blockSize, COMPRESS_LEVEL);
                msCompress += (int)tc.elapsed_millis();
                VALIDATE(ret == Z_OK);
                put16((uint16)len);
                putRaw(compressBuffer.data(), len);
                ++written;
            }
        }

        // end of file
        Position invalidPos;
        put16(invalidPos.x);
        put16(invalidPos.y);
        put8(invalidPos.z);

        {
            stdext::timer te;
            if (!g_resources.writeFileBuffer(alvoEscrita, (const uchar*)buf.data(), (uint)buf.size()))
                stdext::throw_exception(stdext::format("writeFileBuffer falhou em '%s'", alvoEscrita));
            msEscrita = (int)te.elapsed_millis();
        }

        m_dirtyTiles = 0;
        // O saveTimer da linha 382 nunca era lido. Sem este log toda discussao de
        // intervalo do autosave e chute; com ele o custo real em WASM vira numero.
        g_logger.error(stdext::format(
            "[minimap] saveOtmm %s: %d blocos, %d KB em %d ms (zlib=%d ms escrita=%d ms resto=%d ms)",
            fileName, (int)written, (int)(buf.size() / 1024), (int)saveTimer.elapsed_millis(),
            msCompress, msEscrita, (int)saveTimer.elapsed_millis() - msCompress - msEscrita));

#ifndef ANDROID
        std::filesystem::path filePath(g_resources.getWriteDir()), tmpFilePath(g_resources.getWriteDir());
        filePath += fileName;
        tmpFilePath += tmpFileName;
        // O guarda antigo era `file_size > 1024`. Ele NUNCA mordia porque todo save
        // reincluia os 3775 blocos do pacote (1,6 MB). Com readOnlyBase o save passa
        // a conter so o que o jogador explorou: 5 blocos de dungeon dao ~650 bytes e
        // seriam DESCARTADOS em silencio -- exatamente o bug que este patch conserta.
        // O criterio correto nao e tamanho, e "escrevi algum bloco?". Escrita rasgada
        // lanca excecao antes de chegar aqui, entao a protecao original (nao promover
        // arquivo truncado por cima de um bom) continua valendo.
        if(written > 0) {
            std::filesystem::rename(tmpFilePath, filePath);
        } else {
            // Sem isto sobra um .tmp orfao que o IDBFS ainda sincroniza como lixo.
            g_resources.deleteFile(tmpFileName);
        }
#endif
    } catch (stdext::exception& e) {
        g_logger.error(stdext::format("failed to save OTMM minimap: %s", e.what()));
    } catch (std::exception& e) {
        g_logger.error(stdext::format("failed to save OTMM minimap: %s", e.what()));
    }
}
