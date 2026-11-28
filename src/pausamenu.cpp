// Menu de pausa no formato do jogo original. Ver pausamenu.h e docs/MODLOG.md.
//
// O Flash da tela (UI.big, filme com "PauseMenuScreen") tem no palco 1920x1080:
//   PauseMenu (lista) em (938.7, 304); mc_header (PAUSED, texto alinhado a direita, mc_inner em 0,0) em (796, 473);
//   mc_cchar (暂停, escala 0.71, mc_inner em 128,64) em (767, 465.5); mc_info (dinheiro) em (1527, 74);
//   mc_lensflare (risco de brilho) em (379, 457), animado ate _x 650.
// A animacao de entrada mexe em mc_header._x, na escala de mc_cchar (em volta do centro) e no alfa de tudo,
// entao o mod move os mc_inner (que ninguem anima) e o _x/_y da lista (so o alfa dela e animado).
// O filtro vermelho com desfoque e zoom e o FrontEndPauseEffect, ligado pelo script (UI::StartPauseVFX -> 0x4E500 ->
// 0x60C40, que poe o alvo de passes em 20 e troca o tratamento de cor) e desligado por UI::StopPauseVFX -> 0x4E4C0.
// O mod nao deixa ligar (o jogo original nao tinha esse filtro) e so deixa desligar o que ligou de verdade.
// O 暂停 (mc_cchar) entra com zoom "em volta do centro" (transformAroundCenter): mexer no mc_inner dele no meio do
// zoom muda o centro e joga o texto para fora da tela. Por isso o mod segue o _x/_y que a animacao grava e soma o deslocamento.
#include "common.h"
#include "pausamenu.h"
#include "game.h"
#include "scaleform.h"
#include "teste.h"
#include "placar.h"
#include "MinHook.h"
#include "imgui.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <mutex>

namespace {

namespace rva {
constexpr uintptr_t Pausa_Tick     = 0x63E8C0;  // __int64 UIHKScreenPauseMenu::vf3(tela, float dt): todo quadro
constexpr uintptr_t Pausa_Destruir = 0x5CBE90;  // UIHKScreenPauseMenu::~UIHKScreenPauseMenu(tela)
constexpr uintptr_t Efeito_Tick    = 0x611F0;   // __int64 FrontEndPauseEffect::vf17(efeito): todo quadro
constexpr uintptr_t Efeito_Ligar   = 0x4E500;   // void(u32 tratamento): liga o filtro da pausa (via UI::StartPauseVFX)
constexpr uintptr_t Efeito_Desligar = 0x4E4C0;  // void(u8): desliga o filtro da pausa (via UI::StopPauseVFX)
}

// Deslocamento do PAUSED 暂停: do meio da tela para o alto a esquerda (como no jogo original, em 1920x1080).
constexpr double kDx = -458, kDy = -359;
constexpr double kListaX = 164, kListaY = 229;

using Tick_t     = __int64(__fastcall*)(void*, float);
using Destruir_t = void*(__fastcall*)(void*);
using Efeito_t   = __int64(__fastcall*)(void*);
using Ligar_t    = void(__fastcall*)(uint32_t);
using Desligar_t = void(__fastcall*)(uint8_t);
Tick_t     oTick = nullptr;
Destruir_t oDestruir = nullptr;
Efeito_t   oEfeito = nullptr;
Ligar_t    oLigar = nullptr;
Desligar_t oDesligar = nullptr;

std::atomic<void*>    s_tela{nullptr};
std::atomic<uint64_t> s_ultimo{0}, s_quadros{0};
std::atomic<bool>     s_aplicado{false};
std::atomic<int>      s_passes{-1};
std::atomic<bool>     s_filtro{false};      // o jogo ligou o filtro de verdade (deixamos passar)
std::atomic<uint32_t> s_bloqueados{0};
double s_lista[2] = {}, s_titulo[2] = {}, s_infoY = 0, s_cchar[2] = {};
double s_ccharEscrito[2] = {NAN, NAN};        // ultimo _x/_y que o mod gravou no mc_cchar

bool AbertoAgora() { return GetTickCount64() - s_ultimo.load() < 300; }

// ---- portas (thread do jogo): cada opcao da lista gira no eixo Y como uma porta entreaberta; a selecionada fecha.
// mc_slot<i> = AccordionMenu.attachMovie("AccordionMenuSlot", "mc_slot"+i); o ponto de registro (dobradica) fica a esquerda.
constexpr double kPortaAbertura = -30.0;   // graus com a porta aberta; o dono viu +30 como "virada para a frente" e pediu para tras
constexpr double kPortaFov = 80.0;         // _perspfov da lista: sem ele o giro sai sem perspectiva (so estreita); 40-55 quase
                                           // nao aparece; 38 graus com 90 fica ilegivel. 30/80 calibrado no jogo (docs/MODLOG.md)
constexpr double kPortaTau = 0.06;         // s: velocidade media (fecha em ~0,2 s)
constexpr int    kPortaMax = 20;           // AccordionMenu cria no maximo 20 slots
double s_portaF[kPortaMax], s_portaRot[kPortaMax];
float  s_portaY[kPortaMax] = {}, s_portaCentro[kPortaMax] = {};
std::atomic<int>    s_portaN{0}, s_portaSel{-1};
std::atomic<float>  s_portaMaiorPasso{0}, s_portaFov{0};
std::atomic<double> s_portaAberturaVar{kPortaAbertura}, s_portaFovVar{kPortaFov};   // teste pausaporta <graus> <fov> (calibrar)
std::atomic<bool>   s_portaVisivel{false}, s_mouseTesteLigado{false};
std::atomic<double> s_mouseTesteY{0};
bool s_portaLogou = false, s_portaMouseLogou = false;
double s_portaMouseX = NAN, s_portaMouseY = NAN;   // ultimo _root._xmouse/_ymouse visto pelas portas

double Num(void* movie, const char* c)
{
    scaleform::Valor v;
    return scaleform::Ler(movie, c, &v) && v.tipo == scaleform::Valor::Num ? v.n : NAN;
}

void ZerarPortas()
{
    for (int i = 0; i < kPortaMax; ++i) { s_portaF[i] = NAN; s_portaRot[i] = NAN; }
    s_portaN = 0; s_portaSel = -1; s_portaMaiorPasso = 0; s_portaFov = 0; s_portaVisivel = false; s_portaLogou = false;
    s_portaMouseX = s_portaMouseY = NAN;
}

// O AccordionMenu escolhe a opcao sob o mouse com slot.hitTest(x, y, true) (HandleMouseMove, chamado pelo C++ do jogo
// fora do tick da tela), e o hitTest do GFx nao bate com o desenho girado com perspectiva: no jogo, MAP/UPGRADES/
// SOCIAL HUB nao eram selecionadas pelo mouse (com giro 0 eram). Entao, quando o mouse mexe, o mod endireita as
// portas, chama o proprio HandleMouseMove (selecao, realce e som como no jogo) e gira de novo antes do desenho.
void PortasRetas(void* movie)
{
    char c[96];
    const int n = s_portaN.load();
    for (int i = 0; i < n && i < kPortaMax; ++i)
        if (!std::isnan(s_portaRot[i]) && s_portaRot[i] != 0.0) {
            snprintf(c, sizeof c, "_root.PauseMenu.mc_slot%d._yrotation", i);
            scaleform::Definir(movie, c, scaleform::Valor::N(0));
        }
}

void Portas(void* movie, float dt)
{
    char c[96];
    if (teste::Quebrado(teste::Q_PAUSA_PORTA)) {   // quebra: tudo reto e nada mais gravado
        for (int i = 0; i < kPortaMax; ++i)
            if (!std::isnan(s_portaRot[i])) {
                snprintf(c, sizeof c, "_root.PauseMenu.mc_slot%d._yrotation", i);
                scaleform::Definir(movie, c, scaleform::Valor::N(0));
                s_portaRot[i] = NAN;
            }
        s_portaVisivel = false;
        return;
    }
    const double nv = Num(movie, "_root.PauseMenu.mNumVisibleSlots");
    if (std::isnan(nv)) { s_portaVisivel = false; return; }
    const int n = std::clamp(static_cast<int>(nv), 0, kPortaMax);
    scaleform::Definir(movie, "_root.PauseMenu._perspfov", scaleform::Valor::N(s_portaFovVar.load()));
    const double fov = Num(movie, "_root.PauseMenu._perspfov");
    s_portaFov = std::isnan(fov) ? 0.0f : static_cast<float>(fov);
    const double mx = Num(movie, "_root._xmouse"), myr = Num(movie, "_root._ymouse");
    if (!std::isnan(mx) && !std::isnan(myr) && (mx != s_portaMouseX || myr != s_portaMouseY)) {
        if (!std::isnan(s_portaMouseX)) {   // no primeiro quadro so guarda (abrir a pausa nao seleciona pelo mouse parado)
            PortasRetas(movie);
            const bool ok = scaleform::Invocar(movie, "_root.PauseMenu.HandleMouseMove", {scaleform::Valor::N(mx), scaleform::Valor::N(myr)});
            if (!s_portaMouseLogou) { s_portaMouseLogou = true; Log("[pausa] portas: mouse pelo HandleMouseMove (%s).", ok ? "ok" : "FALHOU"); }
        }
        s_portaMouseX = mx; s_portaMouseY = myr;
    }
    const double sel = Num(movie, "_root.PauseMenu.mSelectedSlotIndex");
    const double th = Num(movie, "_root.PauseMenu.mTextHeight");
    const int s = std::isnan(sel) ? -1 : static_cast<int>(sel);
    const double passo = 1.0 - std::exp(-std::min(dt > 0 ? static_cast<double>(dt) : 0.0, 1.0 / 30) / kPortaTau);
    float maior = s_portaMaiorPasso;
    for (int i = 0; i < n; ++i) {
        snprintf(c, sizeof c, "_root.PauseMenu.mc_slot%d._y", i);
        const double y = Num(movie, c);
        if (std::isnan(y)) continue;
        const double centro = y + (std::isnan(th) ? 0.0 : th * 0.5);
        const double alvo = i == s ? 1.0 : 0.0;   // so a selecionada (o mouse em cima ja seleciona); sem onda nas vizinhas
        if (std::isnan(s_portaF[i])) s_portaF[i] = alvo;          // primeiro quadro: ja aparece entreaberta
        else s_portaF[i] += (alvo - s_portaF[i]) * passo;
        const double rot = s_portaAberturaVar.load() * (1.0 - s_portaF[i]);
        snprintf(c, sizeof c, "_root.PauseMenu.mc_slot%d._yrotation", i);
        scaleform::Definir(movie, c, scaleform::Valor::N(rot));
        if (!std::isnan(s_portaRot[i])) maior = std::max(maior, static_cast<float>(std::fabs(rot - s_portaRot[i])));
        s_portaRot[i] = rot;
        s_portaY[i] = static_cast<float>(y);
        s_portaCentro[i] = static_cast<float>(centro);
    }
    s_portaMaiorPasso = maior;
    s_portaN = n;
    s_portaSel = s;
    s_portaVisivel = n > 0;
    if (n > 0 && !s_portaLogou) { s_portaLogou = true; Log("[pausa] portas: %d opcoes, selecionada %d.", n, s); }
}

std::mutex s_flashMx;
std::string s_flashCaminho, s_flashValor;
bool s_flashPendente = false, s_flashGrava = false;

void FlashPendente(void* movie)
{
    std::string c, v; bool grava;
    { std::lock_guard<std::mutex> l(s_flashMx); if (!s_flashPendente) return; s_flashPendente = false; c = s_flashCaminho; v = s_flashValor; grava = s_flashGrava; }
    int ok = -1;
    if (grava) {
        char* fim = nullptr; const double d = strtod(v.c_str(), &fim);
        ok = (fim && *fim == 0 && !v.empty()) ? scaleform::Definir(movie, c.c_str(), scaleform::Valor::N(d))
           : (v == "true" || v == "false") ? scaleform::Definir(movie, c.c_str(), scaleform::Valor::B(v == "true"))
           : scaleform::Definir(movie, c.c_str(), scaleform::Valor::T(v.c_str()));
    }
    scaleform::Valor r; const bool lido = scaleform::Ler(movie, c.c_str(), &r);
    Log("[teste] flash %s%s%s (gravou %d): lido %d tipo %d n %.4f s '%s' b %d.", c.c_str(), grava ? " = " : "", grava ? v.c_str() : "",
        ok, lido ? 1 : 0, static_cast<int>(r.tipo), r.n, r.s.c_str(), r.b ? 1 : 0);
}

void Aplicar(void* movie)
{
    using scaleform::Definir;
    using scaleform::Valor;
    if (teste::Quebrado(teste::Q_PAUSA_LAYOUT)) return;
    Definir(movie, "_root.mc_header.mc_inner._x", Valor::N(kDx));
    Definir(movie, "_root.mc_header.mc_inner._y", Valor::N(kDy));
    Definir(movie, "_root.mc_lensflare._yscale", Valor::N(0));   // o risco de brilho nao existe no menu original
    Definir(movie, "_root.mc_info._y", Valor::N(-2000));         // dinheiro do canto: fora da tela
    Definir(movie, "_root.PauseMenu._x", Valor::N(kListaX));
    Definir(movie, "_root.PauseMenu._y", Valor::N(kListaY));
}

// 暂停: quando o _x/_y do mc_cchar nao e o que o mod gravou, foi a animacao (ou a tela nova) que gravou; soma o deslocamento.
void SeguirCChar(void* movie)
{
    if (teste::Quebrado(teste::Q_PAUSA_LAYOUT)) return;
    static const char* const c[2] = {"_root.mc_cchar._x", "_root.mc_cchar._y"};
    const double d[2] = {kDx, kDy};
    for (int i = 0; i < 2; ++i) {
        const double v = Num(movie, c[i]);
        if (std::isnan(v)) continue;
        if (!std::isnan(s_ccharEscrito[i]) && std::fabs(v - s_ccharEscrito[i]) < 0.5) continue;   // ainda e o nosso
        const double w = v + d[i];
        scaleform::Definir(movie, c[i], scaleform::Valor::N(w));
        const double lido = Num(movie, c[i]);
        s_ccharEscrito[i] = std::isnan(lido) ? w : lido;
    }
}

__int64 __fastcall hkTick(void* tela, float dt)
{
    const __int64 r = oTick(tela, dt);
    const bool reabriu = !AbertoAgora();
    s_ultimo = GetTickCount64();
    ++s_quadros;
    if (s_tela.exchange(tela) != tela) { s_aplicado = false; s_ccharEscrito[0] = s_ccharEscrito[1] = NAN; ZerarPortas(); }
    else if (reabriu) ZerarPortas();
    void* movie = scaleform::MovieDaTela(tela);
    if (!movie) return r;
    SeguirCChar(movie);
    Portas(movie, dt);
    FlashPendente(movie);
    // Lista fora do lugar (tela nova, ou o Flash recarregou): grava tudo de novo.
    const double x = Num(movie, "_root.PauseMenu._x");
    if (!std::isnan(x) && std::fabs(x - kListaX) > 1) {
        Aplicar(movie);
        if (!s_aplicado.exchange(true)) Log("[pausa] menu de pausa no formato original (lista em %.0f,%.0f).", kListaX, kListaY);
    }
    auto Guardar = [&](double& d, const char* c) { const double v = Num(movie, c); d = std::isnan(v) ? -99999 : v; };   // JSON sem NaN
    Guardar(s_lista[0], "_root.PauseMenu._x");
    Guardar(s_lista[1], "_root.PauseMenu._y");
    Guardar(s_titulo[0], "_root.mc_header.mc_inner._x");
    Guardar(s_titulo[1], "_root.mc_header.mc_inner._y");
    Guardar(s_infoY, "_root.mc_info._y");
    Guardar(s_cchar[0], "_root.mc_cchar._x");
    Guardar(s_cchar[1], "_root.mc_cchar._y");
    if (std::fabs(s_lista[0] - kListaX) > 1) s_aplicado = false;
    return r;
}

void* __fastcall hkDestruir(void* tela)
{
    void* esperado = tela;
    if (s_tela.compare_exchange_strong(esperado, nullptr)) { s_aplicado = false; s_ccharEscrito[0] = s_ccharEscrito[1] = NAN; ZerarPortas(); }
    return oDestruir(tela);
}

// O filtro da pausa (vermelho, desfoque e zoom) nao liga. O desligar so passa se o ligar passou.
void __fastcall hkLigar(uint32_t tratamento)
{
    if (!teste::Quebrado(teste::Q_PAUSA_EFEITO)) {
        if (s_bloqueados.fetch_add(1) == 0) Log("[pausa] filtro vermelho da pausa bloqueado (tratamento %08X).", tratamento);
        return;
    }
    oLigar(tratamento);
    s_filtro = true;
}

void __fastcall hkDesligar(uint8_t a)
{
    if (!s_filtro.exchange(false)) return;
    oDesligar(a);
}

// So le os passes do desfoque, para o teste.
__int64 __fastcall hkEfeito(void* efeito)
{
    const bool aberto = AbertoAgora();
    const __int64 r = oEfeito(efeito);
    if (aberto) {
        __try { s_passes = static_cast<int>(*reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(efeito) + 88)); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return r;
}

bool Gancho(uintptr_t r, void* det, void** orig)
{
    void* alvo = reinterpret_cast<void*>(game::Base() + r);
    return MH_CreateHook(alvo, det, orig) == MH_OK && MH_EnableHook(alvo) == MH_OK;
}

// ---- fenix em tinta atras da lista (thread de render)
constexpr int   kArteQuadros = 60;
constexpr float kArteQps = 30.0f;
constexpr float kArteRet[4] = {40, 150, 720, 830};   // palco 1920x1080: atras da lista (164, 229)
constexpr float kArteOpacidade = 0.45f;
constexpr ImU32 kArteCor = IM_COL32(255, 140, 60, 255);   // laranja das letras do menu
void*      s_arteTex[kArteQuadros] = {};
int        s_arteN = 0;
bool       s_arteTentou = false, s_arteAntes = false;
ULONGLONG  s_arteDesde = 0;
std::atomic<int>  s_arteQuadro{0};
std::atomic<bool> s_arteVisivel{false};
// degrade escuro da esquerda: deixa a lista mais legivel sem escurecer o resto da cena
constexpr float kEscuroBorda = 0.55f, kEscuroMeio = 0.22f;   // alfa na borda e no meio do caminho
constexpr float kEscuroAte = 0.45f;                           // some em 45% da largura (um pouco antes do meio)
std::atomic<bool> s_escuroVisivel{false};

void Escurecer(ImDrawList* dl, float w, float h, float entra)
{
    auto preto = [&](float a) { return IM_COL32(0, 0, 0, static_cast<int>(255 * a * entra)); };
    const float x1 = w * kEscuroAte * 0.5f, x2 = w * kEscuroAte;   // dois trechos: cai rapido e depois some devagar
    dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(x1, h), preto(kEscuroBorda), preto(kEscuroMeio), preto(kEscuroMeio), preto(kEscuroBorda));
    dl->AddRectFilledMultiColor(ImVec2(x1, 0), ImVec2(x2, h), preto(kEscuroMeio), preto(0), preto(0), preto(kEscuroMeio));
    s_escuroVisivel = true;
}

void CarregarArte()
{
    if (s_arteTentou) return;
    s_arteTentou = true;
    for (int i = 0; i < kArteQuadros; ++i) {
        wchar_t nome[64];
        swprintf_s(nome, L"\\sdcoop_ui\\TATTOO_PHOENIX_%03d.dds", i);
        s_arteTex[i] = placar::CarregarDdsDxt5(g_modDir + nome);
        if (s_arteTex[i]) ++s_arteN;
    }
    if (s_arteN == kArteQuadros) Log("[pausa] fenix em tinta: %d quadros.", s_arteN);
    else Log("[pausa] AVISO: so %d de %d quadros da fenix em sdcoop_ui (rode tools/graficos_do_jogo.py): pausa sem o desenho.", s_arteN, kArteQuadros);
}

} // namespace

namespace pausamenu {

void IniciarGrafico(ID3D11Device* dev) { (void)dev; }   // as texturas vem do placar (mesmo device)

void AjustePorta(double graus, double fov)
{
    s_portaAberturaVar = graus; s_portaFovVar = fov;
    Log("[teste] portas da pausa: abertura %.1f graus, perspectiva %.1f.", graus, fov);
}

void FlashDeTeste(const char* caminho, const char* valor)
{
    std::lock_guard<std::mutex> l(s_flashMx);
    s_flashCaminho = caminho ? caminho : ""; s_flashValor = valor ? valor : ""; s_flashGrava = valor != nullptr; s_flashPendente = true;
}

void MouseDeTeste(bool ligado, double y)
{
    s_mouseTesteY = y;
    s_mouseTesteLigado = ligado;
    Log("[teste] mouse da pausa: %s.", ligado ? "falso" : "de verdade");
}

void Desenhar(ImDrawList* dl, float w, float h)
{
    if (!AbertoAgora()) { s_arteAntes = false; s_arteVisivel = false; s_escuroVisivel = false; s_arteQuadro = 0; return; }
    const ULONGLONG agora = GetTickCount64();
    if (!s_arteAntes) { s_arteAntes = true; s_arteDesde = agora; }
    {
        const float t0 = (agora - s_arteDesde) / 1000.0f;
        if (teste::Quebrado(teste::Q_PAUSA_ESCURO)) s_escuroVisivel = false;
        else Escurecer(dl, w, h, t0 < 0.3f ? t0 / 0.3f : 1.0f);
    }
    CarregarArte();
    if (s_arteN < kArteQuadros || teste::Quebrado(teste::Q_PAUSA_ARTE)) { s_arteVisivel = false; return; }
    const float t = (agora - s_arteDesde) / 1000.0f;
    const int q = t * kArteQps >= kArteQuadros - 1 ? kArteQuadros - 1 : static_cast<int>(t * kArteQps);
    s_arteQuadro = q;
    const float entra = t < 0.3f ? t / 0.3f : 1.0f;
    // palco 1920x1080 -> tela: escala pela altura; centrado quando sobra largura, a esquerda quando falta
    const float sc = h / 1080.0f, ox = w >= 1920.0f * sc ? (w - 1920.0f * sc) * 0.5f : 0.0f;
    const ImU32 cor = (kArteCor & 0x00FFFFFF) | (static_cast<ImU32>(255 * kArteOpacidade * entra) << 24);
    dl->AddImage(reinterpret_cast<ImTextureID>(s_arteTex[q]), ImVec2(ox + kArteRet[0] * sc, kArteRet[1] * sc),
                 ImVec2(ox + kArteRet[2] * sc, kArteRet[3] * sc), ImVec2(0, 0), ImVec2(1, 1), cor);
    s_arteVisivel = true;
}

bool Install()
{
    if (!game::IsKnownBuild()) { Log("[pausa] build desconhecido: menu de pausa original desligado."); return false; }
    if (!Gancho(rva::Pausa_Tick, &hkTick, reinterpret_cast<void**>(&oTick)) ||
        !Gancho(rva::Pausa_Destruir, &hkDestruir, reinterpret_cast<void**>(&oDestruir)) ||
        !Gancho(rva::Efeito_Tick, &hkEfeito, reinterpret_cast<void**>(&oEfeito)) ||
        !Gancho(rva::Efeito_Ligar, &hkLigar, reinterpret_cast<void**>(&oLigar)) ||
        !Gancho(rva::Efeito_Desligar, &hkDesligar, reinterpret_cast<void**>(&oDesligar))) {
        Log("[pausa] falha ao instalar os ganchos do menu de pausa.");
        return false;
    }
    Log("[pausa] menu de pausa original: ganchos instalados.");
    return true;
}

Foto Ler()
{
    Foto f;
    f.aberto = AbertoAgora();
    f.arteTexturas = s_arteN;
    f.arteQuadro = s_arteQuadro.load();
    f.arteVisivel = s_arteVisivel.load() && f.aberto;
    for (int i = 0; i < 4; ++i) f.arteRet[i] = kArteRet[i];
    f.arteOpacidade = kArteOpacidade;
    f.escuroVisivel = s_escuroVisivel.load() && f.aberto;
    f.escuroBorda = kEscuroBorda;
    f.escuroAte = kEscuroAte;
    f.portaVisivel = s_portaVisivel.load() && f.aberto;
    f.portaAbertura = static_cast<float>(s_portaAberturaVar.load());
    f.portaPerspectiva = f.portaVisivel ? s_portaFov.load() : 0.0f;
    f.portaSel = s_portaSel.load();
    f.portaMaiorPasso = s_portaMaiorPasso.load();
    f.portaN = f.portaVisivel ? s_portaN.load() : 0;
    for (int i = 0; i < f.portaN; ++i) {
        f.portaY[i] = s_portaY[i];
        f.portaCentro[i] = s_portaCentro[i];
        f.portaF[i] = std::isnan(s_portaF[i]) ? 0.0f : static_cast<float>(s_portaF[i]);
        f.portaRot[i] = std::isnan(s_portaRot[i]) ? 0.0f : static_cast<float>(s_portaRot[i]);
    }
    f.aplicado = s_aplicado.load();
    f.quadros = s_quadros.load();
    f.lista[0] = s_lista[0]; f.lista[1] = s_lista[1];
    f.titulo[0] = s_titulo[0]; f.titulo[1] = s_titulo[1];
    f.infoY = s_infoY;
    f.passesEfeito = s_passes.load();
    f.cchar[0] = s_cchar[0]; f.cchar[1] = s_cchar[1];
    f.filtroLigado = s_filtro.load();
    f.efeitosBloqueados = s_bloqueados.load();
    return f;
}

} // namespace pausamenu
