// Menu sem pausa: o menu (Esc), o mapa, os upgrades e o social abrem sem congelar o mundo.
#pragma once

namespace pausa {

// Instala os hooks (so no build conhecido). Chamar depois do MH_Initialize.
bool Install();
// Chamar a cada frame (diagnostico da camera).
void Tick();
// true enquanto um menu esta aberto sem pausar o jogo.
bool MenuOpen();

} // namespace pausa
