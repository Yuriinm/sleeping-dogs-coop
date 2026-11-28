# Compila build\dinput8.dll (x64, Release).
# Uso:  powershell -ExecutionPolicy Bypass -File build.ps1
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$vcvars = 'C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) {
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    $vs = & $vswhere -latest -products * -property installationPath
    $vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
}

# Importa as variaveis do vcvars64 para esta sessao (o "&" no caminho do projeto quebra cmd /c).
$envDump = cmd /c "`"$vcvars`" >nul && set"
foreach ($line in $envDump) {
    if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($matches[1], $matches[2]) }
}

# Caminhos relativos: o "&" e os espacos do caminho completo quebram o link.exe.
Set-Location $root
$tp  = 'third_party'
$src = 'src'
$out = 'build'
$obj = 'build\obj'
New-Item -ItemType Directory -Force $obj | Out-Null

$sources = @(
    "$src\dllmain.cpp", "$src\log.cpp", "$src\config.cpp", "$src\game.cpp",
    "$src\net.cpp", "$src\overlay.cpp", "$src\pausa.cpp", "$src\fantoche.cpp", "$src\npc.cpp", "$src\obj.cpp",
    "$src\teste.cpp", "$src\ponte.cpp", "$src\combate.cpp", "$src\crash.cpp", "$src\mundo.cpp", "$src\marcador.cpp", "$src\caos.cpp", "$src\veiculo.cpp", "$src\menu.cpp", "$src\scaleform.cpp", "$src\descoberta.cpp", "$src\painel.cpp", "$src\sala.cpp", "$src\saves.cpp", "$src\placar.cpp", "$src\pausamenu.cpp", "$src\telacoop.cpp", "$src\enet_win32_caos.c",
    "$tp\minhook\src\buffer.c", "$tp\minhook\src\hook.c", "$tp\minhook\src\trampoline.c",
    "$tp\minhook\src\hde\hde64.c",
    "$tp\imgui\imgui.cpp", "$tp\imgui\imgui_draw.cpp", "$tp\imgui\imgui_tables.cpp",
    "$tp\imgui\imgui_widgets.cpp",
    "$tp\imgui\backends\imgui_impl_win32.cpp", "$tp\imgui\backends\imgui_impl_dx11.cpp",
    "$tp\enet\callbacks.c", "$tp\enet\compress.c", "$tp\enet\host.c", "$tp\enet\list.c",
    "$tp\enet\packet.c", "$tp\enet\peer.c", "$tp\enet\protocol.c"
)

$clArgs = @(
    '/nologo', '/LD', '/O2', '/MT', '/EHsc', '/utf-8', '/W3', '/std:c++17', '/Zi',
    '/DWIN32_LEAN_AND_MEAN', '/DNOMINMAX', '/D_WINSOCK_DEPRECATED_NO_WARNINGS',
    "/I$src", "/I$tp\minhook\include", "/I$tp\imgui", "/I$tp\imgui\backends", "/I$tp\enet\include", "/I$tp\coopbridge", "/I$tp",
    "/Fo$obj\", "/Fd$obj\vc.pdb", "/Fe$out\dinput8.dll"
) + $sources + @(
    '/link', "/DEF:$src\exports.def", '/DEBUG', "/PDB:$out\dinput8.pdb",
    'd3d11.lib', 'dxgi.lib', 'ws2_32.lib', 'winmm.lib', 'bcrypt.lib', 'user32.lib', 'gdi32.lib'
)

& cl.exe @clArgs
if ($LASTEXITCODE -ne 0) { Write-Host "FALHOU (codigo $LASTEXITCODE)"; exit $LASTEXITCODE }
Write-Host "OK: $out\dinput8.dll"

# Ferramenta de teste de rede (finge ser o amigo).
$probeObj = 'build\obj_probe'
New-Item -ItemType Directory -Force $probeObj | Out-Null
# netprobe usa o win32.c original (sem o simulador de rede ruim do mod).
$enetSrc = @($sources | Where-Object { $_ -like "$tp\enet\*" }) + "$tp\enet\win32.c"
& cl.exe /nologo /O2 /MT /EHsc /utf-8 /W3 /std:c++17 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_WINSOCK_DEPRECATED_NO_WARNINGS `
    "/I$tp\enet\include" "/Fo$probeObj\" "/Fe$out\netprobe.exe" tools\netprobe.cpp @enetSrc `
    /link ws2_32.lib winmm.lib
if ($LASTEXITCODE -ne 0) { Write-Host "FALHOU netprobe (codigo $LASTEXITCODE)"; exit $LASTEXITCODE }
Write-Host "OK: $out\netprobe.exe"

# Gerador do instalador: tira texturas e fontes do UI.big de quem instala (o mod nao distribui arquivos do jogo).
$gerObj = 'build\obj_gerar'
New-Item -ItemType Directory -Force $gerObj | Out-Null
& cl.exe /nologo /O2 /MT /EHsc /utf-8 /W3 /std:c++17 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS `
    "/Fo$gerObj\" "/Fe$out\sdcoop_gerar.exe" tools\gerador\sdcoop_gerar.cpp /link kernel32.lib
if ($LASTEXITCODE -ne 0) { Write-Host "FALHOU sdcoop_gerar (codigo $LASTEXITCODE)"; exit $LASTEXITCODE }
Write-Host "OK: $out\sdcoop_gerar.exe"
