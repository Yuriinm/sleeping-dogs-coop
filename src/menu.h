// Menu principal do jogo (UIHKScreenMainMenu + UIPropertySetMenuMainNav). Ver docs/MODLOG.md "Menu principal: RE".
// O item CO-OP MODE abre os paineis do painel.cpp.
#pragma once
#include <string>
#include <vector>

namespace menu {

bool Install();     // ganchos da tela do menu principal e da lista de itens
void Atualizar();   // thread do jogo, no mapa (update do fantoche): pedidos do console que rodam fora do menu
void Comando(int n, const char* a1, const char* a2);   // console "menu ..."
void TickRede();    // thread de render, antes do net::Tick (painel: hospedar, conectar, sair da sala)
bool NaTelaDoMenu();               // a tela do menu principal existe
const char* Traduzir(const char* chave);   // tradutor do jogo (chave sem "$"); devolve a chave se nao achar
void CarregarJogo(); // qualquer thread: no proximo tick da tela, escolhe Continue (ou MAIN STORY sem save), como o Enter
// Como o CarregarJogo, mas com o save escolhido na sala: 1..4 GameSlot, 5 autosave (o Continue carrega esse pelo
// gancho no 0x4A2190), 0 = NEW CAMPAIGN (item MAIN STORY). Slot invalido: o mais recente.
void CarregarSlot(int slot);
void RecarregarSaves(); // qualquer thread: o jogo rele os cabecalhos dos saves (o Continue passa a ver um save novo)

struct Foto {
    bool tela = false;              // a tela UIHKScreenMainMenu existe
    bool noMenuPrincipal = false;   // tela existe e a lista ja foi montada
    int estado = -1;                // UIHKScreenMainMenu +672 (1 = menu ativo)
    int modo = -1;                  // menu +112: 0 principal, 1 submenu, 2 entrando/saindo
    int quadrosNoJogo = 0;          // updates do jogo (no mapa) desde que o menu principal abriu pela ultima vez
    std::string ultimaOp;           // ultima operacao do painel (coop_host, coop_join, coop_opcoes, coop_nome, coop_conectar)
    std::vector<std::string> itens;   // chaves dos itens na ordem (ex.: "$PAUSE_CONTINUE_GAME"; o nosso e "COOP")
    std::vector<std::string> textos;  // o texto que o jogo mandou para o AddItem (ja traduzido; o nosso e "CO-OP MODE")
    int selecionado = -1;
    bool telaCoop = false;            // o painel CO-OP MODE esta aberto
    std::vector<std::string> subitens;  // linhas da pagina do painel
    std::string titulo;                 // titulo da pagina (CO-OP MODE, JOIN GAME, OPTIONS)
    bool editandoNome = false;
    std::string nome;                   // g_cfg.playerName
    bool anunciando = false;            // HOST GAME ligou o anuncio
    bool telaLista = false;             // pagina JOIN GAME
    std::vector<std::string> partidas;  // "TESTE1'S SESSION — LOBBY (1/2)" ou "NO GAMES FOUND"
    bool lobby = false;                 // painel YOUR LOBBY
    std::string lobbySessao, lobbyJogadores, lobbyHistoria;
    std::vector<std::string> lobbyVagas;
    std::string aviso;                  // caixa do painel (THE HOST LEFT THE LOBBY, ...)
    float progresso = -1;               // download do save na sala (0..1) ou -1
    bool barraVisivel = false, podeComecar = true;
    int saveFalhas = 0, saveSlot = 0;   // convidado: downloads recusados; slot gravado (0 = nenhum)
    bool pronto = false;                // convidado: READY
    bool prontoRemoto = false;          // host: o convidado esta READY
    int escolha = -1;                   // save escolhido pelo host (1..5; 0 NEW CAMPAIGN; -1 fora de sala)
    std::string historiaEscolhida;      // titulo do save escolhido ou "NEW CAMPAIGN"
    int saveContinuar = -2;
    bool telaRealAberta = false, telaRealEscondidos = false;   // tela CO-OP MODE (Options_Game do mod)
    float telaRealEntrada = 0;
    bool telaRealMovidos = false;
    int slotCarregado = -1;             // slot que o ultimo START GAME carregou (1..5; 0 NEW CAMPAIGN; -1 nenhum)             // indice que o Continue carrega (GameSaveLoad 0x4A2190): 0..3 slot, 4 autosave, -1 nenhum
};
Foto LerParaTeste();
void Diag();        // console "menu diag": escreve a Foto no log

} // namespace menu
