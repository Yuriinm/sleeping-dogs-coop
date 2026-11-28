# Cria o instalador: build\instalador\SleepingDogsCoop_Instalador_v<versao>.exe (precisa do Inno Setup 6).
# Rode antes o build.ps1 (gera build\dinput8.dll e build\sdcoop_gerar.exe).
# Uso:  powershell -ExecutionPolicy Bypass -File instalador\criar_instalador.ps1
$ErrorActionPreference = 'Stop'
$raiz = Split-Path $PSScriptRoot -Parent
Set-Location $raiz

$versao = (Select-String -Path 'src\common.h' -Pattern '#define SDCOOP_VERSION "([^"]+)"').Matches[0].Groups[1].Value
foreach ($f in 'build\dinput8.dll', 'build\sdcoop_gerar.exe') {
    if (-not (Test-Path $f)) { Write-Host "FALHOU: falta $f (rode build.ps1)"; exit 1 }
}

$iscc = @(
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
    "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { Write-Host 'FALHOU: Inno Setup 6 nao encontrado (instale: winget install JRSoftware.InnoSetup)'; exit 1 }

& powershell.exe -NoProfile -ExecutionPolicy Bypass -File "$PSScriptRoot\imagens.ps1"
if ($LASTEXITCODE -ne 0) { Write-Host 'FALHOU: imagens'; exit 1 }

& $iscc /Q "/DAppVersao=$versao" 'instalador\sdcoop.iss'
if ($LASTEXITCODE -ne 0) { Write-Host "FALHOU: ISCC (codigo $LASTEXITCODE)"; exit $LASTEXITCODE }

$exe = "build\instalador\SleepingDogsCoop_Instalador_v$versao.exe"
$hash = (Get-FileHash $exe -Algorithm SHA256).Hash.ToLower()
"$hash  $(Split-Path $exe -Leaf)" | Set-Content -Encoding ascii "$exe.sha256"
Write-Host "OK: $exe"
Write-Host "SHA-256: $hash"
