#include "common.h"
#include "teste.h"
#include <atomic>

namespace teste {

namespace {
std::atomic<uint64_t> s_quebras{0};
std::atomic<bool>     s_ativo{false};
std::mutex s_mtx;
Fantoche   s_fantoche;
Npcs       s_npcs;
Portas     s_portas;
Combate    s_combate;
Mundo      s_mundo;
Marcador   s_marcador;

struct NomeQuebra { const char* nome; uint64_t bit; };
const NomeQuebra kQuebras[] = { {"pose", Q_POSE}, {"pos", Q_POS}, {"npc", Q_NPC}, {"porta", Q_PORTA}, {"golpe", Q_GOLPE}, {"dano", Q_DANO}, {"crash", Q_CRASH}, {"mundo", Q_MUNDO}, {"marcador", Q_MARCADOR}, {"versao", Q_VERSAO}, {"queda", Q_QUEDA}, {"regiao", Q_REGIAO}, {"lod", Q_LOD}, {"roupa", Q_ROUPA}, {"reacao", Q_REACAO}, {"pedestres", Q_PEDESTRES}, {"veic", Q_VEIC}, {"veicfisica", Q_VEIC_FISICA}, {"veicfantasma", Q_VEIC_FANTASMA}, {"veicaliado", Q_VEIC_ALIADO}, {"veicgarupa", Q_VEIC_GARUPA}, {"veicqueda", Q_VEIC_QUEDA}, {"veicquedafant", Q_VEIC_QUEDA_FANT}, {"veicdescer", Q_VEIC_DESCER}, {"danoveic", Q_DANO_VEIC}, {"veicesquecer", Q_VEIC_ESQUECER}, {"menuler", Q_MENU_LER}, {"menuitem", Q_MENU_ITEM}, {"menutela", Q_MENU_TELA}, {"menunome", Q_MENU_NOME}, {"anuncio", Q_ANUNCIO}, {"lobby", Q_LOBBY}, {"comecar", Q_COMECAR}, {"menutempo", Q_MENU_TEMPO}, {"saveporcima", Q_SAVE_PORCIMA}, {"savecrc", Q_SAVE_CRC}, {"savecinza", Q_SAVE_CINZA}, {"hostsaiu", Q_HOST_SAIU}, {"andamento", Q_ANDAMENTO}, {"minisave", Q_MINI_SAVE}, {"voltamenu", Q_VOLTA_MENU}, {"voltarapido", Q_VOLTA_RAPIDO}, {"cliquefora", Q_CLIQUE_FORA}, {"placarinfo", Q_PLACAR_INFO}, {"placartrava", Q_PLACAR_TRAVA}, {"placartextura", Q_PLACAR_TEXTURA}, {"placarsoltar", Q_PLACAR_SOLTAR}, {"mapam", Q_MAPA_M}, {"placaranim", Q_PLACAR_ANIM}, {"dinheirohud", Q_DINHEIRO_HUD}, {"pausalayout", Q_PAUSA_LAYOUT}, {"pausaefeito", Q_PAUSA_EFEITO}, {"pronto", Q_PRONTO}, {"escolha", Q_ESCOLHA}, {"telacoop", Q_TELACOOP}, {"joinip", Q_JOIN_IP}, {"slotsave", Q_SLOT_SAVE}, {"painelpisca", Q_PAINEL_PISCA}, {"fundo", Q_FUNDO}, {"pausaarte", Q_PAUSA_ARTE}, {"pausaescuro", Q_PAUSA_ESCURO}, {"pausaporta", Q_PAUSA_PORTA} };
} // namespace

void SetAtivo(bool ativo) { s_ativo = ativo; }
bool Ativo() { return s_ativo.load(); }

bool Quebrado(uint64_t q) { return (s_quebras.load() & q) != 0; }
uint64_t Quebras() { return s_quebras.load(); }

bool Quebrar(const char* nome, bool ligar)
{
    if (!_stricmp(nome, "nada") || !_stricmp(nome, "tudo")) {
        s_quebras = 0;
        Log("[teste] nenhuma quebra ligada.");
        return true;
    }
    for (const auto& k : kQuebras) {
        if (_stricmp(nome, k.nome)) continue;
        if (ligar) s_quebras |= k.bit; else s_quebras &= ~k.bit;
        Log("[teste] quebra '%s' %s (so para testar o teste).", k.nome, ligar ? "LIGADA" : "desligada");
        return true;
    }
    return false;
}

const char* NomesQuebras() { return "pose pos npc porta golpe dano crash mundo marcador versao queda regiao lod roupa reacao pedestres veic veicfisica"; }

void PublicarFantoche(const Fantoche& f) { std::lock_guard<std::mutex> lk(s_mtx); s_fantoche = f; }
void PublicarNpcs(Npcs&& n)              { std::lock_guard<std::mutex> lk(s_mtx); s_npcs = std::move(n); }
void PublicarPortas(Portas&& p)          { std::lock_guard<std::mutex> lk(s_mtx); s_portas = std::move(p); }
Fantoche LerFantoche() { std::lock_guard<std::mutex> lk(s_mtx); return s_fantoche; }
Npcs     LerNpcs()     { std::lock_guard<std::mutex> lk(s_mtx); return s_npcs; }
Portas   LerPortas()   { std::lock_guard<std::mutex> lk(s_mtx); return s_portas; }
void PublicarCombate(const Combate& c) { std::lock_guard<std::mutex> lk(s_mtx); s_combate = c; }
Combate  LerCombate()  { std::lock_guard<std::mutex> lk(s_mtx); return s_combate; }
void PublicarMundo(const Mundo& m) { std::lock_guard<std::mutex> lk(s_mtx); s_mundo = m; }
Mundo    LerMundo()    { std::lock_guard<std::mutex> lk(s_mtx); return s_mundo; }
void PublicarMarcador(const Marcador& m) { std::lock_guard<std::mutex> lk(s_mtx); s_marcador = m; }
Marcador LerMarcador() { std::lock_guard<std::mutex> lk(s_mtx); return s_marcador; }

} // namespace teste
