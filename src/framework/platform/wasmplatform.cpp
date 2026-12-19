#if defined(__EMSCRIPTEN__)

#include "platform.h"
#include <emscripten.h>
#include <emscripten/threading.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <fstream>
#include <cstring>
#include <algorithm>
#include <random>
#include <chrono>
#include <framework/luaengine/luainterface.h>

void Platform::processArgs(std::vector<std::string>& args) {}

bool Platform::spawnProcess(std::string, const std::vector<std::string>&) { return false; }

int Platform::getProcessId() { return (int)getpid(); }

bool Platform::isProcessRunning(const std::string&) { return false; }

bool Platform::killProcess(const std::string&) { return false; }

std::string Platform::getTempPath() { return "/tmp/"; }

std::string Platform::getCurrentDir() {
    char buf[1024];
    if (getcwd(buf, sizeof(buf))) return std::string(buf) + "/";
    return "/";
}

bool Platform::copyFile(std::string from, std::string to) {
    std::ifstream src(from, std::ios::binary);
    std::ofstream dst(to, std::ios::binary);
    if (!src || !dst) return false;
    dst << src.rdbuf();
    return true;
}

bool Platform::fileExists(std::string file) {
    struct stat st{};
    return stat(file.c_str(), &st) == 0;
}

bool Platform::removeFile(std::string file) { return ::remove(file.c_str()) == 0; }

ticks_t Platform::getFileModificationTime(std::string file) {
    struct stat st{};
    if (stat(file.c_str(), &st) != 0) return 0;
    return (ticks_t)st.st_mtime;
}

// O segundo parametro ("now" no resto do engine) e reaproveitado aqui como
// "abrir em JANELA em vez de aba". Ninguem no codigo passa esse argumento, e no
// WASM ele era ignorado, entao nenhum chamador existente muda de comportamento.
//
// Serve para a validacao do RubinOT (reCAPTCHA): a janela deixa o jogo visivel
// atras, em vez de trocar de aba. Embutir num iframe NAO da -- a pagina manda
// "X-Frame-Options: DENY", que e protecao anti-clickjacking dela.
bool Platform::openUrl(std::string url, bool asWindow) {
    if (asWindow) {
        // Sem virgula em nivel superior: EM_ASM e macro, e o pre-processador
        // trataria cada virgula solta como separador de argumento. Dentro de
        // parenteses ou de string com aspas duplas elas ficam protegidas.
        // Devolve se a janela REALMENTE abriu: quem chama usa isso para so
        // mostrar dialogo quando o navegador bloquear o popup.
        int opened = EM_ASM_INT({
            var u = UTF8ToString($0);
            var w = 520;
            var h = 700;
            var x = window.screenX + Math.max(0, (window.outerWidth - w) / 2);
            var y = window.screenY + Math.max(0, (window.outerHeight - h) / 2);
            var feat = "popup=yes,resizable=yes,scrollbars=yes"
                     + ",width=" + w + ",height=" + h + ",left=" + x + ",top=" + y;
            var win = null;
            try { win = window.open(u, "rubinot_validation", feat); } catch (e) {}
            if (!win) { return 0; }
            try { win.focus(); } catch (e) {}
            return 1;
        }, url.c_str());
        return opened != 0;
    }
    EM_ASM({ window.open(UTF8ToString($0), '_blank'); }, url.c_str());
    return true;
}

bool Platform::openDir(std::string, bool) { return false; }

// Dispara o download do navegador. Os bytes NAO passam por UTF8ToString: o
// archive e binario e UTF8ToString corromperia qualquer sequencia invalida.
// Vao como ponteiro + tamanho e sao copiados de HEAPU8 para um Blob.
//
// Cuidado com EM_ASM: e macro, entao virgula em nivel superior dentro do bloco
// { } vira separador de argumento e quebra o pre-processador. Todas as virgulas
// abaixo ficam dentro de parenteses, colchetes ou aspas.
bool Platform::browserDownload(std::string fileName, std::string data) {
    if (data.empty()) return false;
    return EM_ASM_INT({
        var name = UTF8ToString($0);
        var ptr = $1;
        var len = $2;
        try {
            var bytes = new Uint8Array(HEAPU8.subarray(ptr, ptr + len));
            var blob = new Blob([bytes], { type: "application/octet-stream" });
            var url = URL.createObjectURL(blob);
            var a = document.createElement("a");
            a.href = url;
            a.download = name;
            a.style.display = "none";
            document.body.appendChild(a);
            a.click();
            setTimeout(function() {
                document.body.removeChild(a);
                URL.revokeObjectURL(url);
            }, 5000);
            return 1;
        } catch (e) {
            console.error("[browserDownload] " + e);
            return 0;
        }
    }, fileName.c_str(), data.data(), (int)data.size()) != 0;
}

// Abre o seletor de arquivo do navegador. Os bytes ficam guardados no lado JS
// (Module.__pickBytes) e sao buscados depois por browserTakePickedFile. Evita de
// proposito escrever no FS: o mount /home/web_user/.local/share/otclientv8 e
// IDBFS com autoPersist, entao qualquer arquivo temporario largado la iria parar
// no IndexedDB para sempre.
bool Platform::browserPickFile(std::string accept) {
    return EM_ASM_INT({
        var acc = UTF8ToString($0);
        try {
            Module.__pickState = 1;
            Module.__pickBytes = null;
            var input = document.createElement("input");
            input.type = "file";
            if (acc.length > 0) { input.accept = acc; }
            input.style.display = "none";
            document.body.appendChild(input);
            input.onchange = function() {
                var f = input.files && input.files[0];
                if (!f) {
                    Module.__pickState = 3;
                    document.body.removeChild(input);
                    return;
                }
                var reader = new FileReader();
                reader.onload = function() {
                    Module.__pickBytes = new Uint8Array(reader.result);
                    Module.__pickState = 2;
                    document.body.removeChild(input);
                };
                reader.onerror = function() {
                    Module.__pickState = 3;
                    document.body.removeChild(input);
                };
                reader.readAsArrayBuffer(f);
            };
            // Cancelar o dialogo nao dispara evento em todo navegador; quem
            // desiste e o polling do lado Lua, por timeout.
            input.click();
            return 1;
        } catch (e) {
            Module.__pickState = 3;
            console.error("[browserPickFile] " + e);
            return 0;
        }
    }, accept.c_str()) != 0;
}

int Platform::browserPickFileState() {
    return EM_ASM_INT({ return Module.__pickState | 0; });
}

std::string Platform::browserTakePickedFile() {
    int len = EM_ASM_INT({
        if (Module.__pickState !== 2 || !Module.__pickBytes) { return -1; }
        return Module.__pickBytes.length | 0;
    });
    if (len < 0) return std::string();
    std::string out((size_t)len, '\0');
    if (len > 0) {
        EM_ASM({ HEAPU8.set(Module.__pickBytes, $0); }, &out[0]);
    }
    EM_ASM({
        Module.__pickBytes = null;
        Module.__pickState = 0;
    });
    return out;
}

// ---------------------------------------------------------------------------
// [IDENT-ALEATORIA] (09/09/2026) Identidade de maquina sorteada a cada
// carregamento da pagina, com cara de PC Windows.
//
// LEIA ANTES DE ESPERAR EFEITO NO SERVIDOR DO JOGO: nao tem. O unico lugar que
// empacota estes campos para a rede e o bloco GameSendIdentifiers em
// protocolgamesend.cpp, e no RubinOT ele e inalcancavel duas vezes -- a feature
// nunca e ligada, e sendLoginPacket desvia para sendRubinotLoginPacket e retorna
// antes de chegar la. Quem consome estes valores e log, telemetria
// (client_stats / client_feedback) e g_platform.* no Lua.
//
// A chave que cifra as senhas salvas NAO passa por aqui: crypt.cpp usa uma
// identidade fixa propria exatamente para nao mudar a cada F5. Ver [CRIPTO-FIXA].
namespace {

uint32_t sorteia32()
{
    // crypto.getRandomValues quando existe; Math.random e o plano B.
    return (uint32_t)EM_ASM_DOUBLE({
        try {
            var a = new Uint32Array(1);
            (self.crypto || self.msCrypto).getRandomValues(a);
            return a[0] >>> 0;
        } catch (e) {
            return (Math.random() * 4294967296) >>> 0;
        }
    });
}

uint32_t sorteiaAte(uint32_t n) { return n ? (sorteia32() % n) : 0; }

std::string hex2(uint32_t b) {
    static const char* d = "0123456789abcdef";
    std::string o(2, '0');
    o[0] = d[(b >> 4) & 0xF];
    o[1] = d[b & 0xF];
    return o;
}

struct Identidade {
    std::string cpu, os, usuario;
    double memoriaBytes;
    std::vector<std::string> macs;
};

const Identidade& identidade()
{
    // Sorteada UMA vez por processo. Em modo browser um processo e exatamente
    // um carregamento da pagina, entao isto e "a cada F5" -- e ao mesmo tempo
    // estavel durante a sessao, que e o que os chamadores esperam (o Lua guarda
    // estes valores em settings logo no arranque).
    static Identidade id;
    static bool pronta = false;
    if (pronta)
        return id;

    static const char* CPUS[] = {
        "Intel(R) Core(TM) i3-12100F CPU @ 3.30GHz",
        "Intel(R) Core(TM) i5-10400F CPU @ 2.90GHz",
        "Intel(R) Core(TM) i5-12400F CPU @ 2.50GHz",
        "Intel(R) Core(TM) i7-9700K CPU @ 3.60GHz",
        "Intel(R) Core(TM) i7-11700 CPU @ 2.50GHz",
        "AMD Ryzen 5 3600 6-Core Processor",
        "AMD Ryzen 5 5600G with Radeon Graphics",
        "AMD Ryzen 7 3700X 8-Core Processor",
        "AMD Ryzen 7 5800X 8-Core Processor",
        "AMD Ryzen 9 5900X 12-Core Processor",
    };
    static const char* SOS[] = {
        "Microsoft Windows 10 Home 64-bit",
        "Microsoft Windows 10 Pro 64-bit",
        "Microsoft Windows 11 Home 64-bit",
        "Microsoft Windows 11 Pro 64-bit",
    };
    static const char* USUARIOS[] = {
        "User", "Admin", "PC", "Home", "Note", "Gamer", "Master", "Cliente",
    };
    // Memoria: valores redondos que uma maquina real reporta.
    static const uint32_t MEM_GB[] = { 4, 8, 8, 16, 16, 32 };
    // OUIs de fabricante de placa de rede de verdade; o rabo e sorteado.
    static const char* OUIS[] = {
        "00e04c",   // Realtek
        "8c1645",   // Intel
        "d8bbc1",   // Micro-Star (MSI)
        "1c1b0d",   // Giga-Byte
        "047c16",   // ASUSTek
        "e0d55e",   // Giga-Byte
    };

    const size_t nCpu = sizeof(CPUS) / sizeof(CPUS[0]);
    const size_t nOs = sizeof(SOS) / sizeof(SOS[0]);
    const size_t nUsr = sizeof(USUARIOS) / sizeof(USUARIOS[0]);
    const size_t nMem = sizeof(MEM_GB) / sizeof(MEM_GB[0]);
    const size_t nOui = sizeof(OUIS) / sizeof(OUIS[0]);

    id.cpu = CPUS[sorteiaAte((uint32_t)nCpu)];
    id.os = SOS[sorteiaAte((uint32_t)nOs)];
    id.usuario = USUARIOS[sorteiaAte((uint32_t)nUsr)];
    // Metade das vezes vem com numero atras, como o Windows costuma criar.
    if (sorteiaAte(2)) {
        const int n = (int)(sorteiaAte(89) + 10);   // 10..98
        id.usuario += (char)('0' + (n / 10));
        id.usuario += (char)('0' + (n % 10));
    }
    id.memoriaBytes = (double)MEM_GB[sorteiaAte((uint32_t)nMem)] * 1024.0 * 1024.0 * 1024.0;

    // Uma ou duas placas, no MESMO formato que o win32platform produz: ele
    // imprime Address[0..7] com %02x, e como Ethernet tem 6 bytes os dois
    // ultimos saem sempre "0000". Copiar o formato importa mais que o valor.
    const int quantas = 1 + (int)sorteiaAte(2);
    for (int i = 0; i < quantas; ++i) {
        std::string mac = OUIS[sorteiaAte((uint32_t)nOui)];
        for (int b = 0; b < 3; ++b)
            mac += hex2(sorteiaAte(256));
        mac += "0000";
        id.macs.push_back(mac);
    }
    std::sort(id.macs.begin(), id.macs.end());   // win32platform tambem ordena

    pronta = true;
    return id;
}

}   // namespace

std::string Platform::getCPUName() { return identidade().cpu; }

double Platform::getTotalSystemMemory() { return identidade().memoriaBytes; }

double Platform::getMemoryUsage() { return 0.0; }

std::string Platform::getOSName() { return identidade().os; }

std::string Platform::traceback(const std::string& where, int /*level*/, int /*maxDepth*/) {
    return where;
}

std::vector<std::string> Platform::getMacAddresses() { return identidade().macs; }

std::string Platform::getUserName() { return identidade().usuario; }

static std::mt19937& acRng() {
    static std::mt19937 gen(
        (unsigned)std::chrono::steady_clock::now().time_since_epoch().count());
    return gen;
}

std::vector<std::string> Platform::getDlls() {
    static std::vector<std::string> cached;
    if (!cached.empty()) return cached;

    cached = {
        "C:\\Program Files (x86)\\RubinOT 2.0\\bin\\x64\\rubinot_dx.exe",
        "C:\\Windows\\System32\\ntdll.dll",
        "C:\\Windows\\System32\\KERNEL32.dll",
        "C:\\Windows\\System32\\KernelBase.dll",
        "C:\\Windows\\System32\\USER32.dll",
        "C:\\Windows\\System32\\GDI32.dll",
        "C:\\Windows\\System32\\ADVAPI32.dll",
        "C:\\Windows\\System32\\SHELL32.dll",
        "C:\\Windows\\System32\\SHLWAPI.dll",
        "C:\\Windows\\System32\\ole32.dll",
        "C:\\Windows\\System32\\COMDLG32.dll",
        "C:\\Windows\\System32\\CRYPT32.dll",
        "C:\\Windows\\System32\\bcrypt.dll",
        "C:\\Windows\\System32\\Secur32.dll",
        "C:\\Windows\\System32\\WS2_32.dll",
        "C:\\Windows\\System32\\WSOCK32.dll",
        "C:\\Windows\\System32\\WINHTTP.dll",
        "C:\\Windows\\System32\\WINMM.dll",
        "C:\\Windows\\System32\\d3d9.dll",
        "C:\\Windows\\System32\\d3d11.dll",
        "C:\\Windows\\System32\\d3d12.dll",
        "C:\\Windows\\System32\\dxgi.dll",
        "C:\\Windows\\System32\\d3dcompiler_47.dll",
        "C:\\Windows\\System32\\dsound.dll",
        "C:\\Windows\\System32\\dxva2.dll",
        "C:\\Windows\\System32\\dcomp.dll",
        "C:\\Windows\\System32\\mfplat.dll",
        "C:\\Windows\\System32\\dbghelp.dll",
        "C:\\Windows\\System32\\imagehlp.dll",
        "C:\\Windows\\System32\\DNSAPI.dll",
        "C:\\Windows\\System32\\IPHLPAPI.DLL",
        "C:\\Windows\\System32\\VERSION.dll",
        "C:\\Windows\\System32\\AVRT.dll",
        "C:\\Windows\\System32\\ucrtbase.dll",
        "C:\\Windows\\System32\\msvcp140.dll",
        "C:\\Windows\\System32\\vcruntime140.dll",
        "C:\\Windows\\System32\\vcruntime140_1.dll",
        "C:\\Windows\\System32\\msvcrt.dll",
        "C:\\Windows\\System32\\combase.dll",
        "C:\\Windows\\System32\\oleaut32.dll",
        "C:\\Windows\\System32\\Rpcrt4.dll",
        "C:\\Windows\\System32\\imm32.dll",
        "C:\\Windows\\System32\\win32u.dll",
        "C:\\Windows\\System32\\gdi32full.dll",
        "C:\\Windows\\System32\\mswsock.dll",
        "C:\\Windows\\System32\\nsi.dll",
        "C:\\Windows\\System32\\wintrust.dll",
        "C:\\Windows\\System32\\msasn1.dll",
        "C:\\Windows\\System32\\sspicli.dll",
        "C:\\Windows\\System32\\profapi.dll",
        "C:\\Windows\\System32\\cfgmgr32.dll",
        "C:\\Windows\\System32\\powrprof.dll",
        "C:\\Windows\\System32\\setupapi.dll",
        "C:\\Windows\\System32\\opengl32.dll",
        "C:\\Windows\\System32\\userenv.dll",
        "C:\\Windows\\System32\\coremessaging.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\bin\\x64\\emac-client64.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\bin\\x64\\exitlag.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\bin\\x64\\VirtualizerSDK64.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\bin\\x64\\splash.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\bin\\x64\\crashpad_wer.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\bin\\x64\\vulkan-1.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\emac-core.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\emac-core-proxy.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\bin\\exitlag-sdk\\nfapi.dll",
        "C:\\Program Files (x86)\\RubinOT 2.0\\bin\\exitlag-sdk\\lib\\x86_64\\exitlaghook.dll",
    };
    static const char* extra[] = {
        "C:\\Windows\\System32\\clbcatq.dll",
        "C:\\Windows\\System32\\cryptsp.dll",
        "C:\\Windows\\System32\\rsaenh.dll",
        "C:\\Windows\\System32\\dpapi.dll",
        "C:\\Windows\\System32\\cryptnet.dll",
        "C:\\Windows\\System32\\SHCore.dll",
        "C:\\Windows\\System32\\kernel.appcore.dll",
        "C:\\Windows\\System32\\uxtheme.dll",
        "C:\\Windows\\System32\\dwmapi.dll",
        "C:\\Windows\\System32\\TextShaping.dll",
    };
    std::uniform_int_distribution<int> coin(0, 99);
    for (auto e : extra)
        if (coin(acRng()) < 60) cached.push_back(e);

    std::uniform_int_distribution<int> gpu(0, 2);
    int vendor = gpu(acRng());
    if (vendor == 0) {
        cached.push_back("C:\\Windows\\System32\\nvcuda.dll");
        cached.push_back("C:\\Windows\\System32\\nvEncodeAPI64.dll");
    } else if (vendor == 1) {
        cached.push_back("C:\\Windows\\System32\\amfrt64.dll");
    }

    return cached;
}

std::vector<std::string> Platform::getProcesses() {
    static std::vector<std::string> cached;
    if (!cached.empty()) return cached;

    cached = {
        "[System Process]", "System", "smss.exe", "csrss.exe",
        "wininit.exe", "winlogon.exe", "services.exe", "lsass.exe",
        "dwm.exe", "explorer.exe",
        "RubinOT.exe", "rubinot_dx.exe",
        "EMACServiceInstaller.exe", "crash_handler.exe",
        "exitlagsdk.exe",
    };
    std::uniform_int_distribution<int> coin(0, 99);
    std::uniform_int_distribution<int> svcd(5, 9);
    int nSvc = svcd(acRng());
    for (int i = 0; i < nSvc; i++) cached.push_back("svchost.exe");
    static const char* optional[] = {
        "sihost.exe", "taskhostw.exe", "ctfmon.exe",
        "SearchHost.exe", "StartMenuExperienceHost.exe",
        "RuntimeBroker.exe", "TextInputHost.exe",
        "ShellExperienceHost.exe", "ApplicationFrameHost.exe",
        "SystemSettings.exe", "MsMpEng.exe",
        "SecurityHealthSystray.exe", "SecurityHealthService.exe",
        "NisSrv.exe", "fontdrvhost.exe", "WmiPrvSE.exe",
        "dllhost.exe", "conhost.exe", "audiodg.exe",
        "spoolsv.exe", "SearchIndexer.exe",
        "WidgetService.exe", "Widgets.exe",
    };
    for (auto p : optional)
        if (coin(acRng()) < 80) cached.push_back(p);
    std::uniform_int_distribution<int> edged(1, 5);
    int nEdge = edged(acRng());
    for (int i = 0; i < nEdge; i++) cached.push_back("msedge.exe");
    if (coin(acRng()) < 40) cached.push_back("RuntimeBroker.exe");
    std::shuffle(cached.begin(), cached.end(), acRng());
    return cached;
}

std::vector<std::string> Platform::getWindows() {
    static std::vector<std::string> cached;
    if (!cached.empty()) return cached;

    cached = {
        "RubinOT", "RubinOT 2.0", "Program Manager",
    };
    static const char* optional[] = {
        "Microsoft Text Input Application",
        "Settings",
        "Windows Input Experience",
        "MSCTFIME UI", "Default IME",
        "CiceroUIWndFrame",
        "Windows Shell Experience Host",
        "Microsoft Store",
        "Windows Security",
        "Task Manager",
    };
    std::uniform_int_distribution<int> coin(0, 99);
    for (auto w : optional)
        if (coin(acRng()) < 65) cached.push_back(w);
    std::shuffle(cached.begin(), cached.end(), acRng());
    return cached;
}

// Ponte JS -> Lua pro botao "Terminal" do shell.html. Existe porque o
// keybind padrao do client_terminal (Ctrl+T) e interceptado pelo NAVEGADOR
// (abre nova aba) antes de chegar no canvas -- nao ha como o client ver essa
// tecla em modo browser. Mesmo padrao de ponte que http.cpp ja usa
// (Module.ccall) na direcao contraria.
extern "C" EMSCRIPTEN_KEEPALIVE
void wasmRunLua(const char* code) {
    g_lua.runBuffer(code, "wasm-bridge");
}

#endif
