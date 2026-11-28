// Menu de pausa no formato do jogo original: o mundo aparece atras (sem o escuro e o desfoque),
// PAUSED 暂停 no alto a esquerda e a lista logo abaixo, a esquerda. O dinheiro do canto sai do menu
// (ele fica no HUD, abaixo do minimapa: placar::DesenharDinheiro). Ver docs/MODLOG.md.
#pragma once
#include <cstdint>
struct ID3D11Device;
struct ImDrawList;

namespace pausamenu {

bool Install();

// Desenho em tinta atras da lista (thread de render, overlay): a fenix do Game Log (sdcoop_ui\TATTOO_PHOENIX_000..059,
// tirada do UI.big por tools/graficos_do_jogo.py) se desenha aos poucos a 30 qps quando a pausa abre e fica no ultimo quadro.
void IniciarGrafico(ID3D11Device* dev);
// Antes da fenix: degrade preto da borda esquerda (alfa kEscuroBorda) sumindo ate kEscuroAte da largura.
void Desenhar(ImDrawList* dl, float w, float h);
// Portas: cada opcao da lista (_root.PauseMenu.mc_slot<i>) gira no eixo Y como uma porta entreaberta (kPortaAbertura);
// so a selecionada (o mouse em cima ja seleciona) fecha ate 0, rapido e suave; as outras ficam paradas.
// Teste: mouse falso no espaco da lista; as portas o ignoram (o teste confere que so a selecao gira).
void MouseDeTeste(bool ligado, double y);
// Diagnostico: no proximo quadro da pausa, grava (se valor != nullptr) e le um caminho do Flash; o resultado vai para o log.
void FlashDeTeste(const char* caminho, const char* valor);
void AjustePorta(double graus, double fov);   // calibrar ao vivo (teste pausaporta <graus> <fov>)   // ganchos da tela PauseMenu e do FrontEndPauseEffect (so no build conhecido)

struct Foto {
    bool aberto = false;          // a tela PauseMenu rodou ha menos de 300 ms
    bool aplicado = false;        // posicoes novas gravadas no Flash da tela atual
    uint64_t quadros = 0;         // quadros da tela PauseMenu
    double lista[2] = {};         // _root.PauseMenu._x/_y lidos de volta (pixels do palco 1920x1080)
    double titulo[2] = {};        // _root.mc_header.mc_inner._x/_y
    double infoY = 0;             // _root.mc_info._y (dinheiro do canto; fora da tela = escondido)
    int passesEfeito = -1;        // passes do desfoque (FrontEndPauseEffect +88) no ultimo quadro com o menu aberto
    double cchar[2] = {};         // _root.mc_cchar._x/_y (暂停)
    bool filtroLigado = false;    // o filtro de cor da pausa (FrontEndPauseEffect ligado) esta ativo
    uint32_t efeitosBloqueados = 0;   // vezes que o mod impediu o jogo de ligar o filtro
    int arteTexturas = 0;         // quadros da fenix carregados (60 = todos)
    int arteQuadro = 0;           // quadro mostrado (0..59)
    bool arteVisivel = false;     // desenhada no ultimo quadro do overlay
    float arteRet[4] = {};        // onde fica, em pixels do palco 1920x1080
    float arteOpacidade = 0;
    bool escuroVisivel = false;   // degrade escuro da esquerda desenhado no ultimo quadro do overlay
    float escuroBorda = 0;        // alfa na borda esquerda
    float escuroAte = 0;          // fim do degrade, em fracao da largura da tela
    bool portaVisivel = false;    // portas gravadas no ultimo quadro da pausa
    float portaAbertura = 0;      // giro Y da porta aberta (graus)
    float portaPerspectiva = 0;   // _root.PauseMenu._perspfov lido de volta
    int portaSel = -1;            // mSelectedSlotIndex
    float portaMaiorPasso = 0;    // maior |giro| que mudou num quadro desde que a pausa abriu
    int portaN = 0;               // opcoes visiveis (mNumVisibleSlots)
    float portaY[20] = {}, portaCentro[20] = {}, portaF[20] = {}, portaRot[20] = {};   // por opcao: _y, centro, fechada 0..1, giro gravado
};
Foto Ler();

} // namespace pausamenu
