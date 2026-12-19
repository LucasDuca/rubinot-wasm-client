<#
.SYNOPSIS
    Bootstrap do rubinotclient: instala toolchain (emsdk + deps WASM) e compila
    os clientes WASM do zero numa máquina nova (Windows + PowerShell).

.DESCRIPTION
    Reproduz, de forma automatizada e idempotente, o processo feito na mão:
      1. Instala o Emscripten SDK (emsdk) em C:\dev\emsdk (ou -EmsdkRoot).
      2. Garante o Ninja (via pip).
      3. Baixa/compila as dependências WASM que NÃO vêm no repositório e que o
         CMakeLists espera a partir da máquina do autor:
           - Lua 5.1.5  -> C:\dev\wasm-deps\lua-5.1
           - wrappers C++ (extern "C") das 29 unidades -> lua-5.1-cpp
           - PhysFS 3.3.0 estático p/ WASM -> physfs-build\libphysfs.a
      4. Builda o alvo Netunia (-DWASM_ASSETS_DIR=netunia-hybrid).
      5. Builda o alvo RubinOT/Cellenium (assets compostos repo root + overlay
         cellenium-hybrid).
    As lições da sessão original estão embutidas aqui:
       - CMAKE_POLICY_VERSION_MINIMUM=3.5 contorna o CMake 4.x com o
         cmake_minimum_required 2.6 do projeto.
       - OTC_WS_URL vai via add_compile_definitions (bug de quoting do
         Windows) -- este código já está comitado no CMakeLists do repo.
       - Wrappers Lua em C++ com o name-mangling: encapar .c em extern "C" é o
         que faz o linker achar as lua_* (nunca compilar os .c puros como C++).

.PARAMETER EmsdkRoot
    Onde clonar/instalar o Emscripten SDK. Default C:\dev\emsdk.

.PARAMETER DepsRoot
    Onde baixar Lua/PhysFS e os wrappers. Default C:\dev\wasm-deps.
    ATENÇÃO: o CMakeLists do repo tem defaults hardcoded em C:/dev/wasm-deps;
    o script passa -DWASM_*DIR/LIB explícitos, então pode trocar a pasta,
    desde que informe aqui.

.PARAMETER BuildRoot
    Pai dos diretórios de build gerados (otcv8-netunia-build e
    otcv8-cellenium-build). Default C:\dev.

.PARAMETER RepoRoot
    Raiz do repositório. Default: pasta deste script (setup_build.ps1).

.PARAMETER Target
    O que buildar: "netunia", "cellenium" ou "all". Default all.

.PARAMETER SkipEmsdk
    Não instalar/ativar o emsdk (assume que já está pronto e no PATH).

.PARAMETER SkipDeps
    Não provisionar as dependências WASM (assume que já existem em -DepsRoot).

.PARAMETER SkipBuild
    Para após o provisionamento de toolchain/deps, sem compilar.

.PARAMETER Force
    Ignora os checks de "já existe" e regenera tudo (deps inclusas) do zero.

.EXAMPLE
    .\setup_build.ps1 -Target all
    .\setup_build.ps1 -Target netunia
#>
[CmdletBinding()]
param(
    [string]$EmsdkRoot = "C:\dev\emsdk",
    [string]$DepsRoot  = "C:\dev\wasm-deps",
    [string]$BuildRoot = "C:\dev",
    [string]$RepoRoot  = "",
    [ValidateSet("netunia", "cellenium", "all")]
    [string]$Target    = "all",
    [switch]$SkipEmsdk,
    [switch]$SkipDeps,
    [switch]$SkipBuild,
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$ProgressPreference    = 'SilentlyContinue'

if ([string]::IsNullOrWhiteSpace($RepoRoot)) { $RepoRoot = $PSScriptRoot }
$RepoRoot = [System.IO.Path]::GetFullPath($RepoRoot)

function Write-Header([string]$title) {
    Write-Host ""
    Write-Host ("=" * 72) -ForegroundColor Cyan
    Write-Host "  $title" -ForegroundColor Cyan
    Write-Host ("=" * 72) -ForegroundColor Cyan
}

function Test-Command([string]$name) {
    return [bool](Get-Command $name -ErrorAction SilentlyContinue)
}

# --- pre-requisitos de base --------------------------------------------------
function Test-Prereqs {
    Write-Header "Verificando pré-requisitos (git / cmake / python / pip)"
    foreach ($tool in @('git', 'cmake', 'python')) {
        if (-not (Test-Command $tool)) {
            throw "Faltando tool: $tool. Instale e tente de novo."
        }
    }
    python -m pip --version 2>$null | Out-Null
    if (-not $?) { throw "pip não disponível (python -m pip)." }
    Write-Host "OK: git, cmake e python/pip encontrados." -ForegroundColor Green
}

function Install-Ninja {
    if (Test-Command 'ninja') {
        Write-Host "Ninja já presente: $((Get-Command ninja).Source)" -ForegroundColor Green
        return
    }
    Write-Header "Instalando Ninja via pip"
    python -m pip install ninja
    if ($LASTEXITCODE -ne 0) { throw "pip install ninja falhou." }
    $ninja = Get-Command ninja -ErrorAction SilentlyContinue
    if (-not $ninja) { throw "Ninja instalado mas não está no PATH; reabra o terminal." }
    Write-Host "Ninja instalado: $($ninja.Source)" -ForegroundColor Green
}

# --- emsdk --------------------------------------------------------------------
function Activate-Emsdk {
    if ($SkipEmsdk) {
        Write-Host "SkipEmsdk: assumindo emsdk já ativo no PATH." -ForegroundColor Yellow
        if (-not (Test-Command 'emcmake')) {
            Write-Warning "Comando 'emcmake' não encontrado no PATH. Tente: . `"$EmsdkRoot\emsdk_env.ps1`""
        }
        return
    }

    if (-not (Test-Path -LiteralPath $EmsdkRoot)) {
        Write-Header "Clonando Emscripten SDK em $EmsdkRoot"
        git clone https://github.com/emscripten-core/emsdk.git $EmsdkRoot
        if ($LASTEXITCODE -ne 0) { throw "clone do emsdk falhou." }
    } else {
        Write-Host "emsdk já existe em $EmsdkRoot (pulando clone)." -ForegroundColor Green
    }

    $emsdkPs1 = Join-Path $EmsdkRoot 'emsdk.ps1'
    if (-not (Test-Path -LiteralPath $emsdkPs1)) { throw "Não achei $emsdkPs1" }

    Write-Header "Instalando/ativando emsdk latest (baixa toolchain ~1GB)"
    & $emsdkPs1 install latest
    if ($LASTEXITCODE -ne 0) { throw "emsdk install latest falhou." }
    & $emsdkPs1 activate latest
    if ($LASTEXITCODE -ne 0) { throw "emsdk activate latest falhou." }

    # Ativa as variáveis de ambiente no PROCESSO ATUAL (PowerShell).
    $envPs1 = Join-Path $EmsdkRoot 'emsdk_env.ps1'
    if (Test-Path -LiteralPath $envPs1) {
        & $envPs1
    }
    if (-not (Test-Command 'emcc') -or -not (Test-Command 'emcmake')) {
        throw "emsdk ativado, mas 'emcc'/'emcmake' não estão no PATH deste processo."
    }
    $ver = (emcc --version | Select-Object -First 1)
    Write-Host "emscripten: $ver" -ForegroundColor Green
}

# --- dependências WASM -----------------------------------------------------
function Provision-Deps {
    if ($SkipDeps) {
        Write-Host "SkipDeps: usando deps existentes em $DepsRoot" -ForegroundColor Yellow
        return
    }

    $physfsSrc   = Join-Path $DepsRoot 'physfs'
    $physfsBuild = Join-Path $DepsRoot 'physfs-build'
    $luaSrc      = Join-Path $DepsRoot 'lua-5.1'
    $luaCpp      = Join-Path $DepsRoot 'lua-5.1-cpp'
    $luaTar      = Join-Path $DepsRoot 'lua-5.1.5.tar.gz'
    $physfsLib   = Join-Path $physfsBuild 'libphysfs.a'

    New-Item -ItemType Directory -Force -Path $DepsRoot | Out-Null

    # ---- Lua 5.1.5 (fonte oficial) ----
    if (-not (Test-Path -LiteralPath $luaSrc) -or $Force) {
        Write-Header "Provisionando Lua 5.1.5"
        if (-not (Test-Path -LiteralPath $luaTar) -or $Force) {
            Write-Host "Baixando https://www.lua.org/ftp/lua-5.1.5.tar.gz ..."
            if ($Force -and (Test-Path -LiteralPath $luaTar)) { Remove-Item -LiteralPath $luaTar -Force }
            (New-Object System.Net.WebClient).DownloadFile('https://www.lua.org/ftp/lua-5.1.5.tar.gz', $luaTar)
        }
        if ($Force -and (Test-Path -LiteralPath $luaSrc)) { Remove-Item -LiteralPath $luaSrc -Recurse -Force }
        tar -xzf $luaTar -C $DepsRoot
        if (-not (Test-Path -LiteralPath $luaSrc)) { throw "extração do Lua falhou (não achei $luaSrc)." }
        Write-Host "Lua 5.1.5 extraído." -ForegroundColor Green
    } else {
        Write-Host "Lua 5.1.5 já presente ($luaSrc)." -ForegroundColor Green
    }

    # ---- Wrappers C++ do Lua (Obrigatório: extern "C") ----
    $luaFiles = @(
        'lapi', 'lcode', 'ldebug', 'ldo', 'ldump', 'lfunc', 'lgc', 'llex',
        'lmem', 'lobject', 'lopcodes', 'lparser', 'lstate', 'lstring',
        'ltable', 'ltm', 'lundump', 'lvm', 'lzio', 'lauxlib', 'lbaselib',
        'ldblib', 'liolib', 'lmathlib', 'loslib', 'ltablib', 'lstrlib',
        'loadlib', 'linit'
    )
    $cppCount = if (Test-Path -LiteralPath $luaCpp) { (Get-ChildItem $luaCpp -Filter '*.cpp' -ErrorAction SilentlyContinue).Count } else { 0 }
    if ($cppCount -lt $luaFiles.Count -or $Force) {
        Write-Header "Gerando wrappers C++ do Lua em $luaCpp (extern `"C`")"
        if (Test-Path -LiteralPath $luaCpp) { Remove-Item -LiteralPath $luaCpp -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $luaCpp | Out-Null
        $srcDir = Join-Path $luaSrc 'src'
        foreach ($f in $luaFiles) {
            $sourceC = Join-Path $srcDir "$f.c"
            if (-not (Test-Path -LiteralPath $sourceC)) { throw "não achei fonte $sourceC" }
            $body = (Get-Content -LiteralPath $sourceC -Raw).TrimEnd("`r", "`n")
            $cpp = 'extern "C" {' + "`n" + $body + "`n`n}" + "`n"
            [IO.File]::WriteAllText((Join-Path $luaCpp ($f + '.cpp')), $cpp)
        }
        Write-Host "$($luaFiles.Count) wrappers criados." -ForegroundColor Green
    } else {
        Write-Host "Wrappers C++ do Lua já presentes ($cppCount)." -ForegroundColor Green
    }

    # ---- PhysFS estático p/ WASM ----
    if (-not (Test-Path -LiteralPath $physfsLib) -or $Force) {
        if (-not (Test-Path -LiteralPath $physfsSrc)) {
            Write-Header "Clonando PhysFS ($physfsSrc)"
            git clone https://github.com/icculus/physfs.git $physfsSrc
            if ($LASTEXITCODE -ne 0) { throw "clone physfs falhou." }
        }
        if (Test-Path -LiteralPath $physfsBuild) { Remove-Item -LiteralPath $physfsBuild -Recurse -Force }
        New-Item -ItemType Directory -Force -Path $physfsBuild | Out-Null
        Write-Header "Compilando PhysFS estático para WASM"
        emcmake cmake -S $physfsSrc -B $physfsBuild -G Ninja `
            -DCMAKE_BUILD_TYPE=Release `
            -DPHYSFS_BUILD_SHARED=OFF `
            -DPHYSFS_BUILD_TEST=OFF
        if ($LASTEXITCODE -ne 0) { throw "cmake physfs falhou." }
        ninja -C $physfsBuild
        if ($LASTEXITCODE -ne 0) { throw "ninja physfs falhou." }
        if (-not (Test-Path -LiteralPath $physfsLib)) { throw "não achei libphysfs.a após o build." }
        Write-Host "libphysfs.a OK." -ForegroundColor Green
    } else {
        Write-Host "PhysFS já compilado: $physfsLib" -ForegroundColor Green
    }
}

# --- build de um alvo --------------------------------------------------------
function Invoke-Build {
    param(
        [string]$Name,
        [string]$BuildDir,
        [string]$AssetsDir,
        [string]$WsUrl
    )

    if ($SkipBuild) {
        Write-Host "[$Name] SkipBuild ativo; não configurando/compilando." -ForegroundColor Yellow
        return
    }

    New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

    Write-Header "Configurando $Name (AssetsDir=$AssetsDir)"
    # policy: CMake >= 4.x exige CMAKE_POLICY_VERSION_MINIMUM >= 3.5 para
    # projetos com cmake_minimum_required antigo (este usa 2.6)
    $env:CMAKE_POLICY_VERSION_MINIMUM = '3.5'
    $urlArg = if ($WsUrl) { "-DWASM_WEBSOCKET_URL=$WsUrl" } else { "" }
    emcmake cmake -S $RepoRoot -B $BuildDir -G Ninja `
        "-DWASM_ASSETS_DIR=$AssetsDir" `
        "-DWASM_PHYSFS_DIR=$DepsRoot\physfs" `
        "-DWASM_PHYSFS_LIB=$DepsRoot\physfs-build\libphysfs.a" `
        "-DWASM_LUA_DIR=$DepsRoot\lua-5.1" `
        "-DLUA_CPP_DIR=$DepsRoot\lua-5.1-cpp" `
        $urlArg
    if ($LASTEXITCODE -ne 0) { throw "cmake ($Name) falhou." }

    Write-Header "Buildando $Name (ninja)"
    ninja -C $BuildDir
    if ($LASTEXITCODE -ne 0) { throw "ninja ($Name) falhou." }

    $html = Join-Path $BuildDir 'otclient.html'
    $js   = Join-Path $BuildDir 'otclient.js'
    $wasm = Join-Path $BuildDir 'otclient.wasm'
    $data = Join-Path $BuildDir 'otclient.data'
    @($html, $js, $wasm, $data) | ForEach-Object {
        if (-not (Test-Path -LiteralPath $_)) { throw "build ($Name) terminou sem o artefato: $_" }
    }
    Write-Host "[$Name] OK:" -ForegroundColor Green
    foreach ($f in @($html, $js, $wasm, $data)) {
        $mb = [Math]::Round((Get-Item -LiteralPath $f).Length / 1MB, 1)
        Write-Host "    $f  ($mb MB)" -ForegroundColor Green
    }
}

# --- composição de assets p/ o overlay cellenium-hybrid -----------------------
function Compose-CelleniumAssets {
    $assets = Join-Path $BuildRoot 'cellenium-assets'
    if ((Test-Path -LiteralPath $assets) -and (-not $Force)) {
        Write-Host "Árvore já composta: $assets" -ForegroundColor Green
        return $assets
    }
    Write-Header "Compondo árvore de assets ($RepoRoot + cellenium-hybrid) -> $assets"
    if (Test-Path -LiteralPath $assets) { Remove-Item -LiteralPath $assets -Recurse -Force }
    foreach ($dir in @('data', 'layouts', 'mods', 'modules')) {
        $src = Join-Path $RepoRoot $dir
        if (Test-Path -LiteralPath $src -PathType Container) {
            Copy-Item -Recurse -Force $src (Join-Path $assets $dir)
        }
    }
    Copy-Item -Force (Join-Path $RepoRoot 'cellenium-hybrid\init.lua') (Join-Path $assets 'init.lua')
    Copy-Item -Recurse -Force (Join-Path $RepoRoot 'cellenium-hybrid\modules\*') (Join-Path $assets 'modules\')
    return $assets
}

# ============================ main ==========================================
Write-Host "RepoRoot : $RepoRoot" -ForegroundColor Gray
Write-Host "EmsdkRoot: $EmsdkRoot" -ForegroundColor Gray
Write-Host "DepsRoot : $DepsRoot" -ForegroundColor Gray
Write-Host "BuildRoot: $BuildRoot" -ForegroundColor Gray
Write-Host "Target   : $Target" -ForegroundColor Gray

Test-Prereqs
Install-Ninja
Activate-Emsdk
Provision-Deps

switch ($Target) {
    'netunia' {
        Invoke-Build -Name 'netunia' `
            -BuildDir  (Join-Path $BuildRoot 'otcv8-netunia-build') `
            -AssetsDir (Join-Path $RepoRoot 'netunia-hybrid') `
            -WsUrl     'ws://127.0.0.1:7172/'
    }
    'cellenium' {
        $cellAssets = Compose-CelleniumAssets
        Invoke-Build -Name 'cellenium' `
            -BuildDir  (Join-Path $BuildRoot 'otcv8-cellenium-build') `
            -AssetsDir $cellAssets `
            -WsUrl     'ws://localhost:8778/ws/'
    }
    'all' {
        Invoke-Build -Name 'netunia' `
            -BuildDir  (Join-Path $BuildRoot 'otcv8-netunia-build') `
            -AssetsDir (Join-Path $RepoRoot 'netunia-hybrid') `
            -WsUrl     'ws://127.0.0.1:7172/'
        $cellAssets = Compose-CelleniumAssets
        Invoke-Build -Name 'cellenium' `
            -BuildDir  (Join-Path $BuildRoot 'otcv8-cellenium-build') `
            -AssetsDir $cellAssets `
            -WsUrl     'ws://localhost:8778/ws/'
    }
}

Write-Header "Para testar localmente"
Write-Host "Netunia:"
Write-Host "  python -m http.server 8899 --directory C:\dev\otcv8-netunia-build"
Write-Host "  node scripts\ws-tcp-proxy\ws-tcp-proxy.js"
Write-Host ""
Write-Host "RubinOT/Cellenium:"
Write-Host "  node scripts\cellenium-local-proxy\cellenium-local-proxy.js"
Write-Host "  abra http://localhost:8778/otclient.html"