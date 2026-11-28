# Instala o mod: copia build\dinput8.dll para a pasta do jogo.
# Uso:  powershell -ExecutionPolicy Bypass -File install.ps1 [-GameDir "<pasta do sdhdship.exe>"]
param(
    [string]$GameDir = 'C:\Program Files (x86)\Steam\steamapps\common\SleepingDogsDefinitiveEdition'
)
$ErrorActionPreference = 'Stop'
$dll = Join-Path $PSScriptRoot 'build\dinput8.dll'
if (-not (Test-Path (Join-Path $GameDir 'sdhdship.exe'))) { throw "sdhdship.exe nao encontrado em $GameDir" }
if (-not (Test-Path $dll)) { throw "Compile primeiro (build.ps1)." }

$target = Join-Path $GameDir 'dinput8.dll'
if (Test-Path $target) {
    $ver = (Get-Item $target).VersionInfo.FileDescription
    $isOurs = (Select-String -Path $target -Pattern 'sdcoop' -SimpleMatch -Quiet)
    if (-not $isOurs) {
        Copy-Item $target "$target.antes_do_sdcoop" -Force
        Write-Host "Ja havia uma dinput8.dll (outro mod?). Backup: dinput8.dll.antes_do_sdcoop"
    }
}
Copy-Item $dll $target -Force
Write-Host "Instalado em $target"
