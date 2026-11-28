// Tela CO-OP MODE (imagem de referencia docs/prints/coop_referencia.webp): abas LOBBY / OPTIONS / INVITE FRIENDS /
// FRIEND LIST, lista PLAYERS com a coroa do host, coluna da direita (GAME MODE, MAP, PLAYERS NEEDED, SAVE ou
// CHARACTER) e os botoes START GAME (READY no convidado) e LEAVE LOBBY. Desenhada pelo overlay (ImGui) por cima
// da Options_Game que o mod empilha (telacoop.cpp), com as fontes e os icones do jogo.
// Medidas: docs/prints/mock_tela_coop_*.png (tools/mock_tela_coop.ps1), em unidades da referencia 1672x941:
// tudo vezes s = altura / 941, centrado na largura.
// Threads: Desenhar/TickRede/console na de render; Entrada na da janela. Tudo com s_mx.
#include "common.h"
#include "painel.h"
#include "menu.h"
#include "net.h"
#include "descoberta.h"
#include "overlay.h"
#include "placar.h"
#include "saves.h"
#include "teste.h"
#include "sala.h"
#include "telacoop.h"
#include "imgui.h"
#include <d3d11.h>
#include <ws2tcpip.h>
#include <mutex>
#include <atomic>
#include <cmath>

namespace {

enum AbaT { ABA_LOBBY, ABA_OPCOES, ABA_CONVIDAR, ABA_LISTA, kAbas };
const char* const kNomesAba[kAbas] = { "LOBBY", "OPTIONS", "INVITE FRIENDS", "FRIEND LIST" };
const char* const kPersonagens[] = { "WEI SHEN", "JACKIE MA", "WINSTON CHU", "CONROY WU", "SONNY", "VINCENT", "DOGEYES" };
constexpr int kNPersonagens = static_cast<int>(sizeof(kPersonagens) / sizeof(kPersonagens[0]));

enum Acao { A_NADA, A_SAVE, A_PERSONAGEM, A_COMECAR, A_PRONTO, A_SAIR, A_NOME, A_IP, A_PARTIDA };
struct Linha { std::string texto, valor; bool ativa; Acao acao; int arg; };

std::recursive_mutex s_mx;
bool         s_aberto = false;
AbaT         s_aba = ABA_LOBBY;
int          s_sel = 1;
bool         s_editando = false;
Acao         s_campo = A_NADA;       // o que esta sendo editado (A_NOME ou A_IP)
std::string  s_texto;
std::string  s_ipDigitado;           // JOIN BY IP
std::string  s_ultimaOp;
std::string  s_alvo;                 // "ip:porta" da ultima conexao pedida (entrar de novo na mesma sala nao derruba)
std::string  s_ipLocal;              // INVITE FRIENDS (o 26.* do Radmin, se tiver)
std::vector<descoberta::Partida> s_partidas;   // aba FRIEND LIST (atualiza a cada 0,5 s)
ULONGLONG    s_ultPartidas = 0;
// retangulos do ultimo quadro (mouse e ponte), em pixels
std::vector<ImVec4> s_retLinhas;
ImVec4       s_retAbas[kAbas] = {};
ImVec4       s_retPainel = {}, s_retBotoes[2] = {};
float        s_w = 1, s_h = 1;
// lobby
struct Jogador { std::string nome; bool host, pronto, eu; int ping; };
struct Lobby { bool aberto = false; std::string sessao, jogadores, historia; std::vector<std::string> vagas; std::vector<Jogador> lista; };
Lobby        s_lobby;
std::string  s_historiaChave, s_historiaTexto;   // do save mais recente (host)
std::string  s_historiaHost;                     // chave mandada pelo host (convidado)
// rede pedida pelo painel (roda em TickRede)
std::atomic<bool> s_pedHospedar{false}, s_pedSairSala{false};
std::string  s_pedConectarIp;
int          s_pedConectarPorta = 0;
constexpr size_t kMaxNome = 16, kMaxIp = 21;

// graficos
ImFont*      s_fTitulo = nullptr;   // DIN Condensed
ImFont*      s_fTexto = nullptr;    // Proxima Nova
ImFont*      s_fChines = nullptr;   // Microsoft YaHei (so as 4 letras do titulo)
float        s_alfa = 1.0f;         // animacao de entrada (telacoop::Entrada)
// Fundo do painel e das abas translucido: atras da Options_Game o jogo continua tocando o video do menu principal
// (FE_Main_Menu_Loop: o dragao e a fenix) e a tatuagem animada do Guan Yu (mc_tattoo). Com 222 nao se via nada.
constexpr int kFundoPainel = 165, kFundoOpaco = 222;
int FundoPainel() { return teste::Quebrado(teste::Q_FUNDO) ? kFundoOpaco : kFundoPainel; }
std::string  s_aviso;
ULONGLONG    s_avisoDesde = 0;
constexpr ULONGLONG kAvisoMs = 12000;

bool PodeComecar() { return (!sala::Baixando() || teste::Quebrado(teste::Q_SAVE_CINZA)) && sala::TodosProntos(); }
const std::string& AvisoAtual() { static const std::string vazio; return GetTickCount64() - s_avisoDesde < kAvisoMs ? s_aviso : vazio; }

std::string Maiusculas(std::string s)
{
    for (char& c : s) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    return s;
}

std::string NomeLocal() { return g_cfg.playerName; }
bool Convidado() { return net::GetMode() == net::Mode::Client; }
bool EmSessao() { return net::GetMode() != net::Mode::Off || descoberta::Anunciando(); }

int IndicePersonagem(const char* nome)
{
    for (int i = 0; i < kNPersonagens; ++i) if (!_stricmp(kPersonagens[i], nome)) return i;
    return 0;
}
// O host e sempre o WEI SHEN; o convidado escolhe (sem efeito no jogo por enquanto).
const char* PersonagemAtual() { return Convidado() ? kPersonagens[IndicePersonagem(g_cfg.personagem)] : kPersonagens[0]; }

// --- momento da historia: titulo do save (cabecalho +0x10), so leitura -------------------------------
std::string TraduzirHistoria(const std::string& chave)
{
    if (chave.empty()) return "";
    if (chave == "NEW CAMPAIGN") return chave;
    const char* k = chave.c_str();
    if (*k == '$') ++k;
    return menu::Traduzir(k);
}

void AtualizarHistoriaLocal()
{
    const auto lista = saves::Listar();
    const std::string k = lista.empty() ? "" : lista[0].chaveHistoria;
    if (k == s_historiaChave && !s_historiaTexto.empty()) return;
    s_historiaChave = k;
    s_historiaTexto = TraduzirHistoria(k);
    descoberta::DefinirHistoria(k.c_str());
    Log("[painel] momento da historia: %s = \"%s\".", k.c_str(), s_historiaTexto.c_str());
}

std::string TextoSave(int e)
{
    if (e < 0) return "-";
    if (e == 0) return "NEW CAMPAIGN";
    if (e == saves::kSlots + 1) return "AUTOSAVE";
    return "SLOT " + std::to_string(e);
}

// --- linhas de cada aba ----------------------------------------------------------------------------
std::string ValorPartida(const descoberta::Partida& p)
{
    char v[32];
    if (!p.versaoOk) strcpy_s(v, "WRONG VERSION");
    else if (p.estado == 2) strcpy_s(v, "IN PROGRESS");
    else sprintf_s(v, "LOBBY (%u/2)", p.jogadores);
    return v;
}

std::string Cursor() { return ((GetTickCount64() / 500) % 2 == 0) ? "_" : " "; }

std::vector<Linha> Linhas()
{
    std::vector<Linha> v;
    if (!s_aberto) return v;
    switch (s_aba) {
    case ABA_LOBBY:
        if (teste::Quebrado(teste::Q_MENU_TELA)) break;
        if (Convidado()) {
            const bool conectado = net::Remote().connected;
            v.push_back({ "CHARACTER", PersonagemAtual(), true, A_PERSONAGEM, 0 });
            v.push_back({ sala::ProntoLocal() ? "NOT READY" : "READY", "", conectado, A_PRONTO, 0 });
        } else {
            const bool host = net::GetMode() == net::Mode::Host;
            v.push_back({ "SAVE", TextoSave(sala::Escolhido()), host, A_SAVE, 0 });
            v.push_back({ "START GAME", "", host && PodeComecar(), A_COMECAR, 0 });   // cinza ate o convidado READY
        }
        v.push_back({ "LEAVE LOBBY", "", true, A_SAIR, 0 });
        break;
    case ABA_OPCOES:
        v.push_back({ "NAME", s_editando && s_campo == A_NOME ? s_texto + Cursor() : NomeLocal(), true, A_NOME, 0 });
        break;
    case ABA_CONVIDAR:
        v.push_back({ "YOUR IP", (s_ipLocal.empty() ? std::string("-") : s_ipLocal) + ":" + std::to_string(g_cfg.port), false, A_NADA, 0 });
        v.push_back({ "JOIN BY IP", s_editando && s_campo == A_IP ? s_texto + Cursor() : s_ipDigitado, true, A_IP, 0 });
        break;
    case ABA_LISTA:
        for (size_t i = 0; i < s_partidas.size() && i < 6; ++i)
            v.push_back({ Maiusculas(s_partidas[i].nome) + "'S SESSION", ValorPartida(s_partidas[i]), s_partidas[i].versaoOk, A_PARTIDA, static_cast<int>(i) });
        if (v.empty()) v.push_back({ "NO GAMES FOUND", "", false, A_NADA, 0 });
        break;
    default: break;
    }
    return v;
}

std::string TextoLinha(const Linha& l)
{
    if (l.acao == A_PARTIDA) return l.texto + " \u2014 " + l.valor;
    if (!l.valor.empty() || l.acao == A_IP || l.acao == A_NOME) return l.texto + ": " + l.valor;
    return l.texto;
}

void PrimeiraAtiva(int preferida)
{
    const auto ls = Linhas();
    const int n = static_cast<int>(ls.size());
    s_sel = preferida < n && preferida >= 0 && ls[preferida].ativa ? preferida : 0;
    while (s_sel < n && !ls[s_sel].ativa) ++s_sel;
    if (s_sel >= n) s_sel = preferida < n ? preferida : 0;
}

void IrPara(AbaT a)
{
    if (s_aba == ABA_LISTA && a != ABA_LISTA) descoberta::Procurar(false);
    if (a == ABA_LISTA && (s_aba != ABA_LISTA || !s_aberto)) { descoberta::Procurar(true); s_partidas.clear(); s_ultPartidas = 0; }
    if (a == ABA_CONVIDAR) s_ipLocal = descoberta::IpLocal();
    s_aba = a;
    s_editando = false;
    if (a == ABA_LOBBY) s_sel = 1;   // LOBBY abre no START GAME / READY (mesmo cinza: a sala ainda sobe e LEAVE nao pode ficar no Enter)
    else PrimeiraAtiva(0);
}

void Mover(int d)
{
    const auto ls = Linhas();
    const int n = static_cast<int>(ls.size());
    if (!n) return;
    int i = s_sel;
    for (int k = 0; k < n; ++k) {
        i = (i + d + n) % n;
        if (ls[i].ativa) { s_sel = i; return; }
    }
}

// --- edicao (NAME e JOIN BY IP) ---------------------------------------------------------------------
void ComecarEdicao(Acao campo)
{
    s_campo = campo;
    s_texto = campo == A_NOME ? std::string(g_cfg.playerName) : std::string();   // IP novo: comeca vazio
    s_editando = true;
    s_ultimaOp = campo == A_NOME ? "coop_nome" : "coop_ip";
    Log("[painel] editando %s.", campo == A_NOME ? "o nome" : "o IP");
}

void Entrar(const std::string& ip, int porta, const std::string& historia);

void TerminarEdicao(bool gravar)
{
    std::string t = s_texto;
    while (!t.empty() && t.back() == ' ') t.pop_back();
    while (!t.empty() && t.front() == ' ') t.erase(t.begin());
    s_editando = false;
    if (!gravar) { Log("[painel] edicao cancelada."); return; }
    if (s_campo == A_IP) {
        s_ipDigitado = t;
        const size_t k = t.find(':');
        const std::string ip = t.substr(0, k);
        const int porta = k == std::string::npos ? g_cfg.port : atoi(t.c_str() + k + 1);
        in_addr a{};
        if (ip.empty() || porta <= 0 || porta > 65535 || inet_pton(AF_INET, ip.c_str(), &a) != 1) { Log("[painel] JOIN BY IP: \"%s\" nao e um IP.", t.c_str()); return; }
        if (teste::Quebrado(teste::Q_JOIN_IP)) { Log("[painel] (quebra joinip) JOIN BY IP ignorado."); return; }
        Entrar(ip, porta, "");
        return;
    }
    if (t.empty()) Log("[painel] nome vazio: nao gravado.");
    else if (teste::Quebrado(teste::Q_MENU_NOME)) Log("[painel] (quebra menunome) nome nao gravado.");
    else {
        strncpy_s(g_cfg.playerName, t.c_str(), _TRUNCATE);
        ConfigSave();
        Log("[painel] nome gravado: %s", g_cfg.playerName);
    }
}

// --- acoes -----------------------------------------------------------------------------------------
// Entrar na sala de um amigo: sai da propria sala antes (TickRede faz a saida antes da conexao).
void Entrar(const std::string& ip, int porta, const std::string& historia)
{
    const std::string alvo = ip + ":" + std::to_string(porta);
    s_ultimaOp = "coop_conectar";
    if (Convidado() && alvo == s_alvo) { Log("[painel] ja esta na sala de %s.", alvo.c_str()); IrPara(ABA_LOBBY); return; }
    Log("[painel] entrando na sala de %s.", alvo.c_str());
    s_pedHospedar = false;
    if (EmSessao()) s_pedSairSala = true;
    s_alvo = alvo;
    s_historiaHost = historia;
    s_pedConectarIp = ip;
    s_pedConectarPorta = porta;
    IrPara(ABA_LOBBY);
}

void Ciclar(Acao a, int d)
{
    if (a == A_SAVE) {
        std::vector<int> ordem;
        for (const auto& i : saves::Listar()) ordem.push_back(i.slot);
        ordem.push_back(0);
        const int n = static_cast<int>(ordem.size());
        int k = 0;
        while (k < n && ordem[k] != sala::Escolhido()) ++k;
        const int prox = ordem[k >= n ? 0 : (k + d + n) % n];
        s_ultimaOp = "coop_save";
        sala::Escolher(prox);
        Log("[painel] SAVE: %s.", TextoSave(prox).c_str());
    } else if (a == A_PERSONAGEM) {
        const int i = (IndicePersonagem(g_cfg.personagem) + d + kNPersonagens) % kNPersonagens;
        strncpy_s(g_cfg.personagem, kPersonagens[i], _TRUNCATE);
        ConfigSave();
        s_ultimaOp = "coop_personagem";
        Log("[painel] CHARACTER: %s.", g_cfg.personagem);
    }
}

void Executar(int i)
{
    const auto ls = Linhas();
    s_aviso.clear();
    if (i < 0 || i >= static_cast<int>(ls.size())) { Log("[painel] linha %d nao existe.", i); return; }
    const Linha& l = ls[i];
    if (!l.ativa) { Log("[painel] %s: indisponivel agora.", l.texto.c_str()); return; }
    switch (l.acao) {
    case A_SAVE: case A_PERSONAGEM: Ciclar(l.acao, 1); break;
    case A_COMECAR: s_ultimaOp = "coop_comecar"; sala::Comecar(); break;
    case A_PRONTO: s_ultimaOp = "coop_pronto"; sala::DefinirPronto(!sala::ProntoLocal()); break;
    case A_SAIR: s_ultimaOp = "coop_sair"; painel::SairSala(); break;
    case A_NOME: case A_IP: if (!s_editando) ComecarEdicao(l.acao); break;
    case A_PARTIDA:
        if (l.arg < static_cast<int>(s_partidas.size()))
            Entrar(s_partidas[l.arg].ip, s_partidas[l.arg].porta, s_partidas[l.arg].historia);
        break;
    default: break;
    }
}

// Esc: cancela a edicao; numa aba volta para LOBBY; na LOBBY sai da sala e fecha a tela.
void VoltarUm()
{
    s_aviso.clear();
    if (s_editando) TerminarEdicao(false);
    else if (s_aba != ABA_LOBBY) IrPara(ABA_LOBBY);
    else painel::SairSala();
}

void TrocarAba(int d) { IrPara(static_cast<AbaT>((s_aba + d + kAbas) % kAbas)); }

// --- lobby -----------------------------------------------------------------------------------------
void AtualizarLobby()
{
    Lobby lb;
    const net::Mode m = net::GetMode();
    const auto& r = net::Remote();
    const std::string eu = NomeLocal();
    const std::string tr = " \u2014 ";
    const int ping = static_cast<int>(r.pingMs);
    if (m == net::Mode::Host && !teste::Quebrado(teste::Q_LOBBY)) {
        lb.aberto = true;
        lb.sessao = eu + "'s Session";
        lb.jogadores = r.connected ? "2 / 2" : "1 / 2";
        lb.historia = TraduzirHistoria(sala::HistoriaEscolhida());
        if (lb.historia.empty()) lb.historia = s_historiaTexto;
        lb.vagas = { eu + tr + "HOST", r.connected ? std::string(r.name) + tr + "GUEST" : "EMPTY SLOT" };
        lb.lista.push_back({ eu, true, true, true, r.connected ? ping : 0 });
        if (r.connected) lb.lista.push_back({ r.name, false, sala::ProntoRemoto(), false, ping });
    } else if (m == net::Mode::Client && r.connected && !teste::Quebrado(teste::Q_LOBBY)) {
        lb.aberto = true;
        lb.sessao = std::string(r.name) + "'s Session";
        lb.jogadores = "2 / 2";
        lb.historia = TraduzirHistoria(sala::HistoriaEscolhida());
        if (lb.historia.empty()) lb.historia = TraduzirHistoria(s_historiaHost);
        lb.vagas = { std::string(r.name) + tr + "HOST", eu + tr + "GUEST" };
        lb.lista.push_back({ r.name, true, true, false, ping });
        lb.lista.push_back({ eu, false, sala::ProntoLocal(), true, ping });
    }
    s_lobby = lb;
}

// --- desenho ---------------------------------------------------------------------------------------
float S = 1, OX = 0, OY = 0;   // escala e origem do quadro de referencia (1672x941)
float X(float v) { return OX + v * S; }
float Y(float v) { return OY + v * S; }

ImU32 Cor(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, static_cast<int>(a * s_alfa)); }

// x: esquerda (alin 0), centro (1) ou direita (2); cy: meio das maiusculas.
void Texto(ImDrawList* dl, ImFont* f, float tam, float x, float cy, ImU32 cor, const char* t, int alin = 0)
{
    if (!f) f = ImGui::GetFont();
    const float w = f->CalcTextSizeA(tam, FLT_MAX, 0.0f, t).x;
    const float px = alin == 0 ? x : alin == 1 ? x - w / 2 : x - w;
    dl->AddText(f, tam, ImVec2(std::floor(px), std::floor(cy - tam * 0.56f)), cor, t);
}

float Largura(ImFont* f, float tam, const char* t)
{
    if (!f) f = ImGui::GetFont();
    return f->CalcTextSizeA(tam, FLT_MAX, 0.0f, t).x;
}

void TextoBrilho(ImDrawList* dl, ImFont* f, float tam, float x, float cy, ImU32 cor, const char* t)
{
    for (int i = 6; i >= 1; --i)
        for (int a = 0; a < 8; ++a) {
            const float ang = a * 3.14159f / 4;
            Texto(dl, f, tam, x + std::cos(ang) * i * 1.4f * S, cy + std::sin(ang) * i * 1.4f * S, Cor(255, 140, 30, 9), t);
        }
    Texto(dl, f, tam, x, cy, cor, t);
}

void Ret(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 c) { dl->AddRectFilled(ImVec2(X(x0), Y(y0)), ImVec2(X(x1), Y(y1)), c); }
void Borda(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 c, float e) { dl->AddRect(ImVec2(X(x0), Y(y0)), ImVec2(X(x1), Y(y1)), c, 0.0f, 0, e * S); }
void Degrade(ImDrawList* dl, float x0, float y0, float x1, float y1, ImU32 cima, ImU32 baixo)
{
    dl->AddRectFilledMultiColor(ImVec2(X(x0), Y(y0)), ImVec2(X(x1), Y(y1)), cima, cima, baixo, baixo);
}
void Brilho(ImDrawList* dl, float x0, float y0, float x1, float y1, float raio)
{
    for (int i = 8; i >= 1; --i) {
        const float e = raio * i / 8.0f;
        Borda(dl, x0 - e, y0 - e, x1 + e, y1 + e, Cor(255, 140, 30, 10 + (8 - i) * 9), 2.0f);
    }
}
void Seta(ImDrawList* dl, float cx, float cy, float t, ImU32 c, bool direita)
{
    const float d = direita ? 1.0f : -1.0f;
    dl->AddTriangleFilled(ImVec2(X(cx - d * t * 0.6f), Y(cy - t)), ImVec2(X(cx - d * t * 0.6f), Y(cy + t)), ImVec2(X(cx + d * t * 0.7f), Y(cy)), c);
}
void Engrenagem(ImDrawList* dl, float cx, float cy, float r, ImU32 c)
{
    constexpr int n = 8;
    for (int i = 0; i < n; ++i) {   // dentes
        const float a = i * 2 * 3.14159f / n;
        const float as[4] = { a - 0.30f, a - 0.17f, a + 0.17f, a + 0.30f };
        const float rs[4] = { r * 0.70f, r, r, r * 0.70f };
        ImVec2 p[4];
        for (int k = 0; k < 4; ++k) p[k] = ImVec2(X(cx + std::cos(as[k]) * rs[k]), Y(cy + std::sin(as[k]) * rs[k]));
        dl->AddConvexPolyFilled(p, 4, c);
    }
    dl->AddCircle(ImVec2(X(cx), Y(cy)), r * 0.56f * S, c, 24, r * 0.40f * S);   // anel com o furo no meio
}
void IconeLista(ImDrawList* dl, float cx, float cy, float t, ImU32 c)
{
    for (int i = 0; i < 3; ++i) {
        const float y = cy - t * 0.62f + i * t * 0.62f;
        Ret(dl, cx - t, y - t * 0.13f, cx - t * 0.70f, y + t * 0.13f, c);
        Ret(dl, cx - t * 0.56f, y - t * 0.13f, cx + t, y + t * 0.13f, c);
    }
}
void Coroa(ImDrawList* dl, float cx, float cy, float t, ImU32 c)
{
    const ImVec2 p[7] = { ImVec2(X(cx - t), Y(cy + t * 0.55f)), ImVec2(X(cx - t * 1.05f), Y(cy - t * 0.45f)), ImVec2(X(cx - t * 0.5f), Y(cy + t * 0.05f)),
        ImVec2(X(cx), Y(cy - t * 0.75f)), ImVec2(X(cx + t * 0.5f), Y(cy + t * 0.05f)), ImVec2(X(cx + t * 1.05f), Y(cy - t * 0.45f)), ImVec2(X(cx + t), Y(cy + t * 0.55f)) };
    // nao convexa: base + 3 pontas
    dl->AddQuadFilled(p[0], ImVec2(X(cx - t), Y(cy - t * 0.05f)), ImVec2(X(cx + t), Y(cy - t * 0.05f)), p[6], c);
    dl->AddTriangleFilled(p[0], p[1], p[2], c);
    dl->AddTriangleFilled(p[2], p[3], p[4], c);
    dl->AddTriangleFilled(p[4], p[5], p[6], c);
    Ret(dl, cx - t, cy + t * 0.62f, cx + t, cy + t * 0.82f, c);
}
void Mais(ImDrawList* dl, float cx, float cy, float t, ImU32 c)
{
    Ret(dl, cx - t, cy - t * 0.22f, cx + t, cy + t * 0.22f, c);
    Ret(dl, cx - t * 0.22f, cy - t, cx + t * 0.22f, cy + t, c);
}
void Imagem(ImDrawList* dl, void* tex, float x, float y, float lado, float alfa)
{
    if (!tex) return;
    dl->AddImage(reinterpret_cast<ImTextureID>(tex), ImVec2(X(x), Y(y)), ImVec2(X(x + lado), Y(y + lado)), ImVec2(0, 0), ImVec2(1, 1), Cor(255, 255, 255, static_cast<int>(255 * alfa)));
}
ImVec4 Normal(float x0, float y0, float x1, float y1) { return ImVec4(X(x0) / s_w, Y(y0) / s_h, X(x1) / s_w, Y(y1) / s_h); }
ImVec4 Pixels(float x0, float y0, float x1, float y1) { return ImVec4(X(x0), Y(y0), X(x1), Y(y1)); }

void DesenharAbas(ImDrawList* dl)
{
    Ret(dl, 136, 209, 932, 299, Cor(14, 11, 10, FundoPainel()));
    Borda(dl, 136, 209, 932, 299, Cor(96, 94, 92), 1.5f);
    for (int i = 0; i < kAbas; ++i) {
        const float x0 = 138 + i * 198.5f, x1 = x0 + 192, cx = (x0 + x1) / 2;
        const bool ativa = i == s_aba;
        s_retAbas[i] = Pixels(x0, 213, x1, 294);
        if (ativa) {
            Brilho(dl, x0, 213, x1, 294, 9);
            Degrade(dl, x0, 213, x1, 294, Cor(92, 50, 12, 235), Cor(40, 22, 8, 235));
            Borda(dl, x0, 213, x1, 294, Cor(255, 196, 64), 2.6f);
            dl->AddTriangleFilled(ImVec2(X(cx - 7), Y(294)), ImVec2(X(cx + 7), Y(294)), ImVec2(X(cx), Y(302)), Cor(255, 196, 64));
        }
        const ImU32 ci = ativa ? Cor(255, 236, 200) : Cor(196, 192, 188);
        if (i == ABA_LOBBY) Imagem(dl, placar::Avatar(false), cx - 24, 218, 48, 1.0f);
        if (i == ABA_OPCOES) Engrenagem(dl, cx, 240, 17, ci);
        if (i == ABA_CONVIDAR) { Imagem(dl, placar::Avatar(true), cx - 24, 217, 48, 0.85f); Mais(dl, cx + 14, 249, 7, ci); }
        if (i == ABA_LISTA) IconeLista(dl, cx, 240, 16, ci);
        Texto(dl, s_fTitulo, 24 * S, X(cx), Y(273), ci, kNomesAba[i], 1);
    }
}

// Selecao de linha (as abas que nao sao LOBBY e a linha SAVE/CHARACTER): moldura dourada com brilho.
void Destaque(ImDrawList* dl, float x0, float y0, float x1, float y1)
{
    Brilho(dl, x0, y0, x1, y1, 7);
    Ret(dl, x0, y0, x1, y1, Cor(48, 30, 10, 200));
    Borda(dl, x0, y0, x1, y1, Cor(255, 196, 64), 2.4f);
}

void DesenharLobby(ImDrawList* dl, const std::vector<Linha>& ls)
{
    const ImU32 branco = Cor(240, 236, 228), verde = Cor(112, 218, 84);
    std::vector<Jogador> js = s_lobby.lista;
    if (js.empty()) js.push_back({ NomeLocal(), false, false, true, -1 });   // sem sala (a porta nao abriu)
    char t[64];
    sprintf_s(t, "PLAYERS (%d/2)", static_cast<int>(s_lobby.aberto ? s_lobby.lista.size() : 1));
    Texto(dl, s_fTitulo, 27 * S, X(170), Y(332), branco, t);
    for (size_t i = 0; i < js.size() && i < 2; ++i) {
        const float cy = 377 + i * 48.0f;
        if (js[i].eu) {
            Brilho(dl, 163, cy - 20, 866, cy + 20, 7);
            Ret(dl, 163, cy - 20, 866, cy + 20, Cor(48, 30, 10, 200));
            Borda(dl, 163, cy - 20, 866, cy + 20, Cor(255, 196, 64), 2.4f);
        }
        if (js[i].host) Coroa(dl, 185, cy - 1, 11, Cor(255, 196, 64));
        Texto(dl, s_fTitulo, 24 * S, X(215), Y(cy), branco, js[i].nome.c_str());
        if (js[i].host) Texto(dl, s_fTitulo, 24 * S, X(510), Y(cy), Cor(255, 190, 70), "HOST");
        else if (s_lobby.aberto) Texto(dl, s_fTitulo, 24 * S, X(510), Y(cy), js[i].pronto ? verde : Cor(150, 146, 140), js[i].pronto ? "READY" : "NOT READY");
        const float progresso = sala::Progresso();
        if (i == 1 && progresso >= 0.0f) {
            Ret(dl, 630, cy - 6, 790, cy + 6, Cor(40, 28, 20, 230));
            Ret(dl, 630, cy - 6, 630 + 160 * std::min(progresso, 1.0f), cy + 6, Cor(232, 170, 74));
            Borda(dl, 630, cy - 6, 790, cy + 6, Cor(150, 110, 60), 1.0f);
            sprintf_s(t, "%d%%", static_cast<int>(progresso * 100));
            Texto(dl, s_fTitulo, 22 * S, X(856), Y(cy), Cor(236, 230, 220), t, 2);
        } else if (js[i].ping >= 0) {
            sprintf_s(t, "PING: %d", js[i].ping);
            Texto(dl, s_fTitulo, 24 * S, X(630), Y(cy), js[i].ping < 120 ? verde : Cor(255, 190, 70), t);
        }
    }
    // coluna da direita
    const std::string mapa = s_lobby.historia.empty() ? (s_historiaTexto.empty() ? "-" : Maiusculas(s_historiaTexto)) : Maiusculas(s_lobby.historia);
    const std::string precisa = s_lobby.aberto ? s_lobby.jogadores : "1 / 2";
    const char* rot[3] = { "GAME MODE", "MAP", "PLAYERS NEEDED" };
    const std::string val[3] = { "FREE MODE", mapa, precisa };
    const float ys[4] = { 359, 408, 455, 502 };
    for (int i = 0; i < 3; ++i) {
        Texto(dl, s_fTitulo, 22 * S, X(937), Y(ys[i]), Cor(206, 198, 186), rot[i]);
        Texto(dl, s_fTitulo, 22 * S, X(1237), Y(ys[i]), Cor(236, 230, 220), val[i].c_str(), 2);
    }
    s_retLinhas.assign(ls.size(), ImVec4());
    if (ls.size() < 3) return;   // quebra menutela
    // linha 0: SAVE (host) ou CHARACTER (convidado), com setas
    if (s_sel == 0) Destaque(dl, 925, ys[3] - 17, 1250, ys[3] + 17);
    s_retLinhas[0] = Pixels(925, ys[3] - 17, 1250, ys[3] + 17);
    Texto(dl, s_fTitulo, 22 * S, X(937), Y(ys[3]), Cor(206, 198, 186), ls[0].texto.c_str());
    const ImU32 cs = ls[0].ativa ? Cor(255, 220, 150) : Cor(150, 146, 140);
    Texto(dl, s_fTitulo, 22 * S, X(1214), Y(ys[3]), cs, ls[0].valor.c_str(), 2);
    if (ls[0].ativa) {
        Seta(dl, 1230, ys[3], 6, cs, true);
        Seta(dl, 1214 - Largura(s_fTitulo, 22 * S, ls[0].valor.c_str()) / S - 16, ys[3], 6, cs, false);
    }
    // botoes: START GAME / READY e LEAVE LOBBY
    const float by[2][2] = { { 540, 592 }, { 604, 648 } };
    for (int b = 0; b < 2; ++b) {
        const Linha& l = ls[1 + b];
        const float y0 = by[b][0], y1 = by[b][1];
        const bool sel = s_sel == 1 + b && l.ativa;
        s_retLinhas[1 + b] = Pixels(930, y0, 1245, y1);
        s_retBotoes[b] = Normal(930, y0, 1245, y1);
        if (sel) Brilho(dl, 930, y0, 1245, y1, 9);
        Ret(dl, 930, y0, 1245, y1, b == 0 && l.ativa ? Cor(26, 16, 8, 215) : Cor(38, 36, 34, 170));
        const ImU32 borda = sel ? Cor(255, 196, 64) : b == 0 && l.ativa ? Cor(176, 136, 60) : Cor(108, 106, 104);
        Borda(dl, 930, y0, 1245, y1, borda, sel ? 2.6f : 1.5f);
        const ImU32 ct = !l.ativa ? Cor(120, 116, 110) : sel || b == 0 ? Cor(255, 206, 96) : Cor(170, 168, 164);
        Texto(dl, s_fTitulo, (b == 0 ? 34 : 27) * S, X(1087.5f), Y((y0 + y1) / 2), ct, l.texto.c_str(), 1);
    }
}

void DesenharLista(ImDrawList* dl, const std::vector<Linha>& ls)
{
    const char* cab = s_aba == ABA_OPCOES ? "PLAYER" : s_aba == ABA_CONVIDAR ? "PLAY WITH A FRIEND" : "GAMES ON YOUR NETWORK";
    Texto(dl, s_fTitulo, 27 * S, X(170), Y(332), Cor(240, 236, 228), cab);
    s_retLinhas.clear();
    for (size_t i = 0; i < ls.size(); ++i) {
        const float cy = 377 + i * 48.0f;
        const bool sel = static_cast<int>(i) == s_sel && ls[i].ativa;
        s_retLinhas.push_back(Pixels(163, cy - 20, 1245, cy + 20));
        if (sel) Destaque(dl, 163, cy - 20, 1245, cy + 20);
        else if (i + 1 < ls.size()) dl->AddLine(ImVec2(X(170), Y(cy + 24)), ImVec2(X(1238), Y(cy + 24)), Cor(70, 64, 58, 150), 1.0f * S);
        const ImU32 cor = !ls[i].ativa ? Cor(150, 146, 140) : sel ? Cor(255, 236, 200) : Cor(236, 230, 220);
        Texto(dl, s_fTitulo, 24 * S, X(190), Y(cy), cor, ls[i].texto.c_str());
        if (!ls[i].valor.empty())
            Texto(dl, s_fTitulo, 24 * S, X(1225), Y(cy), sel ? Cor(255, 220, 150) : Cor(232, 172, 76), ls[i].valor.c_str(), 2);
    }
}

} // namespace

namespace painel {

void IniciarFontes(ImGuiIO& io, float alturaTela)
{
    io.Fonts->AddFontDefault();   // o console continua com a fonte padrao
    const float s = alturaTela / 941.0f;
    char dir[MAX_PATH];
    WideCharToMultiByte(CP_UTF8, 0, g_modDir.c_str(), -1, dir, MAX_PATH, nullptr, nullptr);
    const std::string base = std::string(dir) + "\\sdcoop_fontes\\";
    auto carregar = [&](const std::string& p, float tam, const ImWchar* faixa) -> ImFont* {
        if (GetFileAttributesA(p.c_str()) == INVALID_FILE_ATTRIBUTES) return nullptr;
        ImFontConfig c;
        c.OversampleH = 2;
        return io.Fonts->AddFontFromFileTTF(p.c_str(), tam, &c, faixa);
    };
    s_fTitulo = carregar(base + "DINCondensedTT.ttf", 36.0f * s, nullptr);
    s_fTexto = carregar(base + "ProximaNovaLtCyr.ttf", 21.0f * s, nullptr);
    if (!s_fTitulo) s_fTitulo = carregar("C:\\Windows\\Fonts\\bahnschrift.ttf", 36.0f * s, nullptr);
    if (!s_fTexto) s_fTexto = carregar("C:\\Windows\\Fonts\\segoeui.ttf", 21.0f * s, nullptr);
    // so as 4 letras do titulo (fonte do Windows, nao vai junto com o mod)
    static const ImWchar kChines[] = { 0x4F5C, 0x4F5C, 0x5408, 0x5408, 0x5F0F, 0x5F0F, 0x6A21, 0x6A21, 0 };
    s_fChines = carregar("C:\\Windows\\Fonts\\msyh.ttc", 50.0f * s, kChines);
    Log("[painel] fontes: titulo %s, texto %s, chines %s (escala %.2f).", s_fTitulo ? "ok" : "padrao", s_fTexto ? "ok" : "padrao", s_fChines ? "ok" : "sem", s);
}

void IniciarGrafico(ID3D11Device*) {}
void Fontes(ImFont*& titulo, ImFont*& texto) { titulo = s_fTitulo; texto = s_fTexto; }

void Abrir()
{
    std::lock_guard<std::recursive_mutex> g(s_mx);
    if (s_aberto) return;
    AtualizarHistoriaLocal();
    s_aberto = true;
    s_alfa = 0.0f;   // ate o 1o desenho
    s_aba = ABA_LOBBY;
    IrPara(ABA_LOBBY);
    if (!EmSessao()) { s_pedHospedar = true; s_ultimaOp = "coop_host"; }   // quem abre a tela e o HOST da sala
    Log("[painel] CO-OP MODE aberto.");
}

void Fechar()
{
    std::lock_guard<std::recursive_mutex> g(s_mx);
    if (!s_aberto) return;
    if (s_aba == ABA_LISTA) descoberta::Procurar(false);
    s_aberto = false;
    s_editando = false;
    telacoop::Fechar();   // a tela do jogo fecha junto (Voltar no proximo quadro)
    Log("[painel] CO-OP MODE fechado.");
}

bool Aberto() { return s_aberto; }

void Desenhar(ImDrawList* dl, float w, float h)
{
    std::lock_guard<std::recursive_mutex> g(s_mx);
    if (!s_aberto) return;
    // Antes da tela do jogo existir o painel fica invisivel (senao aparece inteiro, some e entra animado).
    const float e = telacoop::Aberta() ? telacoop::Entrada() : telacoop::Abrindo() && !teste::Quebrado(teste::Q_PAINEL_PISCA) ? 0.0f : 1.0f;
    s_alfa = e;
    s_w = w; s_h = h;
    S = h / 941.0f;
    OX = (w - 1672.0f * S) * 0.5f;
    OY = (1.0f - e) * 24.0f * S;   // entra subindo um pouco, junto com a animacao da tela
    if (e <= 0.01f) return;
    const auto ls = Linhas();
    // titulo chines ao lado do CO-OP MODE (o CO-OP MODE e o titulo nativo da tela)
    if (s_fChines) TextoBrilho(dl, s_fChines, 50 * S, X(392), Y(141), Cor(255, 228, 176), "\u5408\u4F5C\u6A21\u5F0F");
    DesenharAbas(dl);
    // painel
    Degrade(dl, 140, 302, 1268, 663, Cor(22, 15, 12, FundoPainel()), Cor(12, 9, 8, FundoPainel()));
    Borda(dl, 140, 302, 1268, 663, Cor(128, 128, 128), 1.6f);
    s_retPainel = Pixels(140, 302, 1268, 663);
    s_retBotoes[0] = s_retBotoes[1] = ImVec4();
    if (s_aba == ABA_LOBBY) {
        dl->AddLine(ImVec2(X(905), Y(322)), ImVec2(X(905), Y(650)), Cor(70, 64, 58, 150), 1.2f * S);
        DesenharLobby(dl, ls);
    } else {
        DesenharLista(dl, ls);
    }
    const std::string& aviso = AvisoAtual();
    if (!aviso.empty()) {
        Ret(dl, 163, 604, 880, 646, Cor(60, 24, 10, 220));
        Borda(dl, 163, 604, 880, 646, Cor(255, 160, 64), 1.6f);
        Texto(dl, s_fTitulo, 24 * S, X(521.5f), Y(625), Cor(255, 228, 176), aviso.c_str(), 1);
    }
}

bool Entrada(unsigned msg, unsigned long long w, long long l)
{
    std::lock_guard<std::recursive_mutex> g(s_mx);
    if (!s_aberto) return false;
    if (msg == WM_CHAR) {
        if (!s_editando) return true;
        const char c = static_cast<char>(w);
        const bool ok = s_campo == A_IP ? ((c >= '0' && c <= '9') || c == '.' || c == ':')
            : (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_' || c == '.';
        if (ok && s_texto.size() < (s_campo == A_IP ? kMaxIp : kMaxNome)) s_texto += c;
        return true;
    }
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) {
        if (static_cast<int>(w) == g_cfg.toggleKey && !s_editando) return false;   // F8 continua abrindo o console
        if (s_editando) {
            if (w == VK_BACK) { if (!s_texto.empty()) s_texto.pop_back(); }
            else if (w == VK_ESCAPE) TerminarEdicao(false);
            else if (w == VK_RETURN) TerminarEdicao(true);
            return true;
        }
        const auto ls = Linhas();
        const Acao sel = s_sel < static_cast<int>(ls.size()) ? ls[s_sel].acao : A_NADA;
        const bool ciclavel = (sel == A_SAVE || sel == A_PERSONAGEM) && ls[s_sel].ativa;
        if (w == VK_UP || w == 'W') Mover(-1);
        else if (w == VK_DOWN || w == 'S') Mover(1);
        else if (w == 'Q') TrocarAba(-1);
        else if (w == 'E') TrocarAba(1);
        else if (w == VK_LEFT || w == 'A') { if (ciclavel) Ciclar(sel, -1); else TrocarAba(-1); }
        else if (w == VK_RIGHT || w == 'D') { if (ciclavel) Ciclar(sel, 1); else TrocarAba(1); }
        else if (w == VK_RETURN || w == VK_SPACE) Executar(s_sel);
        else if (w == VK_ESCAPE || (w == VK_BACK && teste::Quebrado(teste::Q_CLIQUE_FORA))) VoltarUm();   // so ESC (ou BACK) volta/fecha
        return true;
    }
    if (msg == WM_KEYUP || msg == WM_SYSKEYUP) return static_cast<int>(w) != g_cfg.toggleKey;
    if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONDOWN || msg == WM_LBUTTONUP) {
        const float mx = static_cast<float>(static_cast<short>(l & 0xFFFF)), my = static_cast<float>(static_cast<short>((l >> 16) & 0xFFFF));
        auto dentro = [&](const ImVec4& r) { return r.z > r.x && mx >= r.x && mx < r.z && my >= r.y && my < r.w; };
        const auto ls = Linhas();
        int sob = -1, aba = -1;
        for (size_t i = 0; i < s_retLinhas.size() && i < ls.size(); ++i) if (ls[i].ativa && dentro(s_retLinhas[i])) sob = static_cast<int>(i);
        for (int i = 0; i < kAbas; ++i) if (dentro(s_retAbas[i])) aba = i;
        if (msg == WM_MOUSEMOVE) { if (sob >= 0 && !s_editando) s_sel = sob; return false; }   // o cursor do jogo continua andando
        if (msg == WM_LBUTTONDOWN && !s_editando) {
            if (sob >= 0) { s_sel = sob; Executar(sob); }
            else if (aba >= 0) IrPara(static_cast<AbaT>(aba));
            else if (!dentro(s_retPainel) && teste::Quebrado(teste::Q_CLIQUE_FORA)) Fechar();   // clique fora nao fecha
        }
        return true;
    }
    return false;
}

void TickRede()
{
    sala::Tick();
    if (s_pedSairSala.exchange(false)) {
        descoberta::Anunciar(false, 0, 0);
        if (net::GetMode() != net::Mode::Off) net::Disconnect();
        Log("[painel] saiu da sala.");
    }
    if (s_pedHospedar.load() && net::GetMode() == net::Mode::Off) {
        s_pedHospedar = false;
        if (net::Host(g_cfg.port)) { descoberta::Anunciar(true, 1, 1); Log("[painel] sala aberta (porta %d).", g_cfg.port); }
        else Log("[painel] a porta %d nao abriu: sem sala.", g_cfg.port);
    }
    if (descoberta::Anunciando()) {
        if (net::GetMode() != net::Mode::Host) descoberta::Anunciar(false, 0, 0);   // a rede foi desligada por fora
        else descoberta::Anunciar(true, menu::NaTelaDoMenu() ? 1 : 2, net::Remote().connected ? 2 : 1);   // 2: no mapa
    }
    std::string ip;
    int porta = 0;
    {
        std::lock_guard<std::recursive_mutex> g(s_mx);
        ip.swap(s_pedConectarIp);
        porta = s_pedConectarPorta;
        if (s_aberto && s_aba == ABA_LISTA && GetTickCount64() - s_ultPartidas >= 500) {
            s_ultPartidas = GetTickCount64();
            s_partidas = descoberta::Lista();
            const auto ls = Linhas();
            if (s_sel >= static_cast<int>(ls.size()) || !ls[s_sel].ativa) PrimeiraAtiva(0);
        }
        if (s_aberto && s_aba == ABA_LOBBY && !s_editando) {   // START GAME ficou cinza ou READY trocou: a selecao continua valida
            const auto ls = Linhas();
            if (s_sel >= static_cast<int>(ls.size())) PrimeiraAtiva(1);
        }
        AtualizarLobby();
    }
    if (!ip.empty()) net::Connect(ip.c_str(), porta);
}

void Linha(int i) { std::lock_guard<std::recursive_mutex> g(s_mx); s_sel = i; }
void Aceitar() { std::lock_guard<std::recursive_mutex> g(s_mx); if (s_editando) TerminarEdicao(true); else Executar(s_sel); }
void Voltar() { std::lock_guard<std::recursive_mutex> g(s_mx); VoltarUm(); }
void Aba(int i) { std::lock_guard<std::recursive_mutex> g(s_mx); if (s_aberto && i >= 0 && i < kAbas) IrPara(static_cast<AbaT>(i)); }

void SairSala()
{
    s_pedHospedar = false;
    s_pedSairSala = true;
    std::lock_guard<std::recursive_mutex> g(s_mx);
    s_alvo.clear();
    Fechar();   // sair da sala fecha a tela
}

void DefinirPersonagem(const char* nome)
{
    std::lock_guard<std::recursive_mutex> g(s_mx);
    std::string n = nome ? nome : "";
    for (char& c : n) if (c == '_') c = ' ';
    strncpy_s(g_cfg.personagem, kPersonagens[IndicePersonagem(n.c_str())], _TRUNCATE);
    ConfigSave();
}

void Avisar(const char* texto, bool irParaLista)
{
    std::lock_guard<std::recursive_mutex> g(s_mx);
    s_aviso = texto ? texto : "";
    s_avisoDesde = GetTickCount64();
    Log("[painel] aviso: %s", s_aviso.c_str());
    if (irParaLista && s_aberto) {
        IrPara(ABA_LISTA);
        s_ultPartidas = 0;
        s_alvo.clear();
        s_pedHospedar = true;   // o host saiu: a tela continua e este jogo abre a propria sala
    }
}

// Edicao completa pelo caminho real: aba OPTIONS, linha NAME, Enter, apaga, digita (WM_CHAR), Enter.
void Nome(const char* texto)
{
    {
        std::lock_guard<std::recursive_mutex> g(s_mx);
        if (!s_aberto) { Log("[painel] nome: tela fechada."); return; }
        IrPara(ABA_OPCOES);
        s_sel = 0;
        Executar(0);
    }
    overlay::MandarTexto(texto, static_cast<int>(kMaxNome) + 16, true);
}

void Digitar(const char* texto) { overlay::MandarTexto(texto, 0, false); }

Foto Ler()
{
    std::lock_guard<std::recursive_mutex> g(s_mx);
    Foto f;
    f.aberto = s_aberto;
    const auto ls = Linhas();
    f.titulo = s_aberto && !ls.empty() ? "CO-OP MODE" : "";
    for (const auto& l : ls) {
        if (l.acao == A_NOME && !s_editando) f.linhas.push_back(std::string("NAME: ") + g_cfg.playerName);
        else f.linhas.push_back(TextoLinha(l));
    }
    f.aba = s_aberto ? kNomesAba[s_aba] : "";
    f.lista = s_aberto && s_aba == ABA_LISTA;
    if (f.lista) f.partidas = f.linhas;
    f.editando = s_editando;
    f.ultimaOp = s_ultimaOp;
    f.anunciando = descoberta::Anunciando();
    f.lobby = s_lobby.aberto;
    f.sessao = s_lobby.sessao;
    f.jogadores = s_lobby.jogadores;
    f.historia = s_lobby.historia;
    f.vagas = s_lobby.vagas;
    for (const auto& j : s_lobby.lista) f.jogadoresLista.push_back({ j.nome, j.host, j.pronto, j.ping });
    f.coroa = s_lobby.lista.empty() ? -1 : 0;
    f.botao = s_aberto && s_aba == ABA_LOBBY && ls.size() >= 3 ? ls[1].texto : "";
    f.saveTexto = TextoSave(sala::Escolhido());
    f.personagem = PersonagemAtual();
    f.aviso = AvisoAtual();
    f.progresso = sala::Progresso();
    f.barraVisivel = s_lobby.aberto && f.progresso >= 0.0f && s_lobby.lista.size() > 1;   // barrinha na linha do convidado
    f.podeComecar = PodeComecar();
    f.alfa = s_aberto ? s_alfa : 0.0f;
    f.fundoPainel = s_aberto ? FundoPainel() / 255.0f : 0.0f;
    auto copiar = [](float* d, const ImVec4& r) { d[0] = r.x; d[1] = r.y; d[2] = r.z; d[3] = r.w; };
    if (s_aberto) {
        copiar(f.retPainel, ImVec4(s_retPainel.x / s_w, s_retPainel.y / s_h, s_retPainel.z / s_w, s_retPainel.w / s_h));
        for (int i = 0; i < 2; ++i) copiar(f.retBotoes[i], s_retBotoes[i]);
    }
    return f;
}

} // namespace painel
