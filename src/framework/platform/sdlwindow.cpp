#if defined(__EMSCRIPTEN__)

#include <framework/core/eventdispatcher.h>
#include <framework/core/clock.h>
#include <framework/graphics/image.h>
#include <framework/stdext/string.h>
#include "sdlwindow.h"

#include <SDL2/SDL.h>
#include <emscripten.h>
#include <emscripten/html5.h>
#include <cstdio>

static SDL_Window* s_sdlWindow = nullptr;
static SDL_GLContext s_glContext = nullptr;

static Fw::Key mapSDLKey(const SDL_Keysym& k) {
    // SDL_Keycode (k.sym) is largely Unicode-aligned for printable ASCII,
    // and SDLK_<name> for special keys. Map the ones the framework cares about.
    int s = k.sym;
    if (s >= SDLK_a && s <= SDLK_z)             return (Fw::Key)(Fw::KeyA + (s - SDLK_a));
    if (s >= SDLK_0 && s <= SDLK_9)             return (Fw::Key)(Fw::Key0 + (s - SDLK_0));
    if (s >= SDLK_F1 && s <= SDLK_F12) {
        // Fw skips F6 in the enum -> KeyF1..KeyF5 are 128..132, F6=134
        int idx = s - SDLK_F1;
        if (idx <= 4)  return (Fw::Key)(Fw::KeyF1 + idx);
        return (Fw::Key)(Fw::KeyF1 + idx + 1);
    }
    if (s >= SDLK_KP_0 && s <= SDLK_KP_9)       return (Fw::Key)(Fw::KeyNumpad0 + (s - SDLK_KP_0));
    switch (s) {
        case SDLK_BACKSPACE: return Fw::KeyBackspace;
        case SDLK_TAB:       return Fw::KeyTab;
        case SDLK_RETURN:    return Fw::KeyEnter;
        case SDLK_KP_ENTER:  return Fw::KeyEnter;
        case SDLK_ESCAPE:    return Fw::KeyEscape;
        case SDLK_SPACE:     return Fw::KeySpace;
        case SDLK_EXCLAIM:   return Fw::KeyExclamation;
        case SDLK_QUOTEDBL:  return Fw::KeyQuote;
        case SDLK_HASH:      return Fw::KeyNumberSign;
        case SDLK_DOLLAR:    return Fw::KeyDollar;
        case SDLK_PERCENT:   return Fw::KeyPercent;
        case SDLK_AMPERSAND: return Fw::KeyAmpersand;
        case SDLK_QUOTE:     return Fw::KeyApostrophe;
        case SDLK_LEFTPAREN: return Fw::KeyLeftParen;
        case SDLK_RIGHTPAREN:return Fw::KeyRightParen;
        case SDLK_ASTERISK:  return Fw::KeyAsterisk;
        case SDLK_PLUS:      return Fw::KeyPlus;
        case SDLK_COMMA:     return Fw::KeyComma;
        case SDLK_MINUS:     return Fw::KeyMinus;
        case SDLK_PERIOD:    return Fw::KeyPeriod;
        case SDLK_SLASH:     return Fw::KeySlash;
        case SDLK_COLON:     return Fw::KeyColon;
        case SDLK_SEMICOLON: return Fw::KeySemicolon;
        case SDLK_LESS:      return Fw::KeyLess;
        case SDLK_EQUALS:    return Fw::KeyEqual;
        case SDLK_GREATER:   return Fw::KeyGreater;
        case SDLK_QUESTION:  return Fw::KeyQuestion;
        case SDLK_AT:        return Fw::KeyAtSign;
        case SDLK_LEFTBRACKET:  return Fw::KeyLeftBracket;
        case SDLK_BACKSLASH:    return Fw::KeyBackslash;
        case SDLK_RIGHTBRACKET: return Fw::KeyRightBracket;
        case SDLK_CARET:        return Fw::KeyCaret;
        case SDLK_UNDERSCORE:   return Fw::KeyUnderscore;
        case SDLK_BACKQUOTE:    return Fw::KeyGrave;
        case SDLK_INSERT:    return Fw::KeyInsert;
        case SDLK_DELETE:    return Fw::KeyDelete;
        case SDLK_PAUSE:     return Fw::KeyPause;
        case SDLK_PRINTSCREEN: return Fw::KeyPrintScreen;
        case SDLK_HOME:      return Fw::KeyHome;
        case SDLK_END:       return Fw::KeyEnd;
        case SDLK_PAGEUP:    return Fw::KeyPageUp;
        case SDLK_PAGEDOWN:  return Fw::KeyPageDown;
        case SDLK_UP:        return Fw::KeyUp;
        case SDLK_DOWN:      return Fw::KeyDown;
        case SDLK_LEFT:      return Fw::KeyLeft;
        case SDLK_RIGHT:     return Fw::KeyRight;
        case SDLK_NUMLOCKCLEAR: return Fw::KeyNumLock;
        case SDLK_SCROLLLOCK:   return Fw::KeyScrollLock;
        case SDLK_CAPSLOCK:     return Fw::KeyCapsLock;
        case SDLK_LCTRL: case SDLK_RCTRL:   return Fw::KeyCtrl;
        case SDLK_LSHIFT: case SDLK_RSHIFT: return Fw::KeyShift;
        case SDLK_LALT: case SDLK_RALT:     return Fw::KeyAlt;
        case SDLK_LGUI: case SDLK_RGUI:     return Fw::KeyMeta;
        case SDLK_MENU:      return Fw::KeyMenu;
        default:             return Fw::KeyUnknown;
    }
}

SDLWindow::SDLWindow()
{
    m_minimumSize = Size(640, 360);
    m_size = Size(800, 600);
    m_eglDisplay = EGL_NO_DISPLAY;
    m_eglContext = EGL_NO_CONTEXT;
    m_eglSurface = EGL_NO_SURFACE;
}

SDLWindow::~SDLWindow()
{
    internalDestroyGL();
}

void SDLWindow::internalInitGL() {}
void SDLWindow::internalDestroyGL() {}
void SDLWindow::internalCheckGL() {}
void SDLWindow::internalChooseGL() {}
void SDLWindow::internalCreateGLContext() {}
void SDLWindow::internalDestroyGLContext() {}
void SDLWindow::internalConnectGLContext() {}

static EM_BOOL on_canvas_resize(int /*eventType*/, const EmscriptenUiEvent* /*e*/, void* userData) {
    SDLWindow* self = static_cast<SDLWindow*>(userData);
    self->updateSize();
    return EM_FALSE;
}

void SDLWindow::init()
{
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "[wasm] SDL_Init failed: %s\n", SDL_GetError());
        return;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);  // WebGL2 = ES3
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    // Use the existing <canvas id="canvas"> from the HTML shell.
    int canvasW = EM_ASM_INT({ return document.getElementById('canvas').width; });
    int canvasH = EM_ASM_INT({ return document.getElementById('canvas').height; });
    if (canvasW <= 0) canvasW = 800;
    if (canvasH <= 0) canvasH = 600;
    m_size = Size(canvasW, canvasH);

    s_sdlWindow = SDL_CreateWindow(
        "OTClientV8",
        SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
        canvasW, canvasH,
        SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN
    );
    if (!s_sdlWindow) {
        fprintf(stderr, "[wasm] SDL_CreateWindow failed: %s\n", SDL_GetError());
        return;
    }

    s_glContext = SDL_GL_CreateContext(s_sdlWindow);
    if (!s_glContext) {
        fprintf(stderr, "[wasm] SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        return;
    }

    SDL_GL_MakeCurrent(s_sdlWindow, s_glContext);
    SDL_StartTextInput(); // required for SDL_TEXTINPUT events (UITextEdit)
    SDL_EventState(SDL_TEXTINPUT, SDL_ENABLE);

    emscripten_set_resize_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, this, EM_TRUE, on_canvas_resize);
    fprintf(stderr, "[wasm] SDL window/GL context ready (%dx%d)\n", canvasW, canvasH);
}

void SDLWindow::terminate()
{
    if (s_glContext) { SDL_GL_DeleteContext(s_glContext); s_glContext = nullptr; }
    if (s_sdlWindow) { SDL_DestroyWindow(s_sdlWindow); s_sdlWindow = nullptr; }
    SDL_Quit();
}

// ---- Ponte de clipboard com o navegador ------------------------------------
//
// POR QUE existe: o backend de video do Emscripten do SDL2 NAO implementa
// clipboard -- nao ha SDL_emscriptenclipboard.c em src/video/emscripten/, entao
// device->SetClipboardText/GetClipboardText ficam NULL e SDL_clipboard.c cai no
// ramo generico, que so faz SDL_strdup para _this->clipboard_text. Isso e um
// buffer dentro do proprio modulo WASM: copiar/colar DENTRO do client funciona,
// mas o que o usuario copia fora nunca chega e o que o client copia nunca sai.
//
// O texto NAO e entregue ao UIManager aqui dentro. wasmClipboardPaste e chamado
// de dentro de um callback do navegador; emitir o input event daqui reentraria
// em Lua fora do loop principal e, com ASYNCIFY ligado, ceder a partir dessa
// pilha corrompe o estado. Entao so marcamos, e o poll() consome no lugar certo.
static std::string s_pastePendingText;
static bool s_pastePending = false;

extern "C" EMSCRIPTEN_KEEPALIVE
void wasmClipboardPaste(const char* utf8)
{
    // O navegador entrega UTF-8; o client e cp1252 de um byte por caractere
    // (fonte, UITextEdit e OutputMessage::addString sao todos byte-indexados).
    s_pastePendingText = stdext::utf8_to_cp1252(utf8 ? utf8 : "");
    s_pastePending = true;
}

void SDLWindow::poll()
{
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        switch (ev.type) {
        case SDL_QUIT:
            if (m_onClose) m_onClose();
            break;
        case SDL_WINDOWEVENT:
            if (ev.window.event == SDL_WINDOWEVENT_RESIZED ||
                ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                updateSize();
            }
            break;
        case SDL_MOUSEMOTION:
            m_inputEvent.reset(Fw::MouseMoveInputEvent);
            m_inputEvent.mousePos = Point(ev.motion.x, ev.motion.y);
            m_inputEvent.mouseMoved = Point(ev.motion.xrel, ev.motion.yrel);
            if (m_onInputEvent) m_onInputEvent(m_inputEvent);
            break;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP: {
            m_inputEvent.reset(ev.type == SDL_MOUSEBUTTONDOWN ? Fw::MousePressInputEvent : Fw::MouseReleaseInputEvent);
            m_inputEvent.mousePos = Point(ev.button.x, ev.button.y);
            switch (ev.button.button) {
                case SDL_BUTTON_LEFT:   m_inputEvent.mouseButton = Fw::MouseLeftButton; break;
                case SDL_BUTTON_RIGHT:  m_inputEvent.mouseButton = Fw::MouseRightButton; break;
                case SDL_BUTTON_MIDDLE: m_inputEvent.mouseButton = Fw::MouseMidButton; break;
                default: m_inputEvent.mouseButton = Fw::MouseNoButton; break;
            }
            if (ev.type == SDL_MOUSEBUTTONDOWN) m_mouseButtonStates[m_inputEvent.mouseButton] = true;
            else m_mouseButtonStates[m_inputEvent.mouseButton] = false;
            if (m_onInputEvent) m_onInputEvent(m_inputEvent);
            break;
        }
        case SDL_MOUSEWHEEL:
            m_inputEvent.reset(Fw::MouseWheelInputEvent);
            m_inputEvent.wheelDirection = ev.wheel.y > 0 ? Fw::MouseWheelUp : Fw::MouseWheelDown;
            if (m_onInputEvent) m_onInputEvent(m_inputEvent);
            break;
        case SDL_KEYDOWN:
        case SDL_KEYUP: {
            const bool down = (ev.type == SDL_KEYDOWN);
            const Fw::Key kc = mapSDLKey(ev.key.keysym);
            int mods = 0;
            if (ev.key.keysym.mod & KMOD_CTRL)  mods |= Fw::KeyboardCtrlModifier;
            if (ev.key.keysym.mod & KMOD_SHIFT) mods |= Fw::KeyboardShiftModifier;
            if (ev.key.keysym.mod & KMOD_ALT)   mods |= Fw::KeyboardAltModifier;

            m_inputEvent.reset(down ? Fw::KeyDownInputEvent : Fw::KeyUpInputEvent);
            m_inputEvent.keyboardModifiers = mods;
            m_inputEvent.keyCode = kc;
            if (m_onInputEvent) m_onInputEvent(m_inputEvent);

            // Auto-repeat "press" so UITextEdit gets backspace/delete/arrow
            // behaviour matching the native window backends.
            if (down && kc != Fw::KeyUnknown) {
                m_inputEvent.reset(Fw::KeyPressInputEvent);
                m_inputEvent.keyboardModifiers = mods;
                m_inputEvent.keyCode = kc;
                if (m_onInputEvent) m_onInputEvent(m_inputEvent);
            }
            break;
        }
        case SDL_TEXTINPUT:
            handleTextInput(ev.text.text);
            break;
        }
    }

    // O Ctrl+V real foi engolido no shell.html, na fase de CAPTURA, para o
    // handler de teclado do SDL nao rodar: ele devolve prevent_default para toda
    // tecla com Ctrl (SDL_emscriptenevents.c, `keyEvent->ctrlKey` marca
    // is_nav_key e impede o reset de prevent_default), e libhtml5.js traduz esse
    // retorno em e.preventDefault(). Cancelar o keydown cancela a ACAO PADRAO da
    // tecla -- que no Ctrl+V e justamente disparar o evento 'paste'. Sem isso
    // nenhum listener de 'paste' seria chamado e nada chegaria aqui.
    //
    // Quem reproduz a tecla para o client e este bloco, DEPOIS de o texto ja
    // estar guardado. Essa ordem e o ponto todo: entregar o texto depois da
    // tecla faria a primeira colagem vir vazia e a segunda vir atrasada.
    if (s_pastePending) {
        s_pastePending = false;
        // Deposita no buffer interno do SDL, que e o que getClipboardText() le.
        SDL_SetClipboardText(s_pastePendingText.c_str());
        const int mods = Fw::KeyboardCtrlModifier;
        m_inputEvent.reset(Fw::KeyDownInputEvent);
        m_inputEvent.keyboardModifiers = mods;
        m_inputEvent.keyCode = Fw::KeyV;
        if (m_onInputEvent) m_onInputEvent(m_inputEvent);
        // UITextEdit trata Ctrl+V em onKeyPress, nao em onKeyDown.
        m_inputEvent.reset(Fw::KeyPressInputEvent);
        m_inputEvent.keyboardModifiers = mods;
        m_inputEvent.keyCode = Fw::KeyV;
        if (m_onInputEvent) m_onInputEvent(m_inputEvent);
    }
}

void SDLWindow::swapBuffers()
{
    if (s_sdlWindow) SDL_GL_SwapWindow(s_sdlWindow);
}

void SDLWindow::setVerticalSync(bool enable)
{
    SDL_GL_SetSwapInterval(enable ? 1 : 0);
}

std::string SDLWindow::getClipboardText()
{
    char* t = SDL_GetClipboardText();
    std::string r = t ? t : "";
    if (t) SDL_free(t);
    return r;
}

void SDLWindow::setClipboardText(const std::string& text)
{
    // Continua alimentando o buffer interno do SDL: e ele que getClipboardText()
    // le, entao copiar e colar DENTRO do client segue funcionando mesmo se o
    // navegador negar a escrita la fora.
    SDL_SetClipboardText(text.c_str());

    // E leva o mesmo texto para a area de transferencia do NAVEGADOR. O client e
    // cp1252; a API do navegador quer UTF-8. Nao dava para usar latin1_to_utf8:
    // ela manda o byte 0x93 (aspa curva do cp1252) para U+0093, um controle
    // invisivel, em vez de U+201C.
    const std::string utf8 = stdext::cp1252_to_utf8(text);
    EM_ASM({
        if (window.otcClipboardWrite) window.otcClipboardWrite(UTF8ToString($0));
    }, utf8.c_str());
}

Size SDLWindow::getDisplaySize()
{
    return m_size;
}

std::string SDLWindow::getPlatformType()
{
    return "WASM";
}

void SDLWindow::show() { if (s_sdlWindow) SDL_ShowWindow(s_sdlWindow); m_visible = true; }
void SDLWindow::hide() { if (s_sdlWindow) SDL_HideWindow(s_sdlWindow); m_visible = false; }
void SDLWindow::maximize() {}
void SDLWindow::minimize() {}
void SDLWindow::move(const Point& /*pos*/) {}
void SDLWindow::resize(const Size& size)
{
    if (s_sdlWindow) SDL_SetWindowSize(s_sdlWindow, size.width(), size.height());
    m_size = size;
    if (m_onResize) m_onResize(m_size);
}

void SDLWindow::showMouse() { SDL_ShowCursor(SDL_ENABLE); }
void SDLWindow::hideMouse() { SDL_ShowCursor(SDL_DISABLE); }

// Os tres metodos de cursor eram stubs (internalLoadMouseCursor devolvia -1),
// e por isso o client logava "unable to load cursor ..." para todos e nunca
// trocava o ponteiro -- inclusive ao arrastar item, que deveria virar o cursor
// de mover. O backend SDL do Emscripten suporta cursor colorido: ele converte a
// surface para data: URL e aplica em CSS.
int SDLWindow::internalLoadMouseCursor(const ImagePtr& image, const Point& hotSpot)
{
    if (!image)
        return -1;

    // PlatformWindow::loadMouseCursor ja garantiu 32x32 e 4 canais (RGBA).
    SDL_Surface* surface = SDL_CreateRGBSurfaceFrom(
        image->getPixelData(), image->getWidth(), image->getHeight(),
        32, image->getWidth() * 4,
        0x000000ff, 0x0000ff00, 0x00ff0000, 0xff000000);
    if (!surface)
        return -1;

    SDL_Cursor* cursor = SDL_CreateColorCursor(surface, hotSpot.x, hotSpot.y);
    SDL_FreeSurface(surface);
    if (!cursor)
        return -1;

    m_sdlCursors.push_back(cursor);
    return (int)m_sdlCursors.size() - 1;
}

void SDLWindow::setMouseCursor(int cursorId)
{
    if (cursorId < 0 || cursorId >= (int)m_sdlCursors.size())
        return;
    SDL_SetCursor(m_sdlCursors[cursorId]);
}

void SDLWindow::restoreMouseCursor()
{
    SDL_SetCursor(SDL_GetDefaultCursor());
}

void SDLWindow::setTitle(const std::string& title)
{
    if (s_sdlWindow) SDL_SetWindowTitle(s_sdlWindow, title.c_str());
}

void SDLWindow::setMinimumSize(const Size& s) { m_minimumSize = s; if (s_sdlWindow) SDL_SetWindowMinimumSize(s_sdlWindow, s.width(), s.height()); }
void SDLWindow::setFullscreen(bool fs) { if (s_sdlWindow) SDL_SetWindowFullscreen(s_sdlWindow, fs ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0); }
void SDLWindow::setIcon(const std::string& /*iconFile*/) {}

void SDLWindow::displayFatalError(const std::string& message)
{
    fprintf(stderr, "[wasm] FATAL: %s\n", message.c_str());
    EM_ASM({ alert('Fatal error: ' + UTF8ToString($0)); }, message.c_str());
}

void SDLWindow::showTextEditor(const std::string& /*title*/, const std::string& /*description*/, const std::string& /*text*/, int /*flags*/) {}

void SDLWindow::updateSize()
{
    int w = 0, h = 0;
    if (s_sdlWindow) SDL_GetWindowSize(s_sdlWindow, &w, &h);
    if (w <= 0 || h <= 0) {
        w = EM_ASM_INT({ return window.innerWidth; });
        h = EM_ASM_INT({ return window.innerHeight; });
    }
    if (w <= 0) w = m_size.width();
    if (h <= 0) h = m_size.height();
    if (w == m_size.width() && h == m_size.height()) return;
    m_size = Size(w, h);
    if (m_onResize) m_onResize(m_size);
}

void SDLWindow::handleTextInput(std::string text)
{
    // O SDL entrega SDL_TEXTINPUT sempre em UTF-8 -- no backend Emscripten ele
    // pega o charCode do evento 'keypress' do navegador e codifica com
    // Emscripten_ConvertUTF32toUTF8. Mas este client e cp1252 de UM BYTE por
    // caractere de ponta a ponta: a fonte indexa glifo por (uchar)text[i] sobre
    // um atlas ..._cp1252.png de 224 celulas (bytes 32..255), o UITextEdit conta
    // cursor, backspace e maxLength em BYTES, e OutputMessage::addString faz
    // memcpy cru para o socket. Entregar UTF-8 aqui fazia o "C cedilha"
    // (U+00C7 = C3 87) virar dois glifos, duas casas de cursor e dois bytes
    // errados no chat. Converter na ENTRADA resolve tudo, porque dali para a
    // frente nada mais reinterpreta bytes.
    //
    // Win32 e X11 nao passam por aqui e ja entregam 1 byte (WM_CHAR de janela
    // ANSI / XmbLookupString com XIC), por isso o defeito so existia no WASM --
    // e este arquivo inteiro esta dentro de #if defined(__EMSCRIPTEN__).
    const std::string cp1252 = stdext::utf8_to_cp1252(text);

    // Se nada sobrou, o usuario digitou algo que nao existe no jogo (emoji, CJK).
    // Nao emitir o evento e melhor que emitir string vazia: o UITextEdit nao
    // marca dirty a toa e a tecla simplesmente nao faz nada, que e o feedback
    // honesto.
    if (cp1252.empty())
        return;

    m_inputEvent.reset(Fw::KeyTextInputEvent);
    m_inputEvent.keyText = cp1252;
    if (m_onInputEvent) m_onInputEvent(m_inputEvent);
}

void SDLWindow::openUrl(std::string url)
{
    EM_ASM({ window.open(UTF8ToString($0), '_blank'); }, url.c_str());
}

#endif
