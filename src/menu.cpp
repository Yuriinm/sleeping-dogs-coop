// Menu principal: item CO-OP MODE que abre os paineis CO-OP MODE e YOUR LOBBY (painel.cpp).
//
// Como o jogo monta o menu (ver docs/MODLOG.md "Menu principal: RE"):
//   UIHKScreenMainMenu::vf1 (0x632A20) inicia o UIPropertySetMenuMainNav que fica em tela+200
//   com o propertyset "UI-MainMenu" e o movieclip "MainMenu".
//   Popular (0x6392D0) le a lista "items" e chama o AddItem (vf7, 0x61DEF0) com o texto ja traduzido.
//   Escolher um item: vf2 le gSelectedItem e chama o despachante (0x620A50). Se ele devolve 0, o vf2
//   enche o submenu (0x639690), da Refresh e EnterSubMenu (vf16).
// O mod poe "CO-OP MODE" logo depois do Continuar (no AddItem). Escolher o item abre o painel do overlay
// (o despachante devolve 1: o menu nativo fica parado, com o item aceso, por tras do painel).
// Redesign de 2026-11-26: a tela Options_Game trocada (Tarefas 1-3) saiu; ver o spec do menu COOP.
#include "common.h"
#include "game.h"
#include "menu.h"
#include "painel.h"
#include "sala.h"
#include "telacoop.h"
#include "scaleform.h"
#include "net.h"
#include "teste.h"
#include "saves.h"
#include "fantoche.h"
#include "MinHook.h"
#include <mutex>
#include <atomic>
#include <cstring>

namespace {

namespace rva {
constexpr uintptr_t Tela_Iniciar   = 0x632A20;  // void UIHKScreenMainMenu::vf1(tela, ?)
constexpr uintptr_t Tela_Tick      = 0x63DF20;  // __int64 UIHKScreenMainMenu::vf3(tela, float dt): todo quadro
constexpr uintptr_t Tela_Destruir  = 0x5CB480;  // UIHKScreenMainMenu::~UIHKScreenMainMenu(tela)
constexpr uintptr_t Menu_Popular   = 0x6392D0;  // u32 UIPropertySetMenu::Popular(menu, qPropertySet*) -> itens adicionados
constexpr uintptr_t Menu_AddItem   = 0x61DEF0;  // void UIPropertySetMenu::vf7 AddItem(menu, const char* texto, bool ligado)
constexpr uintptr_t Menu_Despachar = 0x620A50;  // bool UIPropertySetMenu::Despachar(menu, set, caption, subcaption)
constexpr uintptr_t Menu_EncherSub = 0x639690;  // void UIPropertySetMenu::EncherSubmenu(menu, set, caption) (sem gancho)
constexpr uintptr_t Menu_Refresh   = 0x5DEC00;  // void UIPropertySetMenu::Refresh(menu, tela)
constexpr uintptr_t PS_GetString   = 0x1E9BA0;  // const char* qPropertySet::Get<string>(set, const qSymbol*, int profundidade)
constexpr uintptr_t PS_GetList     = 0x1E9ED0;  // qPropertyList* qPropertySet::Get<list>(set, const qSymbol*, int)
constexpr uintptr_t PL_ValuePtr    = 0x1F89E0;  // int64* qPropertyList::GetValuePtr(list, int tipo, u32 i); set = p + *p
constexpr uintptr_t Str_Contem     = 0x18B420;  // const char* contem(texto, parte) (o filtro do "Debug")
constexpr uintptr_t Str_Hash       = 0x18BB00;  // u32 hash(texto, -1): chave do tradutor e das mensagens
constexpr uintptr_t qString_Set    = 0x17CA30;  // void qString::Set(qString*, const char*)
constexpr uintptr_t UI_Flow        = 0x5C1990;  // UIFlow* instancia
constexpr uintptr_t UI_QueuePush   = 0x5C1AF0;  // double UIFlow::QueueLoadAndPush(flow, const char* tela, 0)
constexpr uintptr_t UI_QuitGame    = 0x5FF1C0;  // void UFG::UI::QuitGame(const char* tela = "MainMenu"): volta ao menu
constexpr uintptr_t ScreenMgr      = 0x249C1C0; // UIScreenManager*; +384 = UIGfxTranslator* (vf +40 = traduzir(hash))
constexpr uintptr_t Sym_Items      = 0x2432E14; // qSymbol "items"
constexpr uintptr_t Sym_Caption    = 0x2431940; // qSymbol "caption"
constexpr uintptr_t Sym_Platform   = 0x2432C68; // qSymbol "platform"
constexpr uintptr_t GSL_Instancia  = 0x4AB760;  // UFG::GameSaveLoad* instancia
constexpr uintptr_t GSL_LimparCab  = 0x497DD0;  // void GameSaveLoad::ClearGameSlotHeaderInfo(gsl)
constexpr uintptr_t GSL_LerCab     = 0x4AD720;  // bool GameSaveLoad::(ler os cabecalhos dos 8 slots)(gsl): o que o vf1 do menu chama
constexpr uintptr_t GSL_Pronto     = 0x4ACBF0;  // bool GameSaveLoad::(sem operacao)(gsl): gsl+88 == 0
constexpr uintptr_t GSL_MaisRecente = 0x4A2190; // u32 GameSaveLoad::(slot de FILETIME maior)(gsl): o do Continue; -1 nenhum
constexpr uintptr_t Tela_Continuar = 0x63ABB0;  // void (liga o Continue)(menu, tela, 1): o vf4 chama quando os saves acabam de ser lidos
}
constexpr int kTelaMenu    = 200;  // UIPropertySetMenuMainNav dentro da tela
constexpr int kTelaEstado  = 672;
constexpr int kTelaParado  = 768;  // float: segundos sem tecla com o menu no topo; > 60 o vf3 tira o menu e abre "Splash"
constexpr int kMenuSet     = 8;    // qPropertySet* do menu
constexpr int kMenuTela    = 24;
constexpr int kMenuNomeSet = 56;   // char* do qString com o nome do propertyset ("UI-MainMenu")
constexpr int kMenuModo    = 112;  // 0 principal, 1 submenu, 2 entrando/saindo
constexpr int kMenuItem    = 120;  // qString do item escolhido (char* em +144)
constexpr int kListaN      = 0x28; // qPropertyList::mNumElements
constexpr int kVfEnterSub  = 16;
const char kCoop[] = "COOP";              // chave do nosso item na lista (ponte, testes)
const char kCoopTexto[] = "CO-OP MODE";   // texto que aparece no menu

using TelaIniciar_t  = void(__fastcall*)(void*, void*);
using TelaTick_t     = __int64(__fastcall*)(void*, float);
using TelaDestruir_t = void*(__fastcall*)(void*);
using Popular_t      = uint32_t(__fastcall*)(void*, void*);
using AddItem_t      = void(__fastcall*)(void*, const char*, char);
using Despachar_t    = char(__fastcall*)(void*, void*, const char*, const char*);
using EncherSub_t    = void(__fastcall*)(void*, void*, const char*);
using Refresh_t      = void(__fastcall*)(void*, void*);
using VoidMenu_t     = void(__fastcall*)(void*);
using GetString_t    = const char*(__fastcall*)(void*, const void*, int);
using GetList_t      = void*(__fastcall*)(void*, const void*, int);
using ValuePtr_t     = int64_t*(__fastcall*)(void*, int, uint32_t);
using Contem_t       = const char*(__fastcall*)(const char*, const char*);
using Hash_t         = uint32_t(__fastcall*)(const char*, uint32_t);
using Traduzir_t     = const char*(__fastcall*)(void*, uint32_t);
using qStringSet_t   = void(__fastcall*)(void*, const char*);
using QuitGame_t     = void(__fastcall*)(const char*);
using Flow_t         = void*(__fastcall*)();
using QueuePush_t    = double(__fastcall*)(void*, const char*, __int64);
using GslInst_t      = void*(__fastcall*)();
using GslVoid_t      = void(__fastcall*)(void*);
using GslBool_t      = char(__fastcall*)(void*);
using GslU32_t       = uint32_t(__fastcall*)(void*);
using Continuar_t    = void(__fastcall*)(void*, void*, char);

TelaIniciar_t  oTelaIniciar = nullptr;
TelaTick_t     oTelaTick = nullptr;
TelaDestruir_t oTelaDestruir = nullptr;
Popular_t      oPopular = nullptr;
AddItem_t      oAddItem = nullptr;
Despachar_t    oDespachar = nullptr;

std::mutex   s_mx;
void* volatile s_tela = nullptr;   // UIHKScreenMainMenu viva
void*        s_populando = nullptr;  // menu principal no meio do Popular (thread do jogo)
bool         s_coopPosto = false;    // o COOP ja entrou neste Popular
std::string  s_textoContinuar;       // "Continuar" traduzido (o AddItem recebe o texto, nao a chave)
bool         s_montado = false;
std::vector<std::string> s_itens, s_textos, s_textosNovos;
int          s_selecionado = -1;
std::atomic<int>  s_pedEscolher{-1};
std::atomic<bool> s_pedSair{false};
std::atomic<bool> s_pedCarregar{false};
std::atomic<int>  s_pedSlot{-1};      // CarregarSlot: -1 o mais recente, 0 NEW CAMPAIGN, 1..5
std::atomic<int>  s_forcarIndice{-1}; // gancho do 0x4A2190: indice 0..4 que o Continue carrega (-1 = o do jogo)
std::atomic<int>  s_slotCarregado{-1};
ULONGLONG s_carregarAte = 0;
std::atomic<bool> s_pedRecarregar{false};
bool s_relendoSaves = false;   // thread do jogo: pediu ao jogo para reler os cabecalhos e espera acabar   // thread do jogo: prazo para o menu ficar parado antes de desistir do carregar
std::atomic<int>  s_quadrosNoJogo{0};
std::mutex   s_mxAbrir;
std::string  s_pedAbrir;             // console "menu abrir <tela>" (thread do jogo)

template <class T> T Fn(uintptr_t r) { return reinterpret_cast<T>(game::Base() + r); }
const void* Sym(uintptr_t r) { return reinterpret_cast<const void*>(game::Base() + r); }
uint8_t* At(void* p, int off) { return reinterpret_cast<uint8_t*>(p) + off; }
template <class T> T Vf(void* obj, int i) { return reinterpret_cast<T>((*reinterpret_cast<void***>(obj))[i]); }
void* MenuDaTela() { void* t = s_tela; return t ? At(t, kTelaMenu) : nullptr; }

bool EhMenuPrincipal(void* menu)
{
    __try {
        const char* nome = *reinterpret_cast<const char**>(At(menu, kMenuNomeSet));
        return nome && strcmp(nome, "UI-MainMenu") == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

const char* TraduzirBruto(const char* chave)
{
    void* mgr = *reinterpret_cast<void**>(game::Base() + rva::ScreenMgr);
    void* tr = mgr ? *reinterpret_cast<void**>(At(mgr, 384)) : nullptr;
    const char* t = tr ? Vf<Traduzir_t>(tr, 5)(tr, Fn<Hash_t>(rva::Str_Hash)(chave, 0xFFFFFFFFu)) : nullptr;
    return t ? t : chave;
}

const char* TraduzirSeguro(const char* chave)
{
    __try { return TraduzirBruto(chave); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return chave; }
}

// As chaves dos itens que o Popular mostrou, com os mesmos filtros (sem "Debug", plataforma pc ou nenhuma).
void LerChaves(void* set, std::vector<std::string>& out)
{
    out.clear();
    if (!set) return;
    void* lista = Fn<GetList_t>(rva::PS_GetList)(set, Sym(rva::Sym_Items), 1);
    if (!lista) return;
    const uint32_t n = *reinterpret_cast<uint32_t*>(At(lista, kListaN));
    for (uint32_t i = 0; i < n && i < 256; ++i) {
        int64_t* p = Fn<ValuePtr_t>(rva::PL_ValuePtr)(lista, 0x1A, i);
        void* item = (p && *p) ? reinterpret_cast<uint8_t*>(p) + *p : nullptr;
        if (!item) continue;
        const char* cap = Fn<GetString_t>(rva::PS_GetString)(item, Sym(rva::Sym_Caption), 1);
        if (Fn<Contem_t>(rva::Str_Contem)(cap, "Debug")) continue;
        const char* plat = Fn<GetString_t>(rva::PS_GetString)(item, Sym(rva::Sym_Platform), 1);
        if (plat && _stricmp(plat, "pc") != 0) continue;
        out.emplace_back(cap ? cap : "");
    }
}

// Sem objetos C++ aqui dentro: o __try nao convive com destrutores (C2712).
bool LerChavesSeguro(void* set, std::vector<std::string>* out)
{
    __try { LerChaves(set, *out); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[menu] ERRO 0x%08X lendo os itens do UI-MainMenu.", GetExceptionCode()); return false; }
}

int LerInt(void* base, int off)
{
    __try { return *reinterpret_cast<int*>(At(base, off)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}

const char* Str(void* base, int off) { return *reinterpret_cast<const char**>(At(base, off)); }

// --- ganchos do menu principal ---------------------------------------------------------------------
void __fastcall hkTelaIniciar(void* tela, void* a2)
{
    s_tela = tela;
    s_quadrosNoJogo = 0;
    Log("[menu] tela do menu principal aberta (%p).", tela);
    oTelaIniciar(tela, a2);
}

void* __fastcall hkTelaDestruir(void* tela)
{
    if (tela == s_tela) {
        painel::Fechar();
        std::lock_guard<std::mutex> g(s_mx);
        s_tela = nullptr; s_montado = false; s_selecionado = -1;
        s_forcarIndice = -1;   // o Continue ja leu o slot escolhido: o 0x4A2190 volta a ser o do jogo
        Log("[menu] tela do menu principal fechada.");
    }
    return oTelaDestruir(tela);
}

void PorCoop(void* menu)
{
    s_coopPosto = true;
    s_textosNovos.emplace_back(kCoopTexto);
    oAddItem(menu, kCoopTexto, 1);
}

void __fastcall hkAddItem(void* menu, const char* texto, char ligado)
{
    if (!menu || menu != s_populando) { oAddItem(menu, texto, ligado); return; }
    const bool continuar = texto && s_textoContinuar == texto;
    const bool quer = !teste::Quebrado(teste::Q_MENU_ITEM);
    if (quer && !s_coopPosto && !continuar) PorCoop(menu);   // sem Continuar: CO-OP MODE fica em primeiro
    s_textosNovos.emplace_back(texto ? texto : "");
    oAddItem(menu, texto, ligado);
    if (quer && !s_coopPosto && continuar) PorCoop(menu);
}

uint32_t __fastcall hkPopular(void* menu, void* set)
{
    if (!EhMenuPrincipal(menu)) return oPopular(menu, set);
    s_textosNovos.clear();
    s_textoContinuar = TraduzirBruto("PAUSE_CONTINUE_GAME");
    s_coopPosto = false;
    s_populando = menu;
    uint32_t r = oPopular(menu, set);
    s_populando = nullptr;
    std::vector<std::string> chaves;
    LerChavesSeguro(set, &chaves);
    if (s_coopPosto) {
        ++r;   // o vf1 limita os slots visiveis a este numero
        size_t i = 0;
        while (i < chaves.size() && chaves[i] != "$PAUSE_CONTINUE_GAME") ++i;
        chaves.insert(chaves.begin() + (i < chaves.size() ? i + 1 : 0), kCoop);
    }
    std::string tudo;
    for (auto& c : chaves) { if (!tudo.empty()) tudo += ", "; tudo += c; }
    Log("[menu] menu principal montado: %u itens na tela: %s", r, tudo.c_str());
    if (chaves.size() != s_textosNovos.size())
        Log("[menu] AVISO: %zu textos no AddItem e %zu chaves (filtro diferente do jogo?)", s_textosNovos.size(), chaves.size());
    std::lock_guard<std::mutex> g(s_mx);
    s_itens.swap(chaves);
    s_textos.swap(s_textosNovos);
    s_montado = true;
    return r;
}

char __fastcall hkDespachar(void* menu, void* set, const char* cap, const char* sub)
{
    if (cap && strcmp(cap, kCoopTexto) == 0 && EhMenuPrincipal(menu)) {
        Log("[menu] CO-OP MODE escolhido: abrindo a tela e o painel.");
        telacoop::Abrir();
        painel::Abrir();
        return 1;
    }
    return oDespachar(menu, set, cap, sub);
}

// O mesmo caminho do vf2 (0x62F3D0) ao escolher um item, para os testes escolherem pela ponte.
void Escolher(int i)
{
    void* m = MenuDaTela();
    std::string cap;
    {
        std::lock_guard<std::mutex> g(s_mx);
        if (!m || i < 0 || i >= static_cast<int>(s_textos.size())) { Log("[menu] escolher %d: sem esse item.", i); return; }
        cap = s_textos[i];
        s_selecionado = i;
    }
    Log("[menu] escolher %d (%s).", i, cap.c_str());
    void* set = *reinterpret_cast<void**>(At(m, kMenuSet));
    Fn<qStringSet_t>(rva::qString_Set)(At(m, kMenuItem), cap.c_str());
    if (!hkDespachar(m, set, Str(m, kMenuItem + 24), "")) {
        Fn<EncherSub_t>(rva::Menu_EncherSub)(m, set, Str(m, kMenuItem + 24));
        Fn<Refresh_t>(rva::Menu_Refresh)(m, *reinterpret_cast<void**>(At(m, kMenuTela)));
        Vf<VoidMenu_t>(m, kVfEnterSub)(m);
    }
}

void* Gsl() { return Fn<GslInst_t>(rva::GSL_Instancia)(); }

GslU32_t oMaisRecente = nullptr;

// O Continue pergunta qual save carregar: com um slot escolhido na sala (e valido: entrada +96 + 80*i == 5),
// devolve ele em vez do mais recente.
uint32_t __fastcall hkMaisRecente(void* gsl)
{
    const int f = s_forcarIndice.load();
    if (f >= 0 && f <= saves::kSlots && gsl && *reinterpret_cast<int*>(At(gsl, 96 + 80 * f)) == 5) return static_cast<uint32_t>(f);
    return oMaisRecente(gsl);
}

int IndiceContinuar()
{
    if (!game::IsKnownBuild()) return -2;
    __try { return static_cast<int>(Fn<GslU32_t>(rva::GSL_MaisRecente)(Gsl())); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}

// Thread do jogo: o jogo rele os cabecalhos (como na abertura do menu) e, quando acaba, liga o Continue.
void RelerSaves()
{
    void* gsl = Gsl();
    if (s_pedRecarregar.load() && !s_relendoSaves) {
        if (!Fn<GslBool_t>(rva::GSL_Pronto)(gsl)) return;      // uma leitura/gravacao em andamento: tenta no proximo tick
        s_pedRecarregar = false;
        Fn<GslVoid_t>(rva::GSL_LimparCab)(gsl);
        const bool ok = Fn<GslBool_t>(rva::GSL_LerCab)(gsl) != 0;
        s_relendoSaves = ok;
        Log("[menu] relendo os cabecalhos dos saves (%s; +88 %d, +92 %d).", ok ? "pedido" : "RECUSADO",
            *reinterpret_cast<int*>(At(gsl, 88)), *reinterpret_cast<int*>(At(gsl, 92)));
        return;
    }
    if (s_relendoSaves && Fn<GslBool_t>(rva::GSL_Pronto)(gsl)) {
        s_relendoSaves = false;
        const int i = static_cast<int>(Fn<GslU32_t>(rva::GSL_MaisRecente)(gsl));
        Log("[menu] saves relidos: o Continue carrega o indice %d (+92 %d).", i, *reinterpret_cast<int*>(At(gsl, 92)));
        void* t = s_tela;
        if (i >= 0 && t) {
            Fn<Continuar_t>(rva::Tela_Continuar)(At(t, kTelaMenu), t, 1);
            scaleform::Invocar(scaleform::MovieDaTela(t), "MainMenu_Refresh");
        }
    }
}

// Pedidos do console, na thread do jogo (sem __try aqui: tem objetos C++).
void PedidosDoMenu()
{
    if (s_pedRecarregar.load() || s_relendoSaves) RelerSaves();
    std::string abrir;
    {
        std::lock_guard<std::mutex> g(s_mxAbrir);
        abrir.swap(s_pedAbrir);
    }
    if (!abrir.empty()) {
        Log("[menu] abrindo a tela %s.", abrir.c_str());
        Fn<QueuePush_t>(rva::UI_QueuePush)(Fn<Flow_t>(rva::UI_Flow)(), abrir.c_str(), 0);
    }
    const int e = s_pedEscolher.exchange(-1);
    if (e >= 0) Escolher(e);
    if (s_pedCarregar.exchange(false)) {
        // vf4 so age no estado 1, e um item escolhido com o menu entrando/saindo (modo 2) se perde ou trava o fluxo.
        const ULONGLONG agora = GetTickCount64();
        if (!s_carregarAte) s_carregarAte = agora + 10000;
        void* m = MenuDaTela();
        const int estado = LerInt(s_tela, kTelaEstado), modo = m ? LerInt(m, kMenuModo) : -1;
        if ((estado != 1 || modo != 0 || s_relendoSaves || s_pedRecarregar.load()) && agora < s_carregarAte) { s_pedCarregar = true; return; }
        s_carregarAte = 0;
        if (estado != 1 || modo != 0) Log("[menu] carregar o jogo: o menu nao parou em 10 s (estado %d, modo %d); escolhendo assim mesmo.", estado, modo);
        // Slot escolhido na sala: o gancho do 0x4A2190 faz o Continue carregar esse; 0 = NEW CAMPAIGN (MAIN STORY).
        const int slot = s_pedSlot.exchange(-1);
        s_forcarIndice = slot >= 1 && slot <= saves::kSlots + 1 && !teste::Quebrado(teste::Q_SLOT_SAVE) ? slot - 1 : -1;
        if (slot >= 1 && teste::Quebrado(teste::Q_SLOT_SAVE)) Log("[menu] (quebra slotsave) slot %d ignorado.", slot);
        // Continue so com save que o jogo enxerga (sem save o indice e -1 e o Continue leria lixo): senao, MAIN STORY.
        const int indice = slot == 0 ? -1 : IndiceContinuar();
        const bool temSave = indice >= 0;
        s_slotCarregado = temSave ? indice + 1 : 0;
        int i = -1;
        {
            std::lock_guard<std::mutex> g(s_mx);
            for (const char* chave : { temSave ? "$PAUSE_CONTINUE_GAME" : "$DLC_MAIN_STORY_CAMPAIGN", "$DLC_MAIN_STORY_CAMPAIGN" }) {
                for (size_t k = 0; k < s_itens.size() && i < 0; ++k)
                    if (s_itens[k] == chave) i = static_cast<int>(k);
                if (i >= 0) break;
            }
        }
        if (i < 0) Log("[menu] carregar o jogo: menu sem Continue nem MAIN STORY.");
        else { Log("[menu] carregando o jogo pelo item %d (estado %d, modo %d).", i, estado, modo); Escolher(i); }
    }
}

__int64 __fastcall hkTelaTick(void* tela, float dt)
{
    // No painel as teclas nao chegam ao jogo: sem isto, 60 s na sala derrubam o menu para a abertura.
    if (tela == s_tela && (painel::Aberto() || telacoop::Aberta() || net::GetMode() != net::Mode::Off) && !teste::Quebrado(teste::Q_MENU_TEMPO))
        *reinterpret_cast<float*>(At(tela, kTelaParado)) = 0.0f;
    const __int64 r = oTelaTick(tela, dt);
    if (tela == s_tela) {
        __try { PedidosDoMenu(); }
        __except (EXCEPTION_EXECUTE_HANDLER) { Log("[menu] ERRO 0x%08X nos pedidos do menu.", GetExceptionCode()); }
    }
    return r;
}

bool Gancho(uintptr_t r, void* det, void** orig)
{
    void* alvo = reinterpret_cast<void*>(game::Base() + r);
    return MH_CreateHook(alvo, det, orig) == MH_OK && MH_EnableHook(alvo) == MH_OK;
}

} // namespace

namespace menu {

bool Install()
{
    if (!game::IsKnownBuild()) { Log("[menu] build desconhecido: menu COOP desligado."); return false; }
    if (!Gancho(rva::Tela_Iniciar, &hkTelaIniciar, reinterpret_cast<void**>(&oTelaIniciar)) ||
        !Gancho(rva::Tela_Tick, &hkTelaTick, reinterpret_cast<void**>(&oTelaTick)) ||
        !Gancho(rva::Tela_Destruir, &hkTelaDestruir, reinterpret_cast<void**>(&oTelaDestruir)) ||
        !Gancho(rva::Menu_Popular, &hkPopular, reinterpret_cast<void**>(&oPopular)) ||
        !Gancho(rva::Menu_AddItem, &hkAddItem, reinterpret_cast<void**>(&oAddItem)) ||
        !Gancho(rva::Menu_Despachar, &hkDespachar, reinterpret_cast<void**>(&oDespachar)) ||
        !Gancho(rva::GSL_MaisRecente, &hkMaisRecente, reinterpret_cast<void**>(&oMaisRecente))) {
        Log("[menu] falha ao instalar os ganchos do menu principal.");
        return false;
    }
    Log("[menu] ganchos do menu principal instalados.");
    return true;
}

void Atualizar()
{
    ++s_quadrosNoJogo;
    // Fantoche ou boneco destruido ha pouco: o jogo ainda vai destrui-lo num quadro seguinte. Volta ao menu so
    // 1 s depois (com a quebra voltarapido, na hora: a queda de 2026-11-27).
    if (s_pedSair && !teste::Quebrado(teste::Q_VOLTA_RAPIDO) && GetTickCount64() - fantoche::util::UltimaDestruicao() < 1000) return;
    if (s_pedSair.exchange(false)) {
        Log("[menu] voltando ao menu principal (UI::QuitGame).");
        Fn<QuitGame_t>(rva::UI_QuitGame)(nullptr);
    }
}

void TickRede() { painel::TickRede(); }
bool NaTelaDoMenu() { return s_tela != nullptr; }
void CarregarJogo() { s_pedSlot = -1; s_pedCarregar = true; }
void CarregarSlot(int slot) { Log("[menu] carregar o slot %d (0 = NEW CAMPAIGN).", slot); s_pedSlot = slot; s_pedCarregar = true; }
void RecarregarSaves() { s_pedRecarregar = true; }
const char* Traduzir(const char* chave) { return game::IsKnownBuild() ? TraduzirSeguro(chave) : chave; }

void Comando(int n, const char* a1, const char* a2)
{
    if (n >= 2 && !_stricmp(a1, "diag")) Diag();
    else if (n >= 3 && !_stricmp(a1, "escolher")) s_pedEscolher = atoi(a2);
    else if (n >= 2 && !_stricmp(a1, "aceitar")) painel::Aceitar();
    else if (n >= 2 && !_stricmp(a1, "voltar")) painel::Voltar();
    else if (n >= 3 && !_stricmp(a1, "linha")) painel::Linha(atoi(a2));
    else if (n >= 3 && !_stricmp(a1, "nome")) painel::Nome(a2);
    else if (n >= 3 && !_stricmp(a1, "digitar")) painel::Digitar(a2);
    else if (n >= 2 && !_stricmp(a1, "sair_sala")) painel::SairSala();
    else if (n >= 3 && !_stricmp(a1, "aba")) painel::Aba(atoi(a2));
    else if (n >= 3 && !_stricmp(a1, "personagem")) painel::DefinirPersonagem(a2);
    else if (n >= 3 && !_stricmp(a1, "pronto")) sala::DefinirPronto(atoi(a2) != 0);
    else if (n >= 3 && !_stricmp(a1, "save")) sala::Escolher(atoi(a2));
    else if (n >= 3 && !_stricmp(a1, "save_kbps")) sala::DefinirTaxa(atoi(a2));
    else if (n >= 3 && !_stricmp(a1, "save_corromper")) sala::CorromperProximo(atoi(a2) != 0);
    else if (n >= 2 && !_stricmp(a1, "recarregar_saves")) RecarregarSaves();
    else if (n >= 2 && !_stricmp(a1, "sair_para_menu")) s_pedSair = true;
    else if (n >= 3 && !_stricmp(a1, "abrir")) { std::lock_guard<std::mutex> g(s_mxAbrir); s_pedAbrir = a2; }
    else Log("Uso: menu diag | menu escolher <i> | menu linha <i> | menu aceitar | menu voltar | menu aba <0-3> | menu personagem <NOME> | menu nome <texto> | menu digitar <texto> | menu sair_sala | menu save_kbps <n> | menu save_corromper <0|1> | menu recarregar_saves | menu sair_para_menu | menu abrir <tela>");
}

Foto LerParaTeste()
{
    Foto f;
    const painel::Foto p = painel::Ler();
    std::lock_guard<std::mutex> g(s_mx);
    void* t = s_tela;
    f.tela = t != nullptr;
    f.noMenuPrincipal = f.tela && s_montado && !telacoop::Aberta();   // a tela CO-OP MODE fica por cima
    const telacoop::Foto tc = telacoop::Ler();
    f.telaRealAberta = tc.aberta; f.telaRealEscondidos = tc.escondidos; f.telaRealEntrada = tc.entrada; f.telaRealMovidos = tc.movidos;
    f.slotCarregado = s_slotCarregado.load();
    if (t) f.estado = LerInt(t, kTelaEstado);
    f.modo = t ? LerInt(At(t, kTelaMenu), kMenuModo) : -1;
    if (f.noMenuPrincipal && !teste::Quebrado(teste::Q_MENU_LER)) { f.itens = s_itens; f.textos = s_textos; }
    f.telaCoop = p.aberto;
    if (p.aberto) { f.subitens = p.linhas; f.titulo = p.titulo; }
    f.editandoNome = p.editando;
    f.nome = g_cfg.playerName;
    f.selecionado = s_selecionado;
    f.ultimaOp = p.ultimaOp;
    f.quadrosNoJogo = s_quadrosNoJogo;
    f.anunciando = p.anunciando;
    f.telaLista = p.lista;
    f.partidas = p.partidas;
    f.lobby = p.lobby;
    f.lobbySessao = p.sessao; f.lobbyJogadores = p.jogadores; f.lobbyHistoria = p.historia; f.lobbyVagas = p.vagas;
    f.aviso = p.aviso; f.progresso = p.progresso; f.barraVisivel = p.barraVisivel; f.podeComecar = p.podeComecar;
    f.saveFalhas = sala::Falhas(); f.saveSlot = sala::SlotGravado(); f.saveContinuar = IndiceContinuar();
    f.pronto = sala::ProntoLocal(); f.prontoRemoto = sala::ProntoRemoto(); f.escolha = sala::Escolhido(); f.historiaEscolhida = sala::HistoriaEscolhida();
    return f;
}

void Diag()
{
    const Foto f = LerParaTeste();
    Log("[menu] diag: tela %d, montado %d, estado %d, modo %d, %zu itens, painel %d (\"%s\"), op \"%s\", lobby %d.", f.tela,
        f.noMenuPrincipal, f.estado, f.modo, f.itens.size(), f.telaCoop, f.titulo.c_str(), f.ultimaOp.c_str(), f.lobby);
    for (size_t i = 0; i < f.itens.size(); ++i)
        Log("[menu]   %zu: %s = \"%s\"", i, f.itens[i].c_str(), i < f.textos.size() ? f.textos[i].c_str() : "?");
    for (auto& s : f.subitens) Log("[menu]   linha: %s", s.c_str());
}

} // namespace menu
