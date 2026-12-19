# RubinOT (Cellenium) no navegador

Não precisa baixar nem instalar nada. Roda direto no navegador, no PC.

## 1. Abrir localmente

Suba o proxy local (`node tools/cellenium-local-proxy.js`) e abra no navegador:

**http://localhost:8778/**

(Consulte o `README.md` na raiz do repositório para o passo a passo completo de build e execução no Windows.)

## 2. Esperar o primeiro carregamento

O cliente tem **cerca de 250 MB**. Na primeira vez a barra roxa vai demorar —
alguns minutos, dependendo da sua internet. É normal, não feche a aba.

**Só acontece uma vez.** Da segunda vez em diante o navegador usa o que já
baixou e abre em segundos. Se você limpar o cache do navegador, baixa tudo de novo.

## 3. Entrar no jogo

O servidor **já vem configurado** — não mexa no campo de endereço nem na versão
do cliente.

Use o login da sua conta do RubinOT:

- **Email** da conta (não é o nome do personagem, nem o nome da conta — é o email)
- **Senha** da conta
- Se você usa autenticação de dois fatores, o campo de token funciona normal

Se não tem conta, cria em `rubinot.net` primeiro.

## 4. O que dá pra jogar

**Só o mundo global.** Os mundos BR não funcionam por aqui — eles só existem
dentro do túnel do ExitLag, e o servidor onde isso está hospedado não tem esse
túnel. Se você joga em mundo BR, esse cliente não vai te servir.

## 5. Requisitos

- Navegador de PC atualizado: Chrome, Edge, Firefox ou Opera
- **Não funciona bem em celular** — é cliente pesado, feito pra teclado e mouse
- Deixe uns 4 GB de RAM livres; se o PC for apertado, feche outras abas

## 6. Se der problema

Tem três botões no canto superior direito da tela:

| botão | pra que serve |
|---|---|
| **Console** | mostra o log de erro — é isso que o Lucas vai querer ver |
| **Fullscreen** | tela cheia |
| **← Voltar** | volta pro portal com os outros servidores |

**Travou no carregamento?** Recarregue com `Ctrl + Shift + R` (força baixar de novo).

**Deu erro de login?** Confirme que está usando o **email**, não o nome da conta.

**Tela preta depois de carregar?** Abre o Console e manda print pro Lucas.

## 7. Avisos honestos

Isso é um port em andamento, não um cliente oficial. Dois problemas conhecidos
que você provavelmente vai ver:

- **Criatura fantasma**: monstro morto às vezes continua desenhado na tela até
  você andar pra longe ou dar refresh
- **Identidade trocada**: em tile com várias criaturas empilhadas, o cliente
  pode mostrar o nome/aparência errada, ou atacar a criatura errada

Os dois estão sendo investigados. Se acontecer, anota o que estava fazendo e
avisa — ajuda a achar o problema.

---

# Parte 2 — Operação (para quem sobe o ambiente)

Esta parte não interessa a quem só quer jogar. É o passo a passo de colocar o
proxy, o túnel e o client no ar.

## Antes de comecar

Instale e tenha a mao:

- **Node 18+** — roda o proxy. **Nao ha `npm install`**: sem dependencias externas
- **Emscripten (emsdk)** — so se for compilar o client
- **ExitLag** instalado e logado — o SDK vem junto; obrigatorio para o mundo BR
- **Proxifier** — so se quiser IP diferente por personagem
- **Git Bash** — os scripts `.sh` assumem shell POSIX

Peca tambem os **assets do RubinOT** (`Rubinot.dat` e `Rubinot.spr` da versao
atual) a quem ja opera: eles nao estao no repositorio, sao do servidor e tem
centenas de MB.

O proxy de saída **Webshare vem DESATIVADO por padrão** (conexão direta).
Se quiser usar proxies Webshare, defina `PROXY_ENABLE=1` e informe suas próprias
credenciais por variável de ambiente (`WEBSHARE_USER`, `WEBSHARE_PASS`, `WEBSHARE_LIST`)
ou por um `webshare.local.json` (ignorado pelo git), sem tocar no código.
A chave do ExitLag SDK (do client oficial do RubinOT) já vem configurada como padrão, podendo ser sobrescrita via `EXITLAG_APIKEY`.

Para apenas **rodar** o client ja compilado bastam Node, ExitLag e os assets.
Emscripten so importa para buildar; Proxifier, so para ter IP por personagem.

## Visão geral

São quatro peças, e a ordem importa:

```
navegador  ->  proxy local (Node, portas 8778-8783)
                 |
                 +-- mundo BR  -> túnel ExitLag -> [Proxifier] -> proxy Webshare
                 +-- outros    -> proxy Webshare direto
```

O **proxy local** serve o client e faz a ponte WebSocket↔TCP. O **ExitLag** é
obrigatório para o mundo BR (os mundos vêm como IP virtual que só existe dentro
do túnel). O **Proxifier** intercepta o processo do ExitLag por nome de
executável e o joga num proxy do Webshare — é assim que cada personagem sai com
um IP diferente.

## 1. Subir as instâncias do ExitLag

Uma instância por personagem que precisa de IP próprio:

```powershell
powershell -ExecutionPolicy Bypass -File tools\exitlag_multi.ps1 -N 6
```

Rode da **raiz do repositorio**. O `-ExecutionPolicy Bypass` nao e opcional:
sem ele o Windows recusa o `.ps1` com *"nao pode ser carregado porque a
execucao de scripts foi desabilitada neste sistema"*.

O script procura o SDK na instalacao padrao da ExitLag. Se estiver em outro
lugar, aponte antes:

```powershell
$env:EXITLAG_SDK_DIR = "C:\caminho\para\ExitLag"
```

Isso cria `exitlag_1.exe` … `exitlag_6.exe`, cada uma com nome e dados próprios.
O nome é o que amarra a instância a uma regra do Proxifier. A instância original
(`exitlagsdk.exe`) fica **sem regra** de propósito: é a saída direta.

Conferir:

```bash
powershell -Command "Get-Process | Where-Object {$_.ProcessName -like 'exitlag*'} | Select-Object ProcessName"
```

## 2. Proxifier

O perfil ativo tem de ser **ExitLag** (não `Default`), com uma regra por
instância:

```
Localhost        -> Direct          (PRIMEIRA regra, sempre)
exitlag_1.exe    -> proxy 1         Targets: 124.198.145.54; 172.233.27.242
exitlag_2.exe    -> proxy 2         (idem)
...
exitlagsdk.exe   -> SEM REGRA       (saída direta)
Default          -> Direct          (última regra)
```

**Três armadilhas que já custaram tempo:**

O Proxifier **grava o perfil ativo ao fechar**. Se você escrever a chave
`HKCU:\Software\Initex\Proxifier\Settings\ActiveProfile4` com ele aberto, ele
sobrescreve na saída. Ordem certa: fechar, escrever, abrir.

Editar o `.ppx` com o app aberto não adianta — ele mantém o perfil em memória e
sobrescreve o arquivo. Feche antes de editar.

Senha de proxy em texto puro no `.ppx` é rejeitada (`Cannot decrypt password`).
Deixe o bloco `<Authentication>` de fora; o Proxifier pede a credencial na
primeira conexão e a guarda cifrada.

## 2b. Cache dos artefatos — por que o proxy manda ETag

Cada porta e uma **origem** distinta para o navegador, e o cache HTTP e isolado
por origem. O custo por aba e alto: `otclient.data` ~339 MB, `Rubinot.spr`
~957 MB (baixado inteiro, nao sob demanda) e `otclient.wasm` ~10 MB.

O proxy trata os dois grupos de forma diferente, e a distincao importa:

| arquivo | cabecalho | por que |
|---|---|---|
| `otclient.{html,js,wasm,data}` | `no-cache, must-revalidate` + `ETag` | revalida sempre; responde **304 com 0 bytes** quando o build nao mudou |
| `/assets/*` (o `.spr`) | **nenhum** | ver abaixo |

`no-store` e `no-cache` tem nomes parecidos e efeitos diferentes: o primeiro
proibe guardar, o segundo exige perguntar antes de usar. Usar `no-store` nos
artefatos (foi o primeiro remendo) fazia o `.data` de 339 MB ser rebaixado a
cada reload, em cada porta.

**Nao ponha `max-age` no `/assets/*`.** Tentei, para as 6 abas dividirem o
`.spr`: o resultado foi `ERRO: Tibia.spr nao carregou (Failed to fetch)`. Mandar
o navegador guardar uma resposta de 957 MB passa do limite por entrada do cache e
o fetch aborta. Sem `.spr` o client desenha sprite errado, que e pior que
rebaixar — aqui o conservador ganha do rapido.

Pela mesma razao, servir os pesados de uma origem unica (para as abas
compartilharem) **nao funcionou** e foi revertido. O endpoint respondia certo
(206 com `Access-Control-Allow-Origin`); quem recusava era o cache do navegador.

O `shell.html` nao cola mais `?v=Date.now()` nas URLs de asset — era isso que
impedia qualquer reuso de cache, mesmo na mesma aba. O nonce continua existindo,
so como identificador de aba no log (`[i:<id>]`).

**Depois de mexer no proxy e obrigatorio reinicia-lo** — ele nao recarrega
sozinho. Derrube o processo que escuta na 8778 e suba de novo a partir de
`tools/`. Isso derruba a conexao do jogo por alguns segundos.

## 3. Subir o proxy local

```bash
node tools/cellenium-local-proxy.js
```

As credenciais compartilhadas ja estao no arquivo — nao precisa configurar
nada para subir. Para usar conta propria, sobrescreva sem editar o codigo:

```
set WEBSHARE_USER=<usuario>
set WEBSHARE_PASS=<senha>
set WEBSHARE_LIST=1.2.3.4:5678=EUA, Seattle; 5.6.7.8:9012=Reino Unido
set EXITLAG_APIKEY=<chave>
```

Ou um `webshare.local.json` (ja ignorado pelo git) apontado por
`WEBSHARE_CFG`:

```json
{ "user": "...", "pass": "...", "list": ["1.2.3.4:5678=EUA, Seattle"] }
```

A precedencia e **env > arquivo > padrao no codigo**.

Sobe as portas **8778–8783** — uma por personagem. A porta importa: o
armazenamento do navegador é por origem, e a origem inclui a porta, então cada
porta tem config, bot e hotkeys próprios.

## 4. Conferir se está tudo de pé

```bash
curl -s "http://127.0.0.1:8778/__status__?json=1" | grep -c '"proxifier"'
```

`1` significa que a instância no ar é a do código atual. `0` significa que ela
está defasada e precisa de restart — **este é o teste que vale**, porque a rota
responde 200 mesmo com o processo velho.

A tela de status fica em **http://127.0.0.1:8778/__status__** e mostra, por
conexão: rota, qual instância do ExitLag, qual proxy, país, ping e bytes.

## 5. Como o checkbox decide a rota

Na tela de login do client:

- **marcado** → uma das `exitlag_N.exe`, que têm regra → sai por um proxy Webshare
- **desmarcado** → `exitlagsdk.exe`, sem regra → sai pelo seu IP

Se não existir instância do tipo pedido, a conexão é **recusada com aviso** em
vez de cair na outra caladamente. Sair por um IP que você não pediu é pior que
não conectar.

## 6. Cota

O limite do Webshare é **1 GB somando todos os proxies**. A tela mostra o total.

O que conta: os pacotes do jogo que atravessam o proxy, incluindo a rota do
túnel quando o Proxifier está ativo. O que não conta: o download do client
(`otclient.data`, `Rubinot.spr`), servido do disco local, e o login.

## 7. Build do client

```bash
bash tools/build_cellenium.sh
```

### NUNCA builde so com `ninja` — a armadilha que custou um dia inteiro

O `ninja otclient` compila **so o C++**. Ele nao executa a etapa 1 do script, que
e a que copia `modules/`, `mods/`, `layouts/` e `data/` do repositorio para
`/c/dev/cellenium-assets` — e e de la que o bundle WASM (`otclient.data`) e
empacotado.

Buildar so com ninja depois de mexer em Lua produz um client com **C++ novo e
Lua velho**, sem nenhum aviso. Em 16/08 isso aconteceu logo apos um merge: as
mudancas C++ do Emerson entraram e as Lua dele ficaram paradas em 12/08 —
inclusive `protocol.lua`, cujo commit era justamente "handlers Lua que sombreavam
o parser nativo". Metade da correcao aplicada e pior que nenhuma.

Como conferir se o Lua empacotado bate com o repositorio:

```bash
diff -q modules/game_protocol/protocol.lua /c/dev/cellenium-assets/modules/game_protocol/protocol.lua
```

Se der diferenca, rode `bash tools/build_cellenium.sh`.

Duas notas sobre o proprio ninja: o `.data` so e reempacotado se os quatro
artefatos forem apagados antes (`rm -f otclient.html otclient.js otclient.wasm
otclient.data`) — apagar tres faz o ninja dizer "no work to do" e voce fica sem
client servido. E o carimbo `[BUILD]` so e reavaliado quando
`protocolgameparse.cpp` recompila, por isso o script da `touch` nele.

### Caminhos

O script descobre `REPO` sozinho (sai da propria localizacao), entao roda em
qualquer maquina. `ASSETS`, `DEC` e `BUILD` seguem fixos no topo — ajuste se os
seus forem outros.

`LIVE` e `DEC` (as fontes do `Rubinot.dat`/`.spr`) so existem na maquina do
Emerson. O script detecta a ausencia delas: **nao apaga** `$ASSETS` e preserva o
`.dat`/`.spr` que ja estiverem la. Antes de 16/08 ele fazia `rm -rf` sempre —
rodar na maquina do Lucas destruia os dois arquivos sem ter como repor, e o
client parava de abrir.

Se precisar reconfigurar o CMake, o `emcmake` não existe como script no Git Bash
(só `.bat`/`.py`), e o CMake 4.x recusa `cmake_minimum_required(VERSION 2.6)`:

```bash
python <emsdk>/upstream/emscripten/emcmake.py cmake <repo> -G Ninja \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
  -DWASM_WEBSOCKET_URL="ws://localhost:8778/ws/" \
  -DWASM_ASSETS_DIR=/c/dev/cellenium-assets
```

O carimbo de build aparece no log do client como `[BUILD] protocolgameparse
compilado em ...`. Se ele não bater com o horário do artefato, o navegador está
com o `.wasm` em cache — force com **Ctrl+Shift+R**.

## 8. Minimapa compartilhado

O mapa explorado é conhecimento do mundo, não do personagem. Cada porta guarda
o seu, e todos sincronizam com um mestre único:

```
C:\dev\minimap-master\master.otmm
```

A fusão é **tile a tile**: quem já conhece o tile mantém, quem não conhece
aceita. O envio acontece a cada 30 s e no fechamento — se explorar e recarregar
em dois segundos, pode não ter subido ainda.

---

# Parte 3 — Retomar do zero

O que outra pessoa (ou outra sessão) precisa saber para pegar o projeto sem
repetir caminhos já fechados.

## O que vive fora do repositório

Os scripts estão em `tools/`, mas eles esperam um layout de máquina:

| caminho | o que é | se faltar |
|---|---|---|
| `C:\dev\emsdk` | toolchain Emscripten | sem build |
| `C:\dev\cellenium-assets` | assets compostos pelo build | recriado pelo script |
| `C:\dev\otcv8-cellenium-build` | saída do build | recriado |
| `C:\dev\rubinot-assets` | `Rubinot.dat` / `Rubinot.spr` da versão **atual** | sem cliente |
| `C:\dev\rubinot-decrypted` | assets decifrados | sem cliente |
| `C:\dev\client_log.txt` | log que o client posta em `/__log__` | sem diagnóstico |

Os assets do RubinOT não estão versionados — são do servidor, têm centenas de MB
e mudam a cada update.

**Regra que já custou horas:** o `.dat` e o `.spr` têm de ser da **mesma
versão**. Parear o `.dat` de maio com o `.spr` de agosto desloca os ids e
renderiza o mapa em tabuleiro de xadrez, com metade dos chãos apontando para o
sprite errado. Update do servidor significa atualizar os dois juntos.


## Os assets do RubinOT (o zip que voce recebeu)

Nao estao no repositorio: sao do servidor, tem quase 1 GB e mudam a cada update.
Quem ja opera manda por fora.

Sao **dois arquivos, os dois da mesma pasta**:

| arquivo | tamanho | para que serve |
|---|---|---|
| `Rubinot.dat` | ~9 MB | vai dentro do bundle do client |
| `Rubinot.spr` | ~957 MB | **nao** vai no bundle: e baixado em tempo de execucao |

Descompacte os dois numa pasta sua, por exemplo `C:\assets\rubinot`.

### O detalhe que engana

O `.spr` **nao** e empacotado. O `shell.html` embute um `.spr` qualquer como
espaco reservado e, ao abrir, baixa o de verdade por `assets/Rubinot.spr` e
sobrescreve:

```js
{ dir: '/data/things/1520', name: 'Tibia.spr', url: 'assets/Rubinot.spr' }
```

Quem serve esse caminho e o proxy. Ou seja: **o `.spr` que vale e o que esta na
pasta apontada pelo proxy**, nao o que foi para dentro do build.

Isso importa porque a pasta de trabalho de quem desenvolveu tem varios `.spr`
com datas diferentes -- derivados, subsets, versoes antigas. Ignore todos. Os
dois que valem sao o `Rubinot.dat` e o `Rubinot.spr`, e eles vem da mesma pasta,
o que ja garante que sao da mesma versao.

### Configuracao (tres lugares)

**1.** `tools/build_cellenium.sh`, no topo -- as duas apontam para a sua pasta:

```bash
LIVE=/c/assets/rubinot
DEC=/c/assets/rubinot
```

O `DEC` so fornece o espaco reservado do bundle, que sera sobrescrito -- por
isso pode ser a mesma pasta. Se o script reclamar que nao acha
`Tibia-real.spr`, copie o `Rubinot.spr` com esse nome; qualquer `.spr` valido
serve ali.

**2.** `tools/cellenium-local-proxy.js`, `ASSETS_DIR` -- e daqui que sai o
download em runtime:

```js
const ASSETS_DIR = 'C:/assets/rubinot';
```

**Se este caminho estiver errado**, o download da 404, o client fica com o
espaco reservado e o mapa aparece em **tabuleiro de xadrez**. O sintoma nao
aponta para a causa; se acontecer, confira este caminho primeiro.

**3.** O script renomeia sozinho na composicao (`Rubinot.dat` vira `Tibia.dat`
dentro de `data/things/1520/`). Nao renomeie na mao.

### Quando o servidor atualizar

Troque os **dois juntos**, sempre da mesma versao. Parear `.dat` e `.spr` de
updates diferentes desloca os ids: metade dos chaos aponta para o sprite errado
e o mapa vira tabuleiro de xadrez -- o mesmo sintoma do caminho errado no
`ASSETS_DIR`, por causa diferente.

### Trava de sanidade

O build recusa `.dat` no formato protobuf (o `appearances.dat`, que comeca com
`0a 93 01 08`). O client so le o formato classico. Sem essa trava o erro so
apareceria muito depois, como "Unable to load dat file" na tela de personagens.
Se o build parar dizendo isso, foi arquivo errado no `LIVE`.

## Segredos (não estão no código, por escolha)

```
set EXITLAG_APIKEY=<chave da ExitLag, extraída do rubinot_dx.exe>
set WEBSHARE_USER=<usuário>
set WEBSHARE_PASS=<senha>
set WEBSHARE_LIST=1.2.3.4:5678=EUA, Seattle; 5.6.7.8:9012=Reino Unido
```

Alternativa: um JSON em `WEBSHARE_CFG_PATH` com `user`, `pass` e `list`.

Sem a chave da ExitLag o mundo BR não conecta; os outros seguem funcionando.
Sem lista de proxies, quem pedir proxy sai **direto e com aviso na tela** —
nunca por um IP que não foi escolhido.



## Primeiro arranque, do zero (roteiro manual)

Nao precisa de IA nem de nada automatizado. Sao comandos para colar, na ordem.
Se algum falhar, a secao **Erros conhecidos** logo abaixo tem o que fazer.

### Passo 1 — clonar

```bash
git clone https://github.com/LucasDuca/rubinotclient.git
cd rubinotclient
```

### Passo 2 — assets

Descompacte o zip recebido numa pasta sua, por exemplo `D:\rubinot\assets`.
Devem ficar la dois arquivos: `Rubinot.dat` (~9 MB) e `Rubinot.spr` (~957 MB).

### Passo 3 — so RODAR o client (sem compilar)

Se voce recebeu tambem a pasta de build pronta (`otclient.html`, `.js`, `.wasm`,
`.data`), pule a compilacao:

```
set BUILD_DIR=D:\rubinot\build
set ASSETS_DIR=D:\rubinot\assets
node tools\cellenium-local-proxy.js
```

Abra **http://localhost:8778** e pronto. Nao ha `npm install`.

### Passo 4 — COMPILAR (so se precisar)

Exige Emscripten instalado. Abra `tools/build_cellenium.sh` e ajuste as cinco
variaveis do topo para caminhos seus:

```bash
REPO=/c/caminho/para/rubinotclient
ASSETS=/c/caminho/para/cellenium-assets     # pasta de trabalho, criada pelo script
DEC=/d/rubinot/assets                       # onde estao os assets
BUILD=/c/caminho/para/build                 # onde a saida vai
LIVE=/d/rubinot/assets                      # mesma pasta dos assets
```

Depois, no **Git Bash**:

```bash
source /caminho/para/emsdk/emsdk_env.sh
bash tools/build_cellenium.sh
```

Termina com `NINJA EXIT CODE: 0` e lista os quatro arquivos gerados. Aponte o
`BUILD_DIR` do passo 3 para essa pasta.

### Passo 5 — mundo BR (opcional)

So se for jogar no BR. Precisa da ExitLag instalada e logada:

```powershell
powershell -ExecutionPolicy Bypass -File tools\exitlag_multi.ps1 -N 6
```

Sem isso, os outros mundos funcionam normalmente.

---

## Erros conhecidos

Todos ja aconteceram aqui. O sintoma quase nunca aponta para a causa.

**`nao pode ser carregado porque a execucao de scripts foi desabilitada`**
Faltou `-ExecutionPolicy Bypass` no comando do PowerShell.

**`emcmake: command not found`**
O emsdk no Windows so instala `emcmake.bat` e `.py`, sem versao sem extensao, e
o Git Bash nao acha. So atrapalha se o CMake precisar reconfigurar. Se acontecer:

```bash
python <emsdk>/upstream/emscripten/emcmake.py cmake <repo> -G Ninja \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
  -DWASM_WEBSOCKET_URL="ws://localhost:8778/ws/" \
  -DWASM_ASSETS_DIR=<pasta cellenium-assets>
```

**`Compatibility with CMake < 3.5 has been removed`**
CMake 4.x recusa o `cmake_minimum_required` antigo do fork. E o
`-DCMAKE_POLICY_VERSION_MINIMUM=3.5` do comando acima que resolve.

**Pagina em branco ou 404 no `otclient.html`**
`BUILD_DIR` apontando para o lugar errado.

**Mapa em tabuleiro de xadrez**
Duas causas possiveis, nesta ordem de checagem: `ASSETS_DIR` errado (o download
do `.spr` da 404 e sobra o espaco reservado), ou `.dat` e `.spr` de versoes
diferentes.

**`ERRO: Tibia.dat parece ser o appearances protobuf`**
Foi o `appearances.dat` no lugar do `Rubinot.dat`. Sao arquivos diferentes.

**`Unable to load dat file` na tela de personagens**
Mesma causa do anterior, so que sem a trava do build ter pegado.

**Mundo BR nao conecta, os outros sim**
O tunel da ExitLag nao subiu. Confira se ela esta aberta e logada, e se ha
processo `exitlagsdk.exe` ou `exitlag_N.exe` rodando.

**O jogo abre mas nao aparece nada / imagem pequena no meio da tela**
Cache do navegador com o `.wasm` velho. **Ctrl+Shift+R**. Para confirmar qual
build esta rodando, procure `[BUILD] protocolgameparse compilado em ...` no log
e compare com a data do arquivo.

**Alguma coisa "nao quer buildar" sem mensagem clara**
Rode o build direto no Git Bash e leia a saida inteira -- ela diz a linha exata.
Se estiver usando alguma ferramenta que pede confirmacao a cada comando, rode os
comandos deste roteiro voce mesmo no terminal: eles nao dependem de nenhuma
automacao.

## Configuracao completa do proxy (referencia)

O proxy funciona sem configurar nada **nesta maquina**. Em outra, os caminhos
padrao apontam para `C:\dev` e precisam ser redirecionados. Tudo por variavel de
ambiente -- nao e preciso editar codigo.

### Os que importam em maquina nova

| variavel | padrao | o que quebra se estiver errado |
|---|---|---|
| `BUILD_DIR` | `C:/dev/otcv8-cellenium-build` | o client nao carrega: 404 em `otclient.html` |
| `ASSETS_DIR` | `C:/dev/rubinot-assets` | mapa em **tabuleiro de xadrez**, sem mensagem de erro |
| `EXITLAG_SDK_DIR` | instalacao padrao da ExitLag | o tunel nao sobe, mundo BR nao conecta |

Exemplo de arranque em outra maquina:

```
set BUILD_DIR=D:\rubinot\build
set ASSETS_DIR=D:\rubinot\assets
node tools\cellenium-local-proxy.js
```

### Credenciais (ja vem preenchidas, so sobrescreva se tiver conta propria)

| variavel | para que |
|---|---|
| `EXITLAG_APIKEY` | chave do tunel; a do RubinOT ja esta no codigo |
| `WEBSHARE_USER` / `WEBSHARE_PASS` | conta dos proxies de saida |
| `WEBSHARE_LIST` | lista `ip:porta=Pais, Cidade`, separada por `;` |
| `WEBSHARE_CFG` | caminho de um JSON com `user`, `pass` e `list` |

Precedencia: **env > arquivo > padrao no codigo**.

### Estado local (criados sozinhos, nunca versionados)

| variavel | padrao | conteudo |
|---|---|---|
| `COFRE_ARQ` | `C:/dev/contas.local.json` | cofre de contas, cifrado (AES-256-GCM + scrypt) |
| `COTA_ARQ` | `C:/dev/webshare_uso.json` | contador de cota, sobrevive a restart |
| `MINIMAP_DIR` | `C:/dev/minimap-master` | minimapa mestre compartilhado entre as portas |
| `CLIENT_LOG` | `C:/dev/client_log.txt` | log que o client posta em `/__log__` |

### Ajuste fino (raramente necessario)

| variavel | padrao | efeito |
|---|---|---|
| `PORT_COUNT` | `6` | quantas portas subir (uma por personagem) |
| `COTA_LIMITE` | `1073741824` | teto da cota, em bytes |
| `PROXY_DISABLE` | — | `1` desliga o pool: tudo sai direto |
| `PROXY_MAX_AGE_MS` | 40 h | quando trocar o proxy de uma porta |
| `PROXY_SESSION_MAX_MS` | 48 h | quando o Webshare derruba o tunel |
| `NO_AUTOLAUNCH` | — | `1` nao sobe o SDK da ExitLag sozinho |
| `WIRE_LOG` / `WIRE_RAW` | — | dump do trafego, so para depuracao |

A porta inicial nao e variavel: e o primeiro argumento.
`node tools/cellenium-local-proxy.js 9000` sobe 9000..9005.

## Como ler o log

O client posta tudo em `C:\dev\client_log.txt`. Cada linha tem `[i:<id>]`
identificando a sessão; sempre filtre pela mais recente antes de contar
qualquer coisa.

```bash
grep -a "\[BUILD\]" C:/dev/client_log.txt | tail -1     # qual build está rodando
```

Se o carimbo não bater com o horário do artefato, o navegador está com o `.wasm`
em cache — **Ctrl+Shift+R**. Já perdi ciclos investigando código que o usuário
nem estava executando.

| marcador | o que mede |
|---|---|
| `[RECUSA]` | por que o servidor recusou um ataque (texto do `0xB4` casado com o `0xA3`) |
| `[PRESA]` | criatura na pilha, viva, sem receber pacote há 10 s+ |
| `[IRMAS]` | outras criaturas de mesmo nome, quando uma trava |
| `[NASCE2]` | criação de objeto, com o opcode que a originou |
| `[ORFA]` | criatura cuja posição não a contém; `op=` diz quem a desancorou |
| `[DELTA]` | índice do servidor menos índice do client |
| `[CENTRO]` | centro do viewport contra a posição do jogador |
| `[IDENT-6B]` | `0x6B` cujo registro contradiz o índice |
| `[MORTE]` | caminho da morte, com dump do tile |
| `[STACKDBG]` | miss / wrongKind / histograma de offset |
| `[PASSO]` | confirmação de passo: latência, perda e previsão descartada por tempo |
| `[LOGIN-MAPA]` | registro do `0xA1` (skills) com 32 bytes antes e 320 depois |
| `[PREY]` | slot/estado do `0xE8` e o conteúdo da seleção |
| `[MURAL]` | campos do `0xE2` e os bytes que sobram do pacote |
| `[MOVE-OUT]` | pacote de mover item, com endereçamento decodificado |

### Diagnosticar desalinhamento de protocolo

Foi o metodo que fechou quase tudo em 16/08. O log ja traz, para cada opcode
orfao, os 64 bytes **antes** e ate 2048 **depois** do ponto de quebra, mais o
rastro de opcodes com deslocamento:

```bash
grep -ao "trace=\[[^]]*\]" C:/dev/client_log.txt | sed 's/@[0-9]*//g' | sort | uniq -c | sort -rn | head
grep -a "unhandled-opcode" C:/dev/client_log.txt | tail -1
```

Duas regras que economizam horas:

**O byte do "opcode" orfao quase nunca e o culpado.** Ele costuma cair no meio de
um campo do registro anterior. Em 16/08 os orfaos variavam entre `d8`, `dd`,
`e0`, `e1`, `e2`, `e6`, `e8`, `e9` — eram todos bytes baixos do **Y do jogador**,
mudando conforme ele andava. Quando calhava de valer um opcode real, o client o
executava: `0xE2` abria o Reward Wall sozinho, `0xE0` o Shop Error, `0x18` o
Two-Factor. Tres "bugs" diferentes, um desalinhamento so. Procure o inicio pelo
tamanho consumido entre opcodes no trace, nao pelo byte que estourou.

**Confira a alternativa antes de fechar.** Um mesmo dump costuma aceitar duas
leituras. Errei o `0xCC` assim: conclui que ele lia um `u8` a mais e engolia o
`0xB4` seguinte, com sete amostras coerentes — mas o caso de dano do
`parseTextMessage` le **dois** pares valor/cor e o dado real so tinha um, o que
refutava a minha leitura em um minuto de checagem. A correta era a do Emerson, no
`0x19`.

### EM ABERTO (16/08): o burst de login perde ~32-43 KB

Um unico desalinhamento, sempre com a mesma forma, e ele explica **tres**
sintomas que pareciam separados:

- tiles pretos e personagem invisivel (o tile onde o jogador esta nao existe no
  client, entao ele nao entra em nenhuma lista de desenho);
- Reward Wall com os premios em branco;
- Daily Reward dizendo "Este premio nao tem itens para escolher".

O trace, identico em toda captura:

```
trace=[6e 17 4b 4b 4b 4b 4b 4b 4b 4b 78 78 79 ... a0 a1 9c 19 9c 9c 9c 9c 9c 9c 9d 00 02]
                                                        ^^ a partir daqui e lixo
```

Pelos bytes consumidos entre opcodes: `0xA0` (stats) le 64, `0xA1` (skills) le
131, `0x9C` (blessings) le 4, e entao um `0x19` "consome" 270 -- e `0x19` nem
deveria aparecer num login. Os seis `0x9C` seguintes, espacados de exatamente
4 bytes, sao uma **lista de u32 sendo percorrida como se fosse opcode**: o
parser le o segundo byte de cada id. Depois o `0x00` (extendido) faz
`getString()` sobre lixo e engole ~13 KB, e o resto do burst vai no dreno.

Os bytes logo apos o registro de skills (sonda `[LOGIN-MAPA]`, que despeja 32
antes e 320 depois):

```
9c 00 00 01 | 19 01 01 c6 00 00 00 00 00 00 00 01 01 01 00 | e7 03 |
f5 88 00 00  f4 88 00 00  f3 88 00 00  f2 88 00 00  c9 88 00 00 ...
   35061        35060        35059        35058        35017
```

Essa lista de u32 sao **ids de item na faixa 35000** — a faixa dos exercise
weapons, que e exatamente o que a janela de Daily Reward deveria listar. Ou
seja, a definicao dos premios chega e e descartada junto com o resto.

O que ja foi **descartado por medicao** (nao repita):

- nao e o `.spr` (a instancia que gerou estes logs carregou o de 1170730);
- nao e a montaria/outfit invalido (zero `[MONTARIA-INVALIDA]`);
- nao e handler Lua sombreando (o `registerOpcode` de `DailyRewardBasic` ja foi
  removido; conferido no `protocol.lua` empacotado);
- nao e o pedido: `g_game.openDailyReward()` -> `sendOpenRewardWall()` -> `0xD8`
  esta integro, e o servidor responde `0xE2` (o `[MURAL]` dispara e le certo:
  `shrine=1 proxima=1786885200 streak=1 pegou=0`);
- o `0xA1` **nao** aciona a propria protecao de desync (`skills DESANDOU` = 0),
  entao ele acha que leu certo;
- comparar o tamanho do registro isolado (133) com o do burst (131) **nao**
  prova deslocamento: a cauda usa CINT, e chars diferentes dao tamanhos
  diferentes. Ja conclui errado por aqui uma vez.

O que falta: modelar onde o registro realmente termina. O candidato e a cauda do
`0xA1` ser mais longa do que o modelo atual, com uma lista que ninguem mapeou.
Vale a mesma abordagem que fechou o `0x19` e o `case 8` do `0xDD`: decompilar o
handler no `rubinot_dx.exe` e ler a sequencia de leituras, em vez de inferir do
dump.

### Ids de item e criatura sao u32 neste fork

Ja mordeu em `0xCD`, `0x72`, `0x7A`, `0x7B` e no daily reward. Ao portar
qualquer handler novo do OTCv8, o `getU16` do id quase sempre vira `getU32` sob
`Otc::GameRubinotProtocol`. O sintoma tipico e o pacote fechar cedo demais e o
resto da mensagem virar lixo.

## O que NÃO tentar (medido, não opinião)

O bug de monstro que trava foi investigado por muitas horas. Estas hipóteses
estão **mortas** — repeti-las é desperdício:

- **Ordem de inserção em `Tile::addThing`.** `[DELTA]` deu `{+0:3903, +1:185}`,
  e os `+1` são artefato. Simular a inversão sobre pilhas reais piorou 10 casos
  e melhorou 0.
- **Duplicata de objeto.** `[DUP-ID]=0` e `[IRMAS]` sempre vazio.
- **Caminho da morte.** 61 mortes, 61 fechadas pelo `0x6C`, atraso zero.
- **Nascimento anormal.** `[NASCE2]` mostra só deslocamento de mapa e `0x6A`.
- **Aware range como causa.** O despejo acontece depois, com o jogador já longe.
- **`look` como prova.** `Game::look` manda o stackpos do **client** e o
  servidor descreve a pilha **dele** naquele índice — a resposta é artefato do
  próprio bug.

E estas **causaram regressão** e foram revertidas:

- apagar criatura por tempo/silêncio/repetição — três tentativas; a pior matou o
  personagem do jogador (75 remoções numa sessão, monstro vivo entre elas)
- usar shift de viewport como prova de movimento do jogador — quebrou a posição
  de todas as criaturas
- ancorar a criatura no índice citado pelo `0x6B` — fabricou fantasma
- remover de `m_walkingCreatures` no `removeThing` — pisca a cada passo

## Onde a investigação parou

O sintoma foi medido direto: **201 episódios de alvo travado, 54 minutos**, e em
**84% deles o servidor continuava movendo a criatura** — ela estava viva. Em 93%
havia `0xA3` (servidor recusando o ataque). O laço é:

```
bot → attack(W) → servidor recusa (0xA3) → client solta o alvo → bot → attack(W)
```

O **motivo** da recusa chega num `0xB4` colado ao `0xA3`, e é o que o `[RECUSA]`
registra. Sem essa frase, qualquer correção é chute — distância, caminho
bloqueado, zona de proteção e criatura inexistente pedem correções incompatíveis
entre si.

## Um aviso sobre método

Três conclusões erradas nesta investigação vieram de ler **zero como "não
acontece"** quando era **"nunca foi medido"**. O `[PILHA]` nunca dispara (exige
tile com 2+ criaturas redescrito) e o `[DELTA-B]` coletou 11 amostras em 6677
eventos. Antes de usar um contador como prova, confirme no código o que ele
mede.
