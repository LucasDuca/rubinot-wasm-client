# exitlag_multi.ps1 -- sobe N instancias do SDK da ExitLag, cada uma com nome de
# executavel proprio e data-dir proprio.
#
# POR QUE COPIAR O EXECUTAVEL: as regras do Proxifier casam por NOME DE PROCESSO.
# Duas instancias do mesmo exitlagsdk.exe cairiam na mesma regra e sairiam pelo
# mesmo proxy -- que e exatamente o que queremos evitar. Com exitlag_1.exe,
# exitlag_2.exe, ... da para criar uma regra por instancia e um IP por client.
#
# O --data-dir separado tambem e obrigatorio: instancias compartilhando o mesmo
# diretorio brigam pelo estado e uma derruba a outra.
#
# Uso:   .\exitlag_multi.ps1 -N 3          (sobe 3 instancias)
#        .\exitlag_multi.ps1 -Parar        (encerra todas)
#        .\exitlag_multi.ps1 -Listar       (mostra instancia -> porta local)

param(
    [int]$N = 2,
    [string]$ApiKey = $(if ($env:EXITLAG_APIKEY) { $env:EXITLAG_APIKEY } else { "cc697e10-2ebb-41bf-8028-a56302c54c40" }),
    [switch]$Parar,
    [switch]$Listar
)

$SdkDir  = if ($env:EXITLAG_SDK_DIR) { $env:EXITLAG_SDK_DIR } else { "C:\Program Files (x86)\RubinOT 2.0\bin\exitlag-sdk" }
$SdkExe  = Join-Path $SdkDir "bin\x86_x64\exitlagsdk.exe"
$SdkDll  = Join-Path $SdkDir "lib\x86_64\exitlag.dll"
$Base    = if ($env:EXITLAG_MULTI_DIR) { $env:EXITLAG_MULTI_DIR } else { "C:\dev\exitlag-multi" }

function Mostrar {
    Write-Host ""
    Write-Host "instancia          PID     porta local (o proxy usa esta)" -ForegroundColor Cyan
    Write-Host "-----------------  ------  ------------------------------"
    Get-Process -Name "exitlag_*", "exitlagsdk" -ErrorAction SilentlyContinue | ForEach-Object {
        $proc = $_
        $portas = Get-NetTCPConnection -State Listen -ErrorAction SilentlyContinue |
                  Where-Object { $_.OwningProcess -eq $proc.Id -and $_.LocalAddress -eq "127.0.0.1" } |
                  Select-Object -ExpandProperty LocalPort
        $p = if ($portas) { $portas -join ", " } else { "(ainda subindo)" }
        "{0,-17}  {1,-6}  {2}" -f $proc.ProcessName, $proc.Id, $p | Write-Host
    }
    Write-Host ""
}

if ($Listar) { Mostrar; exit }

if ($Parar) {
    Get-Process -Name "exitlag_*" -ErrorAction SilentlyContinue | ForEach-Object {
        Write-Host "encerrando $($_.ProcessName) (PID $($_.Id))"
        Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue
    }
    Write-Host "instancias extras encerradas (a original exitlagsdk.exe foi mantida)"
    exit
}

if (-not (Test-Path $SdkExe)) { Write-Error "SDK nao encontrado em $SdkExe"; exit 1 }
New-Item -ItemType Directory -Force -Path $Base | Out-Null

for ($i = 1; $i -le $N; $i++) {
    $exe  = Join-Path $Base "exitlag_$i.exe"
    $data = Join-Path $Base "data_$i"
    New-Item -ItemType Directory -Force -Path $data | Out-Null
    if (-not (Test-Path $exe)) { Copy-Item $SdkExe $exe -Force }

    # Ja esta rodando? Nao sobe duplicado.
    if (Get-Process -Name "exitlag_$i" -ErrorAction SilentlyContinue) {
        Write-Host "exitlag_$i ja esta rodando -- pulando" -ForegroundColor Yellow
        continue
    }
    Start-Process -FilePath $exe `
        -ArgumentList @("--dll", "`"$SdkDll`"", "--apikey", $ApiKey, "--mode", "hook", "--data-dir", "`"$data`"") `
        -WindowStyle Hidden
    Write-Host "subiu exitlag_$i (data-dir: $data)" -ForegroundColor Green
}

Write-Host "`naguardando os listeners abrirem..." -ForegroundColor DarkGray
Start-Sleep -Seconds 8
Mostrar
Write-Host "Proximo passo: no Proxifier, crie UMA regra por instancia:" -ForegroundColor Cyan
Write-Host "  Applications : exitlag_1.exe      -> proxy 1"
Write-Host "  Applications : exitlag_2.exe      -> proxy 2"
Write-Host "  Target hosts : 124.198.145.54; 172.233.27.242"
Write-Host "  E deixe a regra 'Localhost' como Direct, ACIMA das suas."
