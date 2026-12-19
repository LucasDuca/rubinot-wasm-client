# RubinOT WebClient (OTCv8 → WebAssembly)

Port experimental do **OTClient (OTCv8)** compilado para **WebAssembly (WASM)** com suporte ao wire protocol **1520** do RubinOT, proxy local `WebSocket ↔ TCP` em Node.js (sem dependências externas) e documentação técnica da pesquisa de rede/protocolo.

> **Aviso de uso e escopo:** este repositório é um projeto de estudo técnico (WebAssembly, engenharia de protocolos e compatibilidade de cliente). **Nenhuma credencial, token, proxy pago ou asset proprietário (`Tibia.dat` / `Tibia.spr`) está incluído aqui.**

---

## É possível rodar diretamente no Windows?

**Sim.** Todo o fluxo de build e execução local foi desenvolvido e testado diretamente no **Windows 10/11**:

| Modo no Windows | Como funciona | Status |
|---|---|---|
| **WebClient WASM local (recomendado)** | Compila via Emscripten (`emsdk`) → sobe `node tools/cellenium-local-proxy.js` → abre `http://localhost:8778/` no Chrome/Edge. | **Caminho principal e validado** |
| **Binário nativo Windows (`.exe`)** | Fork do `OTCv8/otcv8-dev` mantém `CMakeLists.txt` e solução Visual Studio em `vc16/` (MSVC + vcpkg). | Compatível com o upstream OTCv8; as adaptações de login HTTP/proxy multi-aba deste estudo focam no build **WASM** |

---

## Arquitetura (Resumo Rápido para Devs e IAs)

```text
Navegador (Chrome / Edge)
   │  HTTP estático (otclient.html / .js / .wasm / .data)
   │  POST /__login__/rubinot     -> https://login.rubinot.net/login        (Global/EU)
   │  POST /__login__/rubinot-br  -> https://loginex.rubinot.com.br/login-client (BR)
   │  WS   /ws/<host>/<port>
   ▼
tools/cellenium-local-proxy.js (Node 18+, zero npm install, portas 8778..8783)
   ├── Webshare DESATIVADO por padrão -> conexão TCP direta (mundos EU/Global)
   ├── [Opcional] Webshare (PROXY_ENABLE=1) -> saída via pool HTTP CONNECT
   └── [Opcional] ExitLag SDK (Windows, EXITLAG_APIKEY) -> túnel para IPs virtuais 1.2.3.x (mundos BR)
```

### Mapa de Arquivos-Chave

| Caminho | Responsabilidade |
|---|---|
| `src/client/protocolgameparse.cpp` | Parser do wire protocol 1520 (criaturas `0x4B`, envelope `0x3A`, tabela de preços `0xCD`, depot `0x2D`, cauda de login `0x86`, etc.) |
| `src/client/protocolgamesend.cpp` | Serialização de pacotes C→S |
| `src/framework/net/connection.cpp` | Ponte de socket TCP no nativo / WebSocket no WASM (`WASM_WEBSOCKET_URL`) |
| `src/framework/platform/wasmplatform.cpp` | Adaptações Emscripten/WASM (arquivos, teclado, áudio, loop) |
| `cellenium-hybrid/init.lua` | Entrypoint do overlay RubinOT (`APP_VERSION`, URLs de login, `Servers`) |
| `cellenium-hybrid/modules/` | Módulos Lua específicos do port (features, login, things) |
| `tools/cellenium-local-proxy.js` | Servidor HTTP + proxy de login + ponte `WS ↔ TCP` + página `/__status__` (**zero dependências npm**) |
| `tools/build_cellenium.sh` | Script de composição de assets + build CMake/Ninja com Emscripten |
| `tools/exitlag_multi.ps1` | Helper opcional para subir múltiplas instâncias do ExitLag SDK no Windows |
| `tools/subir_tudo.ps1` | Helper PowerShell para subir túneis + proxy local |
| `scripts/ws-tcp-proxy/ws-tcp-proxy.js` | Proxy `WS ↔ TCP` minimalista alternativo (usa apenas o pacote `ws`) |
| `docs/INSTRUCOES-CELLENIUM.md` | Notas detalhadas de operação local, Proxifier e troubleshooting |
| `docs/OPCODES-RUBINOT-EXTRAIDOS.md` | Referência dos opcodes mapeados |

---

## Pré-requisitos no Windows

1. **Node.js 18+** (para rodar o proxy local — `tools/cellenium-local-proxy.js` usa apenas módulos nativos do Node, **não precisa de `npm install`**).
2. **Git Bash** (vem com o Git for Windows; usado para rodar `tools/build_cellenium.sh`).
3. **Emscripten SDK (`emsdk`) + CMake + Ninja** (necessários apenas para compilar o WASM).
4. **Assets do cliente (`Tibia.dat` clássico + `Tibia.spr`)** da versão correspondente (`data/things/1520/`):
   - Não são versionados neste repositório.
   - **Atenção:** precisa ser o `.dat` no formato **clássico** (não o `appearances.dat` protobuf que começa com byte `0x0a`), pareado com o `.spr` da mesma versão.

---

## Passo a Passo: Compilar e Subir no Windows

### 1. Instalar o Emscripten (`emsdk`) (uma única vez)

No Git Bash ou PowerShell:

```bash
mkdir -p /c/dev && cd /c/dev
git clone https://github.com/emscripten-core/emsdk.git
cd emsdk
./emsdk install latest
./emsdk activate latest
```

### 2. Colocar os assets (`Rubinot.dat` + `Tibia.spr`)

Coloque seus arquivos em `C:\dev\rubinot-assets\` (ou defina `RUBINOT_ASSETS_DIR`):

```text
C:\dev\rubinot-assets\
├── Rubinot.dat   # formato clássico (não protobuf)
└── Tibia.spr     # (ou Rubinot.spr) da mesma versão do .dat
```

### 3. Compilar o WebClient (WASM)

No **Git Bash**, na raiz do repositório:

```bash
export EMSDK_DIR=/c/dev/emsdk
export RUBINOT_ASSETS_DIR=/c/dev/rubinot-assets
export ASSETS_DIR=/c/dev/cellenium-assets
export BUILD_DIR=/c/dev/otcv8-cellenium-build

bash tools/build_cellenium.sh
```

O build gera os 4 artefatos em `$BUILD_DIR`:
`otclient.html`, `otclient.js`, `otclient.wasm`, `otclient.data`.

> **Dica para agentes de IA / rebuild rápido:** se você alterou apenas C++ e o `ASSETS_DIR` já está pronto, basta rodar `ninja` dentro de `$BUILD_DIR` (com `emsdk_env.sh` carregado no mesmo shell). Se alterou arquivos `.lua`/`.otui`, rode `bash tools/build_cellenium.sh` para ressincronizar `$ASSETS_DIR` e regerar o `otclient.data`.

### 4. Subir o Proxy Local (Webshare desativado por padrão)

No PowerShell ou CMD:

```powershell
$env:BUILD_DIR  = "C:\dev\otcv8-cellenium-full"   # pasta com otclient.{html,js,wasm,data}
$env:ASSETS_DIR = "C:\dev\rubinot-assets"         # pasta com Rubinot.spr (se externo)
node tools\cellenium-local-proxy.js
```

O proxy sobe em `127.0.0.1` nas portas `8778`–`8783` (1 porta por aba/personagem para isolar o `IndexedDB` do navegador):

- **Cliente:** `http://localhost:8778/`
- **Painel de status/diagnóstico:** `http://localhost:8778/__status__`

Por padrão, o **Webshare vem DESATIVADO** e todas as conexões saem **diretamente pela sua rede**.

---

## Configurações Opcionais

### A) Ativar proxies de saída (Webshare)

O Webshare só é usado se você habilitar explicitamente com `PROXY_ENABLE=1` e fornecer suas credenciais + lista de proxies.

**Opção 1 — Arquivo local `tools/webshare.local.json` (ignorado pelo Git):**

```json
{
  "user": "SEU_USUARIO_WEBSHARE",
  "pass": "SUA_SENHA_WEBSHARE",
  "list": [
    "1.2.3.4:5678=EUA, Seattle",
    "5.6.7.8:9012=Reino Unido, Londres"
  ]
}
```

Depois suba com:

```powershell
$env:PROXY_ENABLE = "1"
node tools\cellenium-local-proxy.js
```

**Opção 2 — Variáveis de ambiente:**

```powershell
$env:PROXY_ENABLE  = "1"
$env:WEBSHARE_USER = "SEU_USUARIO"
$env:WEBSHARE_PASS = "SUA_SENHA"
$env:WEBSHARE_LIST = "1.2.3.4:5678=EUA; 5.6.7.8:9012=UK"
node tools\cellenium-local-proxy.js
```

### B) Mundos BR (Túnel ExitLag SDK no Windows)

Os servidores BR do RubinOT respondem em IPs virtuais (`1.2.3.x`) roteados pelo **ExitLag Enterprise SDK**. A `EXITLAG_APIKEY` padrão do RubinOT já vem pré-configurada em `tools/cellenium-local-proxy.js` e `tools/exitlag_multi.ps1` (com override opcional via variável de ambiente caso mude no futuro):

```powershell
# Opcional — só precisa definir se o SDK estiver em outro diretório ou se a chave mudar
$env:EXITLAG_SDK_DIR = "C:\Program Files (x86)\RubinOT 2.0\bin\exitlag-sdk"
# $env:EXITLAG_APIKEY = "<outra-chave>"
node tools\cellenium-local-proxy.js
```

Se o ExitLag SDK não estiver instalado, conexões para mundos Global/EU continuam funcionando normalmente.

> **Nota sobre anti-cheat (EMAC):** servidores que exigem o handshake do anti-cheat EMAC (`ec-ver:2`) encerram sessões de clientes sem a camada EMAC após a janela de carência do servidor. Este repositório contém o cliente WASM e o proxy de transporte local para estudo e desenvolvimento.

---

## Compilação Nativa no Windows (Opcional)

Como o projeto deriva do `OTCv8/otcv8-dev`, a compilação nativa segue o fluxo padrão do OTCv8:

1. Instale **Visual Studio 2022** (C++ Desktop) e **vcpkg**.
2. Instale as dependências do OTCv8 via `vcpkg` (`boost`, `zlib`, `openssl`, `glew`, `openal-soft`, `libogg`, `libvorbis`, `lua`, `physfs`).
3. Abra `vc16/otclient.sln` ou configure via CMake apontando `-DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake`.

---

## Troubleshooting Rápido

| Sintoma | Causa provável | Como resolver |
|---|---|---|
| `Your client version is too old` no login | O servidor subiu o número mínimo de build | Atualize `APP_VERSION` em `cellenium-hybrid/init.lua` e refaça o build |
| `Unable to load dat file` na tela de personagens | `Tibia.dat` está em formato protobuf (`0x0a`) | Use o `Tibia.dat` no formato clássico (assinatura `0x00004A10`) |
| Mapa em "xadrez" / sprites trocados | `.dat` e `.spr` de versões diferentes | Garanta que `Tibia.dat` e `Tibia.spr` sejam do mesmo update |
| `missing Wasm export: asyncify_start_unwind` | Cache do navegador misturou `.js` antigo com `.wasm` novo | Recarregue com `Ctrl + Shift + R` (hard reload) |
| Porta `8778` já em uso | Outra instância do proxy aberta | Passe outra porta como argumento (`node tools\cellenium-local-proxy.js 8800`) ou encerre o processo `node.exe` anterior |

---

## Guia Rápido para Agentes de IA

Se você é um agente de código trabalhando neste repositório:

1. **Nunca commite segredos:** `webshare.local.json`, `contas.local.json`, `*.local.json` e `CREDENTIALS*.md` são ignorados pelo `.gitignore`.
2. **Não hardcode IPs privados, tokens ou credenciais de proxy** em `tools/cellenium-local-proxy.js` ou `tools/exitlag_multi.ps1`.
3. **Verifique o proxy sem instalar nada:** `node --check tools/cellenium-local-proxy.js` valida a sintaxe instantaneamente.
4. **Build WASM exige Python do `emsdk` no `PATH`:** use `bash tools/build_cellenium.sh` no Git Bash em vez de chamar `ninja` sem recopiar `cellenium-hybrid/`.
5. **Webshare é opt-in:** mantenha `PROXY_ENABLED` desligado por padrão (`process.env.PROXY_ENABLE === '1'`).
