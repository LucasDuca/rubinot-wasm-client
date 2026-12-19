# subir_tudo.ps1 -- sobe TUDO que o client web precisa, numa tacada so.
#
# Antes eram dois passos separados e faceis de esquecer pela metade:
#   1) exitlag_multi.ps1 -N 6   (os tuneis, um por instancia do client)
#   2) node cellenium-local-proxy.js  (serve o client e faz a ponte WS<->TCP)
#
# A ORDEM IMPORTA: o proxy le as instancias do tunel na hora de rotear. Se ele
# subir antes, as portas do tunel ainda nao existem e o checkbox de proxy fica
# sem instancia mapeada -- o sintoma e "connection lost" ao escolher o
# personagem, que ja custou uma sessao inteira de investigacao.
#
# Uso:  .\subir_tudo.ps1              (sobe 6 tuneis + proxy)
#       .\subir_tudo.ps1 -N 3         (sobe 3 tuneis + proxy)
#       .\subir_tudo.ps1 -Parar       (derruba tudo)
#       .\subir_tudo.ps1 -Status      (so mostra o que esta no ar)

param(
    [int]$N = 6,
    [switch]$Parar,
    [switch]$Status
)

$ErrorActionPreference = "Continue"
$Dev       = "C:\dev"
$Exitlag   = Join-Path $Dev "exitlag_multi.ps1"
$ProxyJs   = "cellenium-local-proxy.js"
$NodeExe   = "C:\Program Files\nodejs\node.exe"
$Portas    = @(8778, 8779, 8780)

function ProxyProcs {
    Get-CimInstance Win32_Process -Filter "Name='node.exe'" |
        Where-Object { $_.CommandLine -like "*cellenium-local-proxy*" }
}

function MostrarStatus {
    Write-Host ""
    Write-Host "=== tuneis ===" -ForegroundColor Cyan
    $t = Get-Process -Name "exitlag_*" -ErrorAction SilentlyContinue
    if ($t) { $t | ForEach-Object { "  {0,-14} PID {1}" -f $_.ProcessName, $_.Id | Write-Host } }
    else    { Write-Host "  nenhum" -ForegroundColor Yellow }

    Write-Host "=== proxy ===" -ForegroundColor Cyan
    $p = ProxyProcs
    if ($p) { $p | ForEach-Object { "  node PID {0}" -f $_.ProcessId | Write-Host } }
    else    { Write-Host "  fora" -ForegroundColor Yellow }

    Write-Host "=== portas ===" -ForegroundColor Cyan
    foreach ($porta in $Portas) {
        $ok = Get-NetTCPConnection -State Listen -LocalPort $porta -ErrorAction SilentlyContinue
        if ($ok) { Write-Host ("  {0}  ouvindo   http://localhost:{0}/" -f $porta) -ForegroundColor Green }
        else     { Write-Host ("  {0}  FORA" -f $porta) -ForegroundColor Red }
    }
    Write-Host ""
}

if ($Status) { MostrarStatus; return }

if ($Parar) {
    Write-Host "derrubando o proxy..." -ForegroundColor Yellow
    foreach ($p in ProxyProcs) {
        try { Stop-Process -Id $p.ProcessId -Force -ErrorAction Stop; Write-Host ("  parado PID " + $p.ProcessId) }
        catch { Write-Host ("  FALHOU PID " + $p.ProcessId + ": " + $_.Exception.Message) -ForegroundColor Red }
    }
    Write-Host "derrubando os tuneis..." -ForegroundColor Yellow
    powershell -NoProfile -ExecutionPolicy Bypass -File $Exitlag -Parar
    MostrarStatus
    return
}

# ---------------------------------------------------------------- 1) tuneis
Write-Host ("subindo " + $N + " tuneis do ExitLag...") -ForegroundColor Cyan
powershell -NoProfile -ExecutionPolicy Bypass -File $Exitlag -N $N

# Espera as instancias aparecerem antes de soltar o proxy. Sem isto o proxy
# nasce sem enxergar tunel nenhum.
$limite = 20
for ($i = 0; $i -lt $limite; $i++) {
    $vivos = @(Get-Process -Name "exitlag_*" -ErrorAction SilentlyContinue).Count
    if ($vivos -ge $N) { break }
    Start-Sleep -Milliseconds 500
}
$vivos = @(Get-Process -Name "exitlag_*" -ErrorAction SilentlyContinue).Count
Write-Host ("  tuneis no ar: " + $vivos + " de " + $N)

# ---------------------------------------------------------------- 2) proxy
$jaTem = ProxyProcs
if ($jaTem) {
    Write-Host "proxy ja estava rodando, reiniciando para pegar o codigo atual..." -ForegroundColor Yellow
    foreach ($p in $jaTem) { try { Stop-Process -Id $p.ProcessId -Force -ErrorAction Stop } catch {} }
    Start-Sleep -Seconds 1
}

Write-Host "subindo o proxy..." -ForegroundColor Cyan
Start-Process -FilePath $NodeExe -ArgumentList $ProxyJs -WorkingDirectory $Dev -WindowStyle Hidden

# Espera de verdade a porta responder, em vez de dormir um tempo fixo e torcer.
$pronto = $false
for ($i = 0; $i -lt 30; $i++) {
    Start-Sleep -Milliseconds 400
    if (Get-NetTCPConnection -State Listen -LocalPort $Portas[0] -ErrorAction SilentlyContinue) { $pronto = $true; break }
}
if (-not $pronto) { Write-Host "  o proxy nao abriu a porta a tempo -- veja se ha erro no node" -ForegroundColor Red }

MostrarStatus
Write-Host "pronto. abra http://localhost:8778/ (ou 8779 / 8780)" -ForegroundColor Green
