#pragma once
namespace overlay {
// Instala os hooks do D3D11 (Present/ResizeBuffers). O console aparece no primeiro frame.
bool Install();
// Roda uma linha do console (thread do Present: a ponte dos testes chama no Pump).
void Executar(const char* linha);
// Grava sdcoop_print_N.bmp no fim deste quadro.
void PedirPrint();
// O console (F8) esta aberto.
bool ConsoleAberto();
// Para os testes: manda para a janela do jogo `apagar` Backspaces, o texto como WM_CHAR e, se `enter`, um Enter.
void MandarTexto(const char* texto, int apagar, bool enter);
}
