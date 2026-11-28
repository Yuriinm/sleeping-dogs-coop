// Tela CO-OP MODE de verdade: o mod empilha a Options_Game do jogo (como as telas de Audio e Video), esconde a
// lista, a moldura e o selo dela, troca o titulo, e o painel (painel.cpp) desenha o lobby por cima.
// Ver docs/superpowers/specs/2026-11-27-tela-coop-design.md e docs/MODLOG.md "Tela CO-OP MODE".
#pragma once

namespace telacoop {

bool Install();

void  Abrir();      // thread do jogo (escolheu CO-OP MODE): empilha a Options_Game
void  Fechar();     // qualquer thread: manda Voltar a tela no proximo quadro, como o Esc (o painel fecha junto)
bool  Aberta();     // a tela do mod existe
bool  Abrindo();    // pedida e ainda nao aberta (o jogo carrega a tela em segundo plano)
float Entrada();    // 0..1: a animacao de entrada da tela (alfa da lista nativa)

struct Foto {
    bool  aberta = false;
    bool  escondidos = false;   // lista, moldura e selo nativos invisiveis
    bool  movidos = false;      // titulo CO-OP MODE e barra de ajuda (BACK) no lugar da referencia
    float entrada = 0;
};
Foto Ler();

} // namespace telacoop
