// Tela CO-OP MODE (abas LOBBY / OPTIONS / INVITE FRIENDS / FRIEND LIST), desenhada pelo overlay (ImGui) com as
// fontes e os icones do jogo por cima da Options_Game do mod. Ver docs/superpowers/specs/2026-11-27-tela-coop-design.md.
#pragma once
#include <string>
#include <vector>

struct ImDrawList;
struct ImGuiIO;
struct ID3D11Device;
struct ImFont;

namespace painel {

// overlay: fontes (antes do 1o quadro) e o device para a miniatura.
void IniciarFontes(ImGuiIO& io, float alturaTela);
void IniciarGrafico(ID3D11Device* dev);
// Fontes do jogo (DIN Condensed e Proxima Nova), para o placar. Podem ser nullptr.
void Fontes(ImFont*& titulo, ImFont*& texto);

void Abrir();       // escolheu CO-OP MODE no menu principal: aba LOBBY e, sem rede, abre a sala (quem abre e o HOST)
void Fechar();      // fecha a tela sem sair da sala (o jogo vai carregar, ou o menu principal sumiu)
bool Aberto();

void Desenhar(ImDrawList* dl, float w, float h);   // thread de render
// Janela do jogo: true = a mensagem foi do painel (nao vai para o jogo).
bool Entrada(unsigned msg, unsigned long long w, long long l);
void TickRede();    // thread de render, antes do net::Tick

// Console / ponte ("menu ...")
void Linha(int i);
void Aceitar();
void Voltar();
void Nome(const char* texto);
void Digitar(const char* texto);
void Aba(int i);                       // 0 LOBBY, 1 OPTIONS, 2 INVITE FRIENDS, 3 FRIEND LIST
void SairSala();                       // sai da sala e fecha a tela (LEAVE LOBBY, Esc na aba LOBBY)
void DefinirPersonagem(const char* nome);   // "JACKIE_MA" (teste)
// Caixa no painel (some em 12 s). lista = o host saiu: vai para FRIEND LIST e este jogo abre a propria sala.
void Avisar(const char* texto, bool irParaLista);

struct Jogador { std::string nome; bool host = false, pronto = false; int ping = 0; };
struct Foto {
    bool aberto = false;
    std::string titulo;                 // CO-OP MODE
    std::string aba;                    // LOBBY, OPTIONS, INVITE FRIENDS, FRIEND LIST
    std::vector<std::string> linhas;    // "SAVE: AUTOSAVE", "START GAME", "LEAVE LOBBY", "NAME: X", ...
    bool lista = false;                 // aba FRIEND LIST
    std::vector<std::string> partidas;  // "TESTE1'S SESSION — LOBBY (1/2)" ou "NO GAMES FOUND"
    bool editando = false;
    std::string ultimaOp;
    bool anunciando = false;
    bool lobby = false;
    std::string sessao, jogadores, historia;
    std::vector<std::string> vagas;     // "Teste1 — HOST", "EMPTY SLOT"
    std::vector<Jogador> jogadoresLista;   // lista PLAYERS (host primeiro)
    int coroa = -1;                     // linha da coroa (host) na lista PLAYERS
    std::string botao;                  // START GAME (host) ou READY / NOT READY (convidado)
    std::string saveTexto, personagem;  // AUTOSAVE / SLOT n / NEW CAMPAIGN; personagem deste jogo
    float retPainel[4] = {}, retBotoes[2][4] = {};   // retangulos na tela, 0..1
    float alfa = 0;                     // opacidade do ultimo desenho (0 antes da tela do jogo abrir)
    float fundoPainel = 0;              // alfa do fundo do painel e das abas (a arte do menu aparece atras)
    std::string aviso;
    float progresso = -1;               // download do save (sala::Progresso)
    bool barraVisivel = false;          // a barrinha esta desenhada na linha do convidado
    bool podeComecar = true;            // START GAME liberado
};
Foto Ler();

} // namespace painel
