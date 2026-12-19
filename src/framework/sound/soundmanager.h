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

#ifdef FW_SOUND

#ifndef SOUNDMANAGER_H
#define SOUNDMANAGER_H

#include "declarations.h"
#include "soundchannel.h"

//@bindsingleton g_sounds
class SoundManager
{
    enum {
        // O valor comparado com este teto e o tamanho DECODIFICADO (PCM), nao
        // o do arquivo: alarm.ogg tem 118 KB em disco e ~1 MB em PCM (6 s,
        // 44.1 kHz, 16 bits), entao com 100 KB praticamente todo som de alarme
        // e recusado por preload() -- em silencio, porque ele so retorna -- e
        // acaba tocando pelo caminho de STREAMING.
        //
        // Eu subi isto para 4 MB em 06/08 justamente para forcar o caminho
        // bufferizado (que nao depende do loop principal e por isso sobreviveria
        // a aba em segundo plano). REVERTIDO: com o buffer completo o alarme
        // parou de tocar ate em primeiro plano neste build WASM. Ver a nota em
        // modules/game_bot/functions/sound.lua antes de tentar de novo.
        MAX_CACHE_SIZE = 100000,
        POLL_DELAY = 100
    };
public:
    void init();
    void terminate();
    void poll();

    void setAudioEnabled(bool enable);
    bool isAudioEnabled() { return m_device && m_context && m_audioEnabled ; }
    void enableAudio() { setAudioEnabled(true); }
    void disableAudio() { setAudioEnabled(true); }
    void stopAll();

    void preload(std::string filename);

    // Toca pelo Web Audio do NAVEGADOR, fora do OpenAL e fora do loop do jogo.
    //
    // Existe por um motivo especifico: com a aba em segundo plano o navegador
    // estrangula o loop principal, e o som do OpenAL neste build depende dele
    // (StreamSoundSource precisa de poll() reabastecendo a fila). O resultado
    // era alarme que so tocava com a janela na frente. Entregando o audio ja
    // decodificado ao Web Audio, quem toca e a thread de audio do navegador,
    // que nao e estrangulada.
    //
    // Devolve true SO quando o navegador realmente assumiu a reproducao. Na
    // primeira chamada de cada arquivo ele ainda esta decodificando e devolve
    // false de proposito, para o chamador tocar pelo OpenAL e nao haver silencio
    // nem atraso; da segunda em diante o buffer ja esta pronto. Se a decodagem
    // falhar, devolve false para sempre e o OpenAL segue cuidando -- ou seja,
    // este caminho so pode melhorar, nunca calar o som.
    bool playBrowser(std::string filename);

    SoundSourcePtr play(std::string filename, float fadetime = 0, float gain = 0);
    SoundChannelPtr getChannel(int channel);

    std::string resolveSoundFile(std::string file);
    void ensureContext();

private:
    SoundSourcePtr createSoundSource(const std::string& filename);

    ALCdevice *m_device;
    ALCcontext *m_context;

    std::map<StreamSoundSourcePtr, std::shared_future<SoundFilePtr>> m_streamFiles;
    std::unordered_map<std::string, SoundBufferPtr> m_buffers;
    std::vector<SoundSourcePtr> m_sources;
    stdext::boolean<true> m_audioEnabled;
    std::unordered_map<int, SoundChannelPtr> m_channels;
};

extern SoundManager g_sounds;

#endif

#endif