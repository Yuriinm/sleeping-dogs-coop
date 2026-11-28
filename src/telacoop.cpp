// Tela CO-OP MODE de verdade. Ver telacoop.h e docs/MODLOG.md "Tela CO-OP MODE".
//
// A Options_Game (UI.big uid C032E536) tem no _root: mc_header (tf_header), mc_cchar (selo, textura), mc_backing
// (moldura), mcOptionList (lista), mc_lensflare, mc_tattoo, mc_buttonFlow (barra de ajuda com VOLTAR).
// A intro (Animate_Intro) anima o titulo e, de 0,6 s a 1,1 s, o alfa da lista de 0 a 100: o mod esconde a lista
// com _visible (o tween continua) e usa o alfa dela como o progresso da entrada.
// Mensagens no vf4 (0x628680): as proprias da Options_Game gravam as opcoes do jogo (GameStatTracker) e marcam
// +152 (mudou). Na tela do mod elas nao passam: o mod chama direto o vf4 da base (0x625FD0, setas, barra de ajuda,
// Voltar, mouse) e corta salvar, padrao e Enter. Voltar com +152 = 0 so fecha a tela (vf +112).
#include "common.h"
#include "telacoop.h"
#include "game.h"
#include "painel.h"
#include "scaleform.h"
#include "teste.h"
#include "MinHook.h"
#include <atomic>
#include <cmath>

namespace {

namespace rva {
constexpr uintptr_t Op_Iniciar  = 0x634710;  // __int64 UIHKScreenOptionsGame::vf1(tela, ?)
constexpr uintptr_t Op_Tick     = 0x63E6B0;  // __int64 vf3(tela, float dt): o das telas de opcoes (filtrar pela tela)
constexpr uintptr_t Op_Msg      = 0x628680;  // char UIHKScreenOptionsGame::vf4(tela, u32 msg, int* dados)
constexpr uintptr_t Op_MsgBase  = 0x625FD0;  // char UIHKScreenOptions::vf4(tela, u32 msg, int* dados)
constexpr uintptr_t Op_Destruir = 0x5D0470;  // UIHKScreenOptionsGame::vf0(tela, u8 flags)
constexpr uintptr_t UI_Flow     = 0x5C1990;  // UIFlow* instancia
constexpr uintptr_t UI_QueuePush = 0x5C1AF0; // double UIFlow::QueueLoadAndPush(flow, const char* tela, 0)
// u32 globais com o hash de cada mensagem
constexpr uintptr_t Msg_Voltar  = 0x24326DC;
constexpr uintptr_t Msg_Aceitar = 0x24318D0;
constexpr uintptr_t Msg_Salvar  = 0x2431FA8;
constexpr uintptr_t Msg_Padrao  = 0x2432E70;
}
constexpr int kTelaMudou = 152;   // u8: opcoes mudadas (Voltar pergunta se salva)

using Iniciar_t  = __int64(__fastcall*)(void*, void*);
using Tick_t     = __int64(__fastcall*)(void*, float);
using Msg_t      = char(__fastcall*)(void*, uint32_t, int*);
using Destruir_t = void*(__fastcall*)(void*, uint8_t);
using Flow_t     = void*(__fastcall*)();
using QueuePush_t = double(__fastcall*)(void*, const char*, __int64);
Iniciar_t  oIniciar = nullptr;
Tick_t     oTick = nullptr;
Msg_t      oMsg = nullptr;
Destruir_t oDestruir = nullptr;

std::atomic<void*>     s_tela{nullptr};      // a Options_Game que o mod abriu
std::atomic<ULONGLONG> s_abrindoAte{0};      // o proximo vf1 da Options_Game ate este tick e a do mod
std::atomic<bool>      s_pedFechar{false};
std::atomic<bool>      s_escondidos{false};
std::atomic<float>     s_entrada{0.0f};
std::atomic<bool>      s_movidos{false};
// Posicao nativa do titulo (tf_header dentro de mc_header) e da barra de ajuda, lida no 1o ajuste de cada tela.
// Referencia 1672x941 vs. a Options_Game em 1280x720: titulo 166 px para a esquerda, 32 para baixo, 130%;
// barra de ajuda (BACK) 71 px para baixo.
double s_baseX = NAN, s_baseY = NAN, s_baseBarra = NAN;
constexpr double kTituloDx = -166, kTituloDy = 32, kTituloEscala = 130, kBarraDy = 71;

template <class T> T Fn(uintptr_t r) { return reinterpret_cast<T>(game::Base() + r); }
uint32_t Msg(uintptr_t r) { return *reinterpret_cast<const uint32_t*>(game::Base() + r); }

double Num(void* movie, const char* c)
{
    scaleform::Valor v;
    return scaleform::Ler(movie, c, &v) && v.tipo == scaleform::Valor::Num ? v.n : NAN;
}

bool Invisivel(void* movie, const char* c)
{
    scaleform::Valor v;
    return scaleform::Ler(movie, c, &v) && v.tipo == scaleform::Valor::Bool && !v.b;
}

void Ajustar(void* movie)
{
    using scaleform::Valor;
    static const char* const nativos[] = {"_root.mcOptionList._visible", "_root.mc_backing._visible", "_root.mc_cchar._visible"};
    if (!teste::Quebrado(teste::Q_TELACOOP))
        for (const char* c : nativos) if (!Invisivel(movie, c)) scaleform::Definir(movie, c, Valor::B(false));
    for (const char* c : {"_root.mc_header.tf_header.text", "_root.mc_headerBack.tf_header.text"}) {
        scaleform::Valor t;
        if (scaleform::Ler(movie, c, &t) && t.tipo == Valor::Texto && t.s != "CO-OP MODE") scaleform::Definir(movie, c, Valor::T("CO-OP MODE"));
    }
    bool esc = true;
    for (const char* c : nativos) esc = esc && Invisivel(movie, c);
    s_escondidos = esc;
    // titulo e BACK: o tween da intro mexe no mc_header e nao no tf_header de dentro, entao mover o de dentro
    if (std::isnan(s_baseX)) s_baseX = Num(movie, "_root.mc_header.tf_header._x");
    if (std::isnan(s_baseY)) s_baseY = Num(movie, "_root.mc_header.tf_header._y");
    if (std::isnan(s_baseBarra)) s_baseBarra = Num(movie, "_root.mc_buttonFlow._y");
    bool mov = false;
    if (!teste::Quebrado(teste::Q_TELACOOP) && !std::isnan(s_baseX) && !std::isnan(s_baseY)) {
        const struct { const char* c; double v; } alvos[] = {
            { "_root.mc_header.tf_header._x", s_baseX + kTituloDx }, { "_root.mc_header.tf_header._y", s_baseY + kTituloDy },
            { "_root.mc_header.tf_header._xscale", kTituloEscala }, { "_root.mc_header.tf_header._yscale", kTituloEscala },
            { "_root.mc_buttonFlow._y", std::isnan(s_baseBarra) ? NAN : s_baseBarra + kBarraDy } };
        mov = true;
        for (const auto& a : alvos) {
            if (std::isnan(a.v)) continue;
            const double atual = Num(movie, a.c);
            if (std::isnan(atual) || std::fabs(atual - a.v) > 0.5) scaleform::Definir(movie, a.c, Valor::N(a.v));
            mov = mov && std::fabs(Num(movie, a.c) - a.v) <= 0.5;
        }
    }
    s_movidos = mov;
    const double a = Num(movie, "_root.mcOptionList._alpha");
    if (!std::isnan(a)) s_entrada = static_cast<float>(a < 0 ? 0 : a > 100 ? 1 : a / 100.0);
}

__int64 __fastcall hkIniciar(void* tela, void* a2)
{
    const __int64 r = oIniciar(tela, a2);
    const ULONGLONG ate = s_abrindoAte.exchange(0);
    if (ate && GetTickCount64() <= ate) {
        s_tela = tela;
        s_entrada = 0.0f;
        s_escondidos = false;
        s_movidos = false;
        s_baseX = s_baseY = s_baseBarra = NAN;
        s_pedFechar = false;
        Log("[telacoop] tela CO-OP MODE aberta (Options_Game %p).", tela);
        if (void* movie = scaleform::MovieDaTela(tela)) Ajustar(movie);
    }
    return r;
}

__int64 __fastcall hkTick(void* tela, float dt)
{
    if (tela != s_tela.load()) return oTick(tela, dt);
    if (s_pedFechar.exchange(false)) {
        Log("[telacoop] fechando a tela CO-OP MODE (Voltar).");
        int dados[32] = {};
        *(reinterpret_cast<uint8_t*>(tela) + kTelaMudou) = 0;
        Fn<Msg_t>(rva::Op_MsgBase)(tela, Msg(rva::Msg_Voltar), dados);
    }
    const __int64 r = oTick(tela, dt);
    if (void* movie = scaleform::MovieDaTela(tela)) Ajustar(movie);
    return r;
}

char __fastcall hkMsg(void* tela, uint32_t msg, int* dados)
{
    if (tela != s_tela.load()) return oMsg(tela, msg, dados);
    for (uintptr_t corta : {rva::Msg_Aceitar, rva::Msg_Salvar, rva::Msg_Padrao})
        if (msg == Msg(corta)) return 1;
    *(reinterpret_cast<uint8_t*>(tela) + kTelaMudou) = 0;   // nada mudou nas opcoes: Voltar so fecha
    return Fn<Msg_t>(rva::Op_MsgBase)(tela, msg, dados);
}

void* __fastcall hkDestruir(void* tela, uint8_t flags)
{
    void* esperado = tela;
    if (s_tela.compare_exchange_strong(esperado, nullptr)) {
        s_escondidos = false;
        s_entrada = 0.0f;
        s_pedFechar = false;
        Log("[telacoop] tela CO-OP MODE fechada.");
        if (painel::Aberto()) painel::SairSala();   // fechada pelo jogo (BACK com o mouse): sai da sala tambem
    }
    return oDestruir(tela, flags);
}

bool Gancho(uintptr_t r, void* det, void** orig)
{
    void* alvo = reinterpret_cast<void*>(game::Base() + r);
    return MH_CreateHook(alvo, det, orig) == MH_OK && MH_EnableHook(alvo) == MH_OK;
}

} // namespace

namespace telacoop {

bool Install()
{
    if (!game::IsKnownBuild()) { Log("[telacoop] build desconhecido: tela CO-OP MODE desligada."); return false; }
    if (!Gancho(rva::Op_Iniciar, &hkIniciar, reinterpret_cast<void**>(&oIniciar)) ||
        !Gancho(rva::Op_Tick, &hkTick, reinterpret_cast<void**>(&oTick)) ||
        !Gancho(rva::Op_Msg, &hkMsg, reinterpret_cast<void**>(&oMsg)) ||
        !Gancho(rva::Op_Destruir, &hkDestruir, reinterpret_cast<void**>(&oDestruir))) {
        Log("[telacoop] falha ao instalar os ganchos da tela CO-OP MODE.");
        return false;
    }
    Log("[telacoop] ganchos da tela CO-OP MODE instalados.");
    return true;
}

void Abrir()
{
    if (!game::IsKnownBuild() || s_tela.load() || GetTickCount64() <= s_abrindoAte.load()) return;
    s_abrindoAte = GetTickCount64() + 3000;
    Log("[telacoop] abrindo a tela CO-OP MODE (Options_Game).");
    Fn<QueuePush_t>(rva::UI_QueuePush)(Fn<Flow_t>(rva::UI_Flow)(), "Options_Game", 0);
}

void Fechar() { if (s_tela.load()) s_pedFechar = true; }
bool Aberta() { return s_tela.load() != nullptr; }
bool Abrindo() { const ULONGLONG a = s_abrindoAte.load(); return !s_tela.load() && a && GetTickCount64() <= a; }
float Entrada() { return s_tela.load() ? s_entrada.load() : 0.0f; }

Foto Ler()
{
    Foto f;
    f.aberta = Aberta();
    f.escondidos = f.aberta && s_escondidos.load();
    f.movidos = f.aberta && s_movidos.load();
    f.entrada = Entrada();
    return f;
}

} // namespace telacoop
