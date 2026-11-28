# Remove o mod da pasta do jogo (e devolve a dinput8.dll antiga, se havia).
param(
    [string]$GameDir = 'C:\Program Files (x86)\Steam\steamapps\common\SleepingDogsDefinitiveEdition'
)
$target = Join-Path $GameDir 'dinput8.dll'
if (Test-Path $target) { Remove-Item $target -Force; Write-Host "Removido: $target" }
if (Test-Path "$target.antes_do_sdcoop") {
    Move-Item "$target.antes_do_sdcoop" $target -Force
    Write-Host "dinput8.dll antiga restaurada."
}
Write-Host "Os arquivos sdcoop.ini, sdcoop.log e sdcoop_imgui.ini podem ser apagados a mao, se quiser."
