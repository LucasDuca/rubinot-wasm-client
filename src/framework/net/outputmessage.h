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

#ifndef OUTPUTMESSAGE_H
#define OUTPUTMESSAGE_H

#include "declarations.h"
#include <framework/luaengine/luaobject.h>

// @bindclass
class OutputMessage : public LuaObject
{
public:
    enum {
        BUFFER_MAXSIZE = 327680,
        MAX_STRING_LENGTH = 65536,
        MAX_HEADER_SIZE = 12
    };

    OutputMessage();

    void reset();

    void setBuffer(const std::string& buffer);
    std::string getBuffer() { return std::string((char*)m_buffer + m_headerPos, m_messageSize); }

    void addU8(uint8 value);
    void addU16(uint16 value);
    void addU32(uint32 value);
    void addU64(uint64 value);
    void addString(const std::string& buffer);
    void addRawString(const std::string& buffer);
    void addPaddingBytes(int bytes, uint8 byte = 0);

    void encryptRsa();

    uint32 getWritePos() { return m_writePos; }
    uint32 getMessageSize() { return m_messageSize; }

    void setWritePos(uint32 writePos) { m_writePos = writePos; }
    void setMessageSize(uint32 messageSize) { m_messageSize = messageSize; }

protected:
    uint8* getWriteBuffer() { return m_buffer + m_writePos; }
    uint8* getHeaderBuffer() { return m_buffer + m_headerPos; }
    uint8* getDataBuffer() { return m_buffer + MAX_HEADER_SIZE; }

    void writeChecksum();
    void writeSequence(uint32_t sequence);
    void writeMessageSize(bool bigSize);

    // RubinOT framing helpers (only used by Protocol when the rubinot
    // protocol variant is enabled).
    // wrapRubinotPayload: turns the current message body (content) into the
    // RubinOT payload [u8 padCount][content][0x33*padCount] in place. The
    // padCount byte is prepended (header space) and 0x33 bytes appended so
    // 1 + content + padCount is a multiple of 8. After this m_headerPos
    // points at the padCount byte and m_messageSize covers the whole payload.
    void wrapRubinotPayload();
    // writeRubinotHeader: prepends the 6-byte [u16 blockCount][u32 B] frame
    // header in front of the (already wrapped, possibly XTEA-encrypted) payload.
    void writeRubinotHeader(uint16 blockCount, uint32 b);

    friend class Protocol;
    friend class PacketPlayer;

private:
    bool canWrite(int bytes);
    void checkWrite(int bytes);

    uint32 m_headerPos;
    uint32 m_writePos;
    uint32 m_messageSize;
    uint8 m_buffer[BUFFER_MAXSIZE];
};

#endif
