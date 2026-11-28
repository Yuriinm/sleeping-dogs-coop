// Placar do TAB. Ver placar.h.
#include "common.h"
#include "placar.h"
#include "proto.h"
#include "net.h"
#include "game.h"
#include "teste.h"
#include "painel.h"
#include "pausa.h"
#include "imgui.h"
#include <d3d11.h>
#include <atomic>
#include <cmath>
#include <mutex>
#include <climits>
#include <cstring>
#include <cfloat>
#include <algorithm>

namespace {

std::mutex   s_mx;
// o que o amigo mandou no ultimo PKT_INFO
bool         s_temInfo = false;
std::string  s_nomeAmigo;
int32_t      s_dinAmigo = INT32_MIN;
uint16_t     s_pingAmigo = 0;
DWORD        s_ultEnvio = 0;

constexpr DWORD kEnvioMs = 1000;
constexpr DWORD kLentoMs = 1500, kCaiuMs = 5000;
constexpr uint32_t kPingLento = 150;

placar::Status StatusAmigo(const net::RemoteInfo& r, uint16_t ping)
{
    if (!r.connected) return placar::Caiu;
    const DWORD sem = GetTickCount() - r.lastRecv;
    if (sem > kCaiuMs) return placar::Caiu;
    if (sem > kLentoMs || ping >= kPingLento) return placar::Lento;
    return placar::Conectado;
}

} // namespace

namespace placar {

const char* TextoStatus(Status s)
{
    return s == Conectado ? "CONNECTED" : s == Lento ? "LAGGING" : s == Sozinho ? "SOLO" : "DISCONNECTED";
}

std::vector<Linha> Linhas()
{
    std::vector<Linha> v;
    const net::Mode m = net::GetMode();
    const net::RemoteInfo& r = net::Remote();
    Linha eu, amigo;
    eu.local = true;
    eu.nome = g_cfg.playerName;
    int32_t d = 0;
    eu.temDinheiro = game::LerDinheiro(d);
    eu.dinheiro = d;
    if (m == net::Mode::Off || !r.connected) {   // sem sessao: o quadro mostra so este jogador
        eu.pos = 1;
        eu.status = Sozinho;
        v.push_back(eu);
        return v;
    }
    std::lock_guard<std::mutex> g(s_mx);
    eu.ping = static_cast<uint16_t>(r.pingMs > 65535 ? 65535 : r.pingMs);
    eu.status = Conectado;
    amigo.nome = r.name[0] ? std::string(r.name) : s_nomeAmigo;   // HELLO tem o nome inteiro (32); o PKT_INFO corta em 16
    amigo.temDinheiro = s_temInfo && s_dinAmigo != INT32_MIN;
    amigo.dinheiro = amigo.temDinheiro ? s_dinAmigo : 0;
    amigo.ping = s_temInfo ? s_pingAmigo : eu.ping;
    amigo.status = StatusAmigo(r, amigo.ping);
    const bool souHost = m == net::Mode::Host;
    eu.pos = souHost ? 1 : 2;
    amigo.pos = souHost ? 2 : 1;
    if (souHost) { v.push_back(eu); v.push_back(amigo); }
    else         { v.push_back(amigo); v.push_back(eu); }
    return v;
}

void Receber(const uint8_t* data, size_t len)
{
    if (len < sizeof(proto::PktInfo)) return;
    proto::PktInfo p;
    memcpy(&p, data, sizeof(p));
    p.nome[sizeof(p.nome) - 1] = 0;
    std::lock_guard<std::mutex> g(s_mx);
    if (!s_temInfo) Log("[placar] primeiro PKT_INFO do amigo: '%s', dinheiro %d, ping %u ms.", p.nome, p.dinheiro, p.pingMs);
    s_temInfo = true;
    s_nomeAmigo = p.nome;
    s_dinAmigo = p.dinheiro;
    s_pingAmigo = p.pingMs;
}

void Desconectou()
{
    std::lock_guard<std::mutex> g(s_mx);
    s_temInfo = false; s_nomeAmigo.clear(); s_dinAmigo = INT32_MIN; s_pingAmigo = 0;
}

void PegarSaida(std::vector<std::vector<uint8_t>>& out)
{
    const net::RemoteInfo& r = net::Remote();
    const DWORD agora = GetTickCount();
    if (agora - s_ultEnvio < kEnvioMs) return;
    s_ultEnvio = agora;
    if (teste::Quebrado(teste::Q_PLACAR_INFO)) return;
    proto::PktInfo p{};
    p.type = proto::PKT_INFO;
    strncpy_s(p.nome, g_cfg.playerName, _TRUNCATE);
    int32_t d = 0;
    p.dinheiro = game::LerDinheiro(d) ? d : INT32_MIN;
    p.pingMs = static_cast<uint16_t>(r.pingMs > 65535 ? 65535 : r.pingMs);
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&p);
    out.emplace_back(b, b + sizeof(p));
}

} // namespace placar

// =====================================================================================================
// Quadro do TAB: desenhado do zero com as texturas do jogo (sdcoop_ui\, tools/graficos_do_jogo.py) e as
// fontes do painel. Medidas do esboco docs/prints/placar_esboco.png em 1280x720, vezes k = altura / 720.
// =====================================================================================================
namespace {

enum Tex { T_MOLDURA, T_DESTAQUE, T_SELO, T_EU, T_AMIGO, T_CONEXAO, T_DINHEIRO, T_N };
const char* const kNomesTex[T_N] = { "BACKING_9SLICE_DIALOG", "BACKING_9SLICE_FILL", "CCHAR_SOCIAL_HUB",
    "ICON_SOCIALHUB_AVATARPLAYER", "ICON_SOCIALHUB_AVATARFRIEND", "ICON_SOCIALHUB_CONNECTION", "ICON_GLOBAL_MONEY" };
const char* const kTitulo = "PLAYERS IN SESSION";

ID3D11Device*             s_dev = nullptr;
ID3D11ShaderResourceView* s_tex[T_N] = {};
ImVec2                    s_tamTex[T_N] = {};
bool                      s_tentouTex = false;
int                       s_nTex = 0;
std::atomic<bool>         s_aberto{false};
std::atomic<uint64_t>     s_quadros{0}, s_teclas{0}, s_mMapa{0};
std::atomic<uint64_t>     s_abertoEm{0};        // GetTickCount64 do 1o quadro desenhado depois de abrir (0 = ainda nao)
float                     s_animInicio = -1;    // progresso da animacao no 1o quadro (teste: tem que comecar perto de 0)
float                     s_anim = 0;           // progresso da ultima linha no ultimo quadro (1 = terminou)
std::atomic<uint64_t>     s_dinQuadro{0};       // quadro (s_quadrosHud) em que o dinheiro foi desenhado
std::atomic<uint64_t>     s_quadrosHud{0};
std::string               s_dinTexto;
float                     s_dinRet[4] = {};
std::mutex                s_mxTela;
std::vector<std::string>  s_linhasTela;
float                     s_ret[4] = {};
int                       s_texturasUsadas = 0;
std::vector<float>        s_tamTela;          // tamanhos de letra do ultimo desenho, em unidades de 720
int                       s_fotos = 0;        // espacos de foto desenhados (1 por jogador)

ID3D11ShaderResourceView* CarregarDds(const std::wstring& p, ImVec2& tam)
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"rb") != 0 || !f) return nullptr;
    std::vector<uint8_t> d;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) d.insert(d.end(), buf, buf + n);
    fclose(f);
    if (d.size() < 128 || memcmp(d.data(), "DDS ", 4) != 0 || memcmp(d.data() + 84, "DXT5", 4) != 0) return nullptr;
    uint32_t h = 0, w = 0;
    memcpy(&h, d.data() + 12, 4);
    memcpy(&w, d.data() + 16, 4);
    if (!w || !h || w > 4096 || h > 4096) return nullptr;
    const UINT pitch = ((w + 3) / 4) * 16;
    if (d.size() < 128 + static_cast<size_t>(pitch) * ((h + 3) / 4)) return nullptr;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1; td.Format = DXGI_FORMAT_BC3_UNORM;
    td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA sd{ d.data() + 128, pitch, 0 };
    ID3D11Texture2D* t = nullptr;
    if (FAILED(s_dev->CreateTexture2D(&td, &sd, &t)) || !t) return nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    s_dev->CreateShaderResourceView(t, nullptr, &srv);
    t->Release();
    tam = ImVec2(static_cast<float>(w), static_cast<float>(h));
    return srv;
}

void CarregarTexturas()
{
    if (s_tentouTex || !s_dev) return;
    s_tentouTex = true;
    std::string faltam;
    for (int i = 0; i < T_N; ++i) {
        std::wstring nome(kNomesTex[i], kNomesTex[i] + strlen(kNomesTex[i]));
        s_tex[i] = CarregarDds(g_modDir + L"\\sdcoop_ui\\" + nome + L".dds", s_tamTex[i]);
        if (s_tex[i]) ++s_nTex; else faltam += std::string(" ") + kNomesTex[i];
    }
    if (faltam.empty()) Log("[placar] %d texturas do jogo carregadas (sdcoop_ui).", s_nTex);
    else Log("[placar] AVISO: faltam texturas em sdcoop_ui (rode tools/graficos_do_jogo.py):%s. O quadro sai so com cores.", faltam.c_str());
}

ImTextureID Id(ID3D11ShaderResourceView* t) { return reinterpret_cast<ImTextureID>(t); }

// Moldura 9-slice: canto c (pixels da textura) desenhado com cd pixels na tela.
void NoveFatias(ImDrawList* dl, int t, ImVec2 a, ImVec2 b, float c, float cd, ImU32 cor)
{
    const ImVec2 ts = s_tamTex[t];
    const float ux[4] = { 0, c / ts.x, 1 - c / ts.x, 1 }, uy[4] = { 0, c / ts.y, 1 - c / ts.y, 1 };
    const float dx[4] = { a.x, a.x + cd, b.x - cd, b.x }, dy[4] = { a.y, a.y + cd, b.y - cd, b.y };
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            dl->AddImage(Id(s_tex[t]), ImVec2(dx[i], dy[j]), ImVec2(dx[i + 1], dy[j + 1]), ImVec2(ux[i], uy[j]), ImVec2(ux[i + 1], uy[j + 1]), cor);
}

std::vector<float> s_tamQuadro;   // tamanho de cada texto do quadro neste desenho (teste: letra de um tamanho so)

void Txt(ImDrawList* dl, ImFont* f, float tam, float x, float y, ImU32 cor, const char* t)
{
    if (!f) f = ImGui::GetFont();
    s_tamQuadro.push_back(tam);
    dl->AddText(f, tam, ImVec2(std::floor(x + 1), std::floor(y + 1)), IM_COL32(0, 0, 0, 150 * ((cor >> 24) & 0xFF) / 255), t);
    dl->AddText(f, tam, ImVec2(std::floor(x), std::floor(y)), cor, t);
}

std::string Maiusculas(std::string s)
{
    for (char& c : s) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

std::string Dinheiro(const placar::Linha& l)
{
    if (!l.temDinheiro) return "-";
    const bool neg = l.dinheiro < 0;
    std::string n = std::to_string(neg ? -static_cast<int64_t>(l.dinheiro) : static_cast<int64_t>(l.dinheiro));
    for (int i = static_cast<int>(n.size()) - 3; i > 0; i -= 3) n.insert(static_cast<size_t>(i), ",");
    return std::string(neg ? "-$" : "$") + n;
}

ImU32 CorStatus(placar::Status s)
{
    return s == placar::Conectado ? IM_COL32(89, 255, 115, 255) : s == placar::Lento ? IM_COL32(255, 217, 51, 255)
         : s == placar::Sozinho ? IM_COL32(170, 170, 170, 255) : IM_COL32(255, 70, 60, 255);
}

} // namespace

namespace placar {

void Abrir()
{
    if (s_aberto.load()) return;
    s_abertoEm = 0;   // a animacao comeca no 1o quadro desenhado
    s_aberto = true;
    Log("[placar] aberto.");
}
void Fechar() { if (s_aberto.exchange(false)) Log("[placar] fechado."); }
bool Aberto() { return s_aberto.load(); }
void* Avatar(bool eu)
{
    CarregarTexturas();
    return s_tex[eu ? T_EU : T_AMIGO];
}

void IniciarGrafico(ID3D11Device* dev) { s_dev = dev; }

void* CarregarDdsDxt5(const std::wstring& caminho, float* w, float* h)
{
    if (!s_dev) return nullptr;
    ImVec2 tam;
    ID3D11ShaderResourceView* t = CarregarDds(caminho, tam);
    if (t && w) *w = tam.x;
    if (t && h) *h = tam.y;
    return t;
}
void ContarTecla() { ++s_teclas; }
void ContarMapaM() { ++s_mMapa; }

// Lista no canto superior esquerdo: faixa do titulo e 1 linha por jogador (foto | nome | dinheiro | ping | status).
// Todo texto usa a mesma fonte e o mesmo tamanho. Unidades de 1280x720 vezes k = h/720.
void Desenhar(ImDrawList* dl, float w, float h)
{
    if (!s_aberto.load() || h <= 0 || w <= 0) return;
    CarregarTexturas();
    const bool tex = s_nTex == T_N && !teste::Quebrado(teste::Q_PLACAR_TEXTURA);
    ImFont *fTit = nullptr, *fTxt = nullptr;
    painel::Fontes(fTit, fTxt);
    ImFont* fonte = fTit ? fTit : ImGui::GetFont();
    const float k = h / 720.0f;
    const float letra = 17 * k, faixa = 28 * k, alt = 26 * k, vao = 2 * k, pad = 6 * k, col = 10 * k, ic = 13 * k;
    const float x0 = std::floor(16 * k), y0 = std::floor(16 * k);
    auto Larg = [&](const std::string& t) { return fonte->CalcTextSizeA(letra, FLT_MAX, 0, t.c_str()).x; };
    const float altLetra = fonte->CalcTextSizeA(letra, FLT_MAX, 0, "A").y;
    const ImU32 ouro = IM_COL32(255, 214, 140, 255), branco = IM_COL32(240, 240, 240, 255);

    // abrir: cada parte entra deslizando 40 px da esquerda e aparecendo em 180 ms (a faixa primeiro, cada linha 60 ms depois)
    const uint64_t agora = GetTickCount64();
    uint64_t t0 = s_abertoEm.load();
    if (!t0) { t0 = agora; s_abertoEm = agora; s_animInicio = -1; }
    const float desde = static_cast<float>(agora - t0);
    const bool semAnim = teste::Quebrado(teste::Q_PLACAR_ANIM);
    auto Prog = [&](float atraso) {
        if (semAnim) return 1.0f;
        const float t = std::min(1.0f, std::max(0.0f, (desde - atraso) / 180.0f));
        return 1 - (1 - t) * (1 - t) * (1 - t);
    };
    auto Alfa = [](ImU32 c, float e) { return (c & 0x00FFFFFFu) | (static_cast<ImU32>(((c >> 24) & 0xFF) * e) << 24); };
    const float desliza = 40 * k;

    // textos das linhas e largura de cada coluna (minimos fixos para o quadro nao pular)
    const std::vector<Linha> ls = Linhas();
    struct T { std::string nome, din, ping; const char* st; const Linha* l; };
    std::vector<T> ts;
    float lNome = 70 * k, lDin = Larg("$999,999"), lPing = Larg("999 ms");
    const float lSt = Larg("DISCONNECTED");
    for (size_t i = 0; i < ls.size() && i < 2; ++i) {
        const std::string ping = ls[i].status == Sozinho ? "-" : std::to_string(ls[i].ping) + " ms";
        T t{ Maiusculas(ls[i].nome), Dinheiro(ls[i]), ping, TextoStatus(ls[i].status), &ls[i] };
        lNome = std::max(lNome, Larg(t.nome));
        lDin = std::max(lDin, Larg(t.din));
        lPing = std::max(lPing, Larg(t.ping));
        ts.push_back(t);
    }
    const float cNome = x0 + alt + pad, cIcDin = cNome + lNome + col, cDin = cIcDin + ic + 3 * k;
    const float cPing = cDin + lDin + col, cIcSt = cPing + lPing + col, cSt = cIcSt + ic + 3 * k;
    const std::string cont = "(" + std::to_string(ts.size()) + "/2)";
    const float W = std::max(cSt + lSt + pad - x0, pad + Larg(kTitulo) + 3 * col + Larg(cont) + pad);
    const float x1 = x0 + W, yLin = y0 + faixa;
    const float y1 = yLin + static_cast<float>(ts.size()) * (alt + vao);
    auto Meio = [&](float yTopo, float a) { return yTopo + (a - altLetra) * 0.5f; };

    s_tamQuadro.clear();
    // faixa do titulo
    const float eF = Prog(0), fx = -(1 - eF) * desliza;
    if (s_animInicio < 0) s_animInicio = eF;
    dl->AddRectFilled(ImVec2(x0 + fx, y0), ImVec2(x1 + fx, yLin), Alfa(IM_COL32(18, 14, 10, 235), eF));
    if (tex) NoveFatias(dl, T_MOLDURA, ImVec2(x0 + fx, y0), ImVec2(x1 + fx, yLin), 90, 11 * k, Alfa(IM_COL32(255, 255, 255, 242), eF));
    else dl->AddRect(ImVec2(x0 + fx, y0), ImVec2(x1 + fx, yLin), Alfa(IM_COL32(230, 120, 40, 230), eF), 0, 0, 1.5f * k);
    Txt(dl, fonte, letra, x0 + fx + pad + 4 * k, Meio(y0, faixa), Alfa(ouro, eF), kTitulo);
    Txt(dl, fonte, letra, x1 + fx - pad - 4 * k - Larg(cont), Meio(y0, faixa), Alfa(branco, eF), cont.c_str());
    float eUlt = eF;

    std::vector<std::string> tela;
    int fotos = 0;
    for (size_t i = 0; i < ts.size(); ++i) {
        const T& t = ts[i];
        const Linha& l = *t.l;
        const float y = yLin + static_cast<float>(i) * (alt + vao), ym = Meio(y, alt), yi = y + (alt - ic) * 0.5f;
        const float e = Prog(60.0f * static_cast<float>(i + 1)), dx = -(1 - e) * desliza;
        const float a0 = x0 + dx, a1 = x1 + dx;
        eUlt = e;
        // as duas linhas pretas transparentes; a deste jogo com um brilho leve por cima
        dl->AddRectFilled(ImVec2(a0, y), ImVec2(a1, y + alt), Alfa(IM_COL32(0, 0, 0, 215), e));
        if (l.local) {
            if (tex) dl->AddImage(Id(s_tex[T_DESTAQUE]), ImVec2(a0, y), ImVec2(a1, y + alt), ImVec2(0, 0), ImVec2(1, 1), Alfa(IM_COL32(255, 255, 255, 46), e));
            else dl->AddRectFilled(ImVec2(a0, y), ImVec2(a1, y + alt), Alfa(IM_COL32(255, 255, 255, 25), e));
        }
        // espaco da foto: hoje o icone do jogador; depois, o retrato do personagem escolhido
        dl->AddRectFilled(ImVec2(a0, y), ImVec2(a0 + alt, y + alt), Alfa(IM_COL32(40, 34, 26, 255), e));
        dl->AddRect(ImVec2(a0, y), ImVec2(a0 + alt, y + alt), Alfa(IM_COL32(150, 110, 50, 255), e), 0, 0, std::max(1.0f, k));
        ++fotos;
        if (tex) {
            const float m = 4 * k;
            dl->AddImage(Id(s_tex[l.local ? T_EU : T_AMIGO]), ImVec2(a0 + m, y + m), ImVec2(a0 + alt - m, y + alt - m),
                         ImVec2(0, 0), ImVec2(1, 1), Alfa(IM_COL32(255, 255, 255, 230), e));
            dl->AddImage(Id(s_tex[T_DINHEIRO]), ImVec2(cIcDin + dx, yi), ImVec2(cIcDin + dx + ic, yi + ic), ImVec2(0, 0), ImVec2(1, 1), Alfa(IM_COL32(255, 255, 255, 255), e));
            dl->AddImage(Id(s_tex[T_CONEXAO]), ImVec2(cIcSt + dx, yi), ImVec2(cIcSt + dx + ic, yi + ic), ImVec2(0, 0), ImVec2(1, 1), Alfa(CorStatus(l.status), e));
        } else {
            dl->AddCircleFilled(ImVec2(cIcSt + dx + ic * 0.5f, yi + ic * 0.5f), ic * 0.4f, Alfa(CorStatus(l.status), e));
        }
        Txt(dl, fonte, letra, cNome + dx, ym, Alfa(branco, e), t.nome.c_str());
        Txt(dl, fonte, letra, cDin + dx, ym, Alfa(ouro, e), t.din.c_str());
        Txt(dl, fonte, letra, cPing + dx, ym, Alfa(branco, e), t.ping.c_str());
        Txt(dl, fonte, letra, cSt + dx, ym, Alfa(branco, e), t.st);
        tela.push_back(t.nome + " | " + t.din + " | " + t.ping + " | " + t.st);
    }
    {
        std::lock_guard<std::mutex> g(s_mxTela);
        s_linhasTela.swap(tela);
        s_ret[0] = x0 / w; s_ret[1] = y0 / h; s_ret[2] = x1 / w; s_ret[3] = y1 / h;
        s_texturasUsadas = tex ? s_nTex : 0;
        s_tamTela.clear();
        for (float v : s_tamQuadro) s_tamTela.push_back(std::round(v / k * 10) / 10);
        s_fotos = fotos;
        s_anim = eUlt;
    }
    ++s_quadros;
}

// O minimapa do HUD fica no canto inferior esquerdo (em 1280x720: centro x 168, borda de baixo em y 668).
// O dinheiro vai centrado embaixo dele, no espaco ate a borda da tela. Unidades de 720 (k = h/720).
void DesenharDinheiro(ImDrawList* dl, float w, float h)
{
    ++s_quadrosHud;
    if (h <= 0 || w <= 0 || !game::LocalPlayer() || pausa::MenuOpen() || teste::Quebrado(teste::Q_DINHEIRO_HUD)) return;
    int32_t d = 0;
    if (!game::LerDinheiro(d)) return;
    CarregarTexturas();
    ImFont *fTit = nullptr, *fTxt = nullptr;
    painel::Fontes(fTit, fTxt);
    ImFont* fonte = fTit ? fTit : ImGui::GetFont();
    const float k = h / 720.0f, letra = 20 * k, ic = 18 * k, vao = 5 * k;
    placar::Linha l;
    l.temDinheiro = true;
    l.dinheiro = d;
    const std::string txt = "HK " + Dinheiro(l);
    const ImVec2 ts = fonte->CalcTextSizeA(letra, FLT_MAX, 0, txt.c_str());
    const float larg = ic + vao + ts.x, cx = 168 * k, yTopo = 676 * k;
    const float x0 = std::floor(cx - larg * 0.5f), alt = std::max(ic, ts.y);
    const float yi = yTopo + (alt - ic) * 0.5f, yt = yTopo + (alt - ts.y) * 0.5f;
    if (s_tex[T_DINHEIRO]) {
        dl->AddImage(Id(s_tex[T_DINHEIRO]), ImVec2(x0 + 1, yi + 1), ImVec2(x0 + ic + 1, yi + ic + 1), ImVec2(0, 0), ImVec2(1, 1), IM_COL32(0, 0, 0, 150));
        dl->AddImage(Id(s_tex[T_DINHEIRO]), ImVec2(x0, yi), ImVec2(x0 + ic, yi + ic));
    }
    Txt(dl, fonte, letra, x0 + ic + vao, yt, IM_COL32(245, 236, 210, 255), txt.c_str());
    std::lock_guard<std::mutex> g(s_mxTela);
    s_dinTexto = txt;
    s_dinRet[0] = x0 / w; s_dinRet[1] = yTopo / h; s_dinRet[2] = (x0 + larg) / w; s_dinRet[3] = (yTopo + alt) / h;
    s_dinQuadro = s_quadrosHud.load();
}

Foto Ler()
{
    Foto f;
    f.aberto = s_aberto.load();
    f.quadros = s_quadros.load();
    f.teclasPassadas = s_teclas.load();
    f.mParaMapa = s_mMapa.load();
    f.titulo = kTitulo;
    std::lock_guard<std::mutex> g(s_mxTela);
    f.texturas = s_texturasUsadas;
    if (f.aberto) f.linhasNaTela = s_linhasTela;
    memcpy(f.retangulo, s_ret, sizeof(s_ret));
    f.tamanhosLetra = s_tamTela;
    f.fotos = s_fotos;
    f.animInicio = s_animInicio;
    f.anim = s_anim;
    f.dinVisivel = s_dinQuadro.load() + 2 >= s_quadrosHud.load() && s_dinQuadro.load() != 0;
    f.dinTexto = s_dinTexto;
    memcpy(f.dinRet, s_dinRet, sizeof(s_dinRet));
    return f;
}

} // namespace placar
