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

#include <framework/global.h>

#include "string.h"
#include "format.h"
#include <boost/algorithm/string.hpp>
#include <ctype.h>
#include <physfs.h>

#ifdef _MSC_VER
    #pragma warning(disable:4267) // '?' : conversion from 'A' to 'B', possible loss of data
#endif

namespace stdext {

std::string resolve_path(const std::string& filePath, std::string sourcePath)
{
    if (filePath.empty())
        return "";
    if(stdext::starts_with(filePath, "/"))
        return filePath;
    if(!stdext::ends_with(sourcePath, "/")) {
        std::size_t slashPos = sourcePath.find_last_of("/");
        if(slashPos == std::string::npos)
            throw_exception(format("invalid source path '%s', for file '%s'", sourcePath, filePath));
        sourcePath = sourcePath.substr(0, slashPos + 1);
    }
    return sourcePath + filePath;
}

std::string date_time_string()
{
    char date[32];
    std::time_t tnow;
    std::time(&tnow);
    std::tm* ts = std::localtime(&tnow);
    std::strftime(date, 32, "%b %d %Y %H:%M:%S", ts);
    return std::string(date);
}

std::string timestamp_to_date(time_t tnow)
{
    char date[32];
    std::tm* ts = std::localtime(&tnow);
    std::strftime(date, 32, "%b %d %Y %H:%M:%S", ts);
    return std::string(date);
}

std::string dec_to_hex(uint32_t num)
{
    std::string str;
    std::ostringstream o;
    o << std::setw(8) << std::setfill('0') << std::hex << num;
    str = o.str();
    return str;
}

std::string dec_to_hex(uint64_t num)
{
    std::string str;
    std::ostringstream o;
    o << std::setw(16) << std::setfill('0') << std::hex << num;
    str = o.str();
    return str;
}

uint64_t hex_to_dec(const std::string& str)
{
    uint64_t num;
    std::istringstream i(str);
    i >> std::hex >> num;
    return num;
}

bool is_valid_utf8(const std::string& src)
{
    const unsigned char *bytes = (const unsigned char *)src.c_str();
    while(*bytes) {
        if( (// ASCII
             // use bytes[0] <= 0x7F to allow ASCII control characters
                bytes[0] == 0x09 ||
                bytes[0] == 0x0A ||
                bytes[0] == 0x0D ||
                (0x20 <= bytes[0] && bytes[0] <= 0x7E)
            )
        ) {
            bytes += 1;
            continue;
        }
        if( (// non-overlong 2-byte
                (0xC2 <= bytes[0] && bytes[0] <= 0xDF) &&
                (0x80 <= bytes[1] && bytes[1] <= 0xBF)
            )
        ) {
            bytes += 2;
            continue;
        }
        if( (// excluding overlongs
                bytes[0] == 0xE0 &&
                (0xA0 <= bytes[1] && bytes[1] <= 0xBF) &&
                (0x80 <= bytes[2] && bytes[2] <= 0xBF)
            ) ||
            (// straight 3-byte
                ((0xE1 <= bytes[0] && bytes[0] <= 0xEC) ||
                    bytes[0] == 0xEE ||
                    bytes[0] == 0xEF) &&
                (0x80 <= bytes[1] && bytes[1] <= 0xBF) &&
                (0x80 <= bytes[2] && bytes[2] <= 0xBF)
            ) ||
            (// excluding surrogates
                bytes[0] == 0xED &&
                (0x80 <= bytes[1] && bytes[1] <= 0x9F) &&
                (0x80 <= bytes[2] && bytes[2] <= 0xBF)
            )
        ) {
            bytes += 3;
            continue;
        }
        if( (// planes 1-3
                bytes[0] == 0xF0 &&
                (0x90 <= bytes[1] && bytes[1] <= 0xBF) &&
                (0x80 <= bytes[2] && bytes[2] <= 0xBF) &&
                (0x80 <= bytes[3] && bytes[3] <= 0xBF)
            ) ||
            (// planes 4-15
                (0xF1 <= bytes[0] && bytes[0] <= 0xF3) &&
                (0x80 <= bytes[1] && bytes[1] <= 0xBF) &&
                (0x80 <= bytes[2] && bytes[2] <= 0xBF) &&
                (0x80 <= bytes[3] && bytes[3] <= 0xBF)
            ) ||
            (// plane 16
                bytes[0] == 0xF4 &&
                (0x80 <= bytes[1] && bytes[1] <= 0x8F) &&
                (0x80 <= bytes[2] && bytes[2] <= 0xBF) &&
                (0x80 <= bytes[3] && bytes[3] <= 0xBF)
            )
        ) {
            bytes += 4;
            continue;
        }
        return false;
    }
    return true;
}

std::string utf8_to_latin1(const std::string& src)
{
    std::string out;
    for(uint i=0;i<src.length();) {
        uchar c = src[i++];
        if((c >= 32 && c < 128) || c == 0x0d || c == 0x0a || c == 0x09)
            out += c;
        else if(c == 0xc2 || c == 0xc3) {
            uchar c2 = src[i++];
            if(c == 0xc2) {
                if(c2 > 0xa1 && c2 < 0xbb)
                    out += c2;
            } else if(c == 0xc3)
                out += 64 + c2;
        } else if(c >= 0xc4 && c <= 0xdf)
            i += 1;
        else if(c >= 0xe0 && c <= 0xed)
            i += 2;
        else if(c >= 0xf0 && c <= 0xf4)
            i += 3;
    }
    return out;
}

std::string latin1_to_utf8(const std::string& src)
{
    std::string out;
    for(uchar c : src) {
        if((c >= 32 && c < 128) || c == 0x0d || c == 0x0a || c == 0x09)
            out += c;
        else {
            out += 0xc2 + (c > 0xbf);
            out += 0x80 + (c & 0x3f);
        }
    }
    return out;
}

// ---------------------------------------------------------------------------
// CP1252 <-> UTF-8
//
// POR QUE existem, se ja ha utf8_to_latin1/latin1_to_utf8 logo acima: o client
// nao e latin1, e cp1252. A fonte indexa glifo pelo byte cru
// (bitmapfont.cpp: `(uchar)text[i]`, faixa 32..255) sobre um atlas chamado
// literalmente verdana-11px-antialised_cp1252.png, e as celulas de 0x80 a 0x9F
// -- que no latin1 sao controles C1 invisiveis -- estao DESENHADAS (euro, aspas
// curvas, travessao, reticencias). Os dois helpers antigos erram justamente ai:
//   utf8_to_latin1  descarta 0xA0 (NBSP), 0xA1 e 0xBB..0xBF por causa da faixa
//                   `c2 > 0xa1 && c2 < 0xbb`, e nao conhece o bloco 0x80-0x9F
//                   (aspa curva e travessao vem em 3 bytes e caem no ramo de
//                   descarte). Texto copiado de pagina web e cheio dos dois.
//   latin1_to_utf8  manda o byte 0x93 (aspa curva) para U+0093, um controle C1
//                   invisivel, em vez de U+201C.
// Nao alterei aqueles: logger.cpp e x11window.cpp dependem do comportamento
// atual e nao sao WASM. Estas duas funcoes sao novas e usadas so pelo backend
// SDL/Emscripten, onde o navegador fala UTF-8 dos dois lados (SDL_TEXTINPUT vem
// de 'keypress' em UTF-8, e a area de transferencia do navegador tambem).
// ---------------------------------------------------------------------------

// Bloco exclusivo do cp1252 (0x80-0x9F). Indice = byte - 0x80.
// 0 marca as cinco posicoes que o cp1252 deixa indefinidas (0x81, 0x8D, 0x8F,
// 0x90, 0x9D) -- nao existe caractere ali, e o atlas tambem nao desenha nada.
static const uint32_t cp1252_high_table[32] = {
    0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
    0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178
};

static bool cp1252_from_codepoint(uint32_t cp, uchar& out)
{
    if(cp == 0x09 || cp == 0x0A || cp == 0x0D) { out = (uchar)cp; return true; }
    if(cp >= 0x20 && cp <= 0x7E)               { out = (uchar)cp; return true; }
    // 0x7F fica de fora de proposito: o BitmapFont usa o glifo 127 como
    // espacador de 1px do realce de NPC (bitmapfont.cpp:55), nao como caractere.
    //
    // 0xA0 (NBSP) e 0xAD (hifen opcional) tambem ficam de fora, apesar de serem
    // cp1252 validos: medi as celulas do atlas e as duas estao COMPLETAMENTE
    // vazias, com largura calculada 0 -- e o `m_glyphsSize[32].setWidth()` que
    // da largura ao espaco vale so para o byte 32. Deixar passar faria texto
    // colado de pagina web (que troca espaco por NBSP o tempo todo) grudar as
    // palavras. Caem no switch de transliteracao de utf8_to_cp1252: NBSP vira
    // espaco de verdade e o hifen opcional some, que e o que ele significa.
    if(cp > 0xA0 && cp <= 0xFF && cp != 0xAD)  { out = (uchar)cp; return true; }
    for(int i = 0; i < 32; ++i) {
        if(cp1252_high_table[i] && cp1252_high_table[i] == cp) {
            out = (uchar)(0x80 + i);
            return true;
        }
    }
    return false;
}

std::string utf8_to_cp1252(const std::string& src)
{
    std::string out;
    out.reserve(src.size());
    for(size_t i = 0; i < src.size(); ) {
        uchar c = src[i];
        uint32_t cp; size_t len;
        if(c < 0x80)                { cp = c;        len = 1; }
        else if((c & 0xE0) == 0xC0) { cp = c & 0x1F; len = 2; }
        else if((c & 0xF0) == 0xE0) { cp = c & 0x0F; len = 3; }
        else if((c & 0xF8) == 0xF0) { cp = c & 0x07; len = 4; }
        else { ++i; continue; }     // byte de continuacao orfao / invalido
        if(i + len > src.size())    // sequencia cortada no fim do buffer:
            break;                  // parar, nunca ler alem do fim
        bool ok = true;
        for(size_t k = 1; k < len; ++k) {
            uchar cc = src[i + k];
            if((cc & 0xC0) != 0x80) { ok = false; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        i += len;
        if(!ok) continue;

        uchar b;
        if(cp1252_from_codepoint(cp, b)) { out += (char)b; continue; }

        // NAO CABE EM CP1252. Regra explicita, nunca meio caractere:
        // 1) se ha equivalente ASCII obvio, transliterar -- e o caso campeao em
        //    texto colado de navegador (NBSP no lugar de espaco, travessoes);
        // 2) senao, DESCARTAR o caractere inteiro (todos os bytes dele). Emoji,
        //    CJK e cirilico somem. A ausencia e o sinal honesto: o jogo nao tem
        //    esse glifo. Mandar '?' poluiria quem cola um paragrafo inteiro.
        switch(cp) {
            // espacos invisiveis viram espaco de verdade (ver comentario acima)
            case 0x00A0: case 0x2007: case 0x2009: case 0x202F: out += ' ';  break;
            case 0x2010: case 0x2011: case 0x2012: case 0x2015: out += '-';  break;
            case 0x2032: out += '\''; break;
            case 0x2033: out += '"';  break;
            // 0x00AD (hifen opcional), 0x200B (espaco de largura zero) e o resto
            // caem aqui e somem inteiros, de proposito.
            default: break;
        }
    }
    return out;
}

std::string cp1252_to_utf8(const std::string& src)
{
    std::string out;
    out.reserve(src.size());
    for(uchar c : src) {
        if(c == 0x09 || c == 0x0A || c == 0x0D) { out += (char)c; continue; }
        if(c < 0x20) continue;      // controles nao vao para a area de transferencia
        if(c == 0x7F) continue;     // espacador do realce de NPC, nao e texto
        if(c < 0x80) { out += (char)c; continue; }

        uint32_t cp = c;
        if(c < 0xA0) {
            cp = cp1252_high_table[c - 0x80];
            if(!cp) continue;       // posicao indefinida do cp1252
        }
        if(cp < 0x800) {
            out += (char)(0xC0 | (cp >> 6));
            out += (char)(0x80 | (cp & 0x3F));
        } else {
            out += (char)(0xE0 | (cp >> 12));
            out += (char)(0x80 | ((cp >> 6) & 0x3F));
            out += (char)(0x80 | (cp & 0x3F));
        }
    }
    return out;
}

#ifdef WIN32
#include <winsock2.h>
#include <windows.h>
std::wstring utf8_to_utf16(const std::string& src)
{
    std::wstring res;
    wchar_t out[65536];
    if(MultiByteToWideChar(CP_UTF8, 0, src.c_str(), -1, out, 65536))
        res = out;
    return res;
}

std::string utf16_to_utf8(const std::wstring& src)
{
    std::string res;
    char out[65536];
    if(WideCharToMultiByte(CP_UTF8, 0, src.c_str(), -1, out, 65536, NULL, NULL))
        res = out;
    return res;
}

std::wstring latin1_to_utf16(const std::string& src)
{
    return utf8_to_utf16(latin1_to_utf8(src));
}

std::string utf16_to_latin1(const std::wstring& src)
{
    return utf8_to_latin1(utf16_to_utf8(src));
}
#endif

void tolower(std::string& str)
{
    std::transform(str.begin(), str.end(), str.begin(), lochar);
}

void toupper(std::string& str)
{
    std::transform(str.begin(), str.end(), str.begin(), upchar);
}

void trim(std::string& str)
{
    boost::trim(str);
}

char upchar(char c)
{
    if((c >= 97 && c <= 122) || (uchar)c >= 224)
        c -= 32;
    return c;
}

char lochar(char c)
{
    if((c >= 65 && c <= 90) || ((uchar)c >= 192 && (uchar)c <= 223))
        c += 32;
    return c;
}

void ucwords(std::string& str)
{
    uint32 strLen = str.length();
    if(strLen == 0)
        return;

    str[0] = upchar(str[0]);
    for(uint32 i = 1; i < strLen; ++i) {
        if(str[i - 1] == ' ')
            str[i] = upchar(str[i]);
    }
}

bool ends_with(const std::string& str, const std::string& test)
{
    return boost::ends_with(str, test);
}

bool starts_with(const std::string& str, const std::string& test)
{
    return boost::starts_with(str, test);
}

void replace_all(std::string& str, const std::string& search, const std::string& replacement)
{
    return boost::replace_all(str, search, replacement);
}

std::vector<std::string> split(const std::string& str, const std::string& separators)
{
    std::vector<std::string> splitted;
    boost::split(splitted, str, boost::is_any_of(std::string(separators)));
    return splitted;
}

}
