// Nome do amigo flutuando em cima dele (e na borda da tela quando ele esta fora de vista).
#pragma once

struct ImDrawList;

namespace marcador {

void Atualizar();                                   // thread do jogo: projeta a posicao do amigo na tela
void Desenhar(ImDrawList* dl, float w, float h);    // thread de render (overlay)
void Diag();                                        // console: escreve no log a camera e as projecoes

} // namespace marcador
