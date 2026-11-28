// Fase 3 (comeco): portas iguais nos dois jogos. Ver obj.h e docs/MODLOG.md ("Portas").
//
// Como a porta funciona no jogo (IDA, DE):
//  - cada porta tem um DoorComponent (0x90 bytes), numa lista global (cabeca em 0x2083528, no em +0x40);
//  - o componente guarda 3 animacoes da arvore de acoes da propria porta: abrir pela esquerda (+0x50),
//    abrir pela direita (+0x58) e fechar (+0x60); mOpen (+0x78), mIsAutoClosed (+0x79);
//  - DoorComponent::SetOpen (0x48A150) troca o estado e toca o som; quem chama e a DoorStateTask
//    da arvore de acoes; o script do jogo abre uma porta tocando a animacao com ActionController::Play
//    (0x26FFF0, controlador = ActionTreeComponent + 0xC0), igual a UpdateOpenedState (0x48A770).
// No outro jogo fazemos o mesmo: achamos a porta pelo nome (SimObject +0x48) e tocamos a animacao.
#include "obj.h"
#include "common.h"
#include "game.h"
#include "net.h"
#include "proto.h"
#include "fantoche.h"
#include "teste.h"
#include <MinHook.h>
#include <atomic>
#include <cmath>
#include <algorithm>
#include <deque>
#include <mutex>
#include <unordered_map>

using namespace proto;

namespace {

namespace rva {
constexpr uintptr_t AC_Play         = 0x26FFF0;  // ActionController::Play(this, ActionNode*, bool)
constexpr uintptr_t Door_SetOpen    = 0x48A150;  // DoorComponent::SetOpen(this, bool)
constexpr uintptr_t DoorList        = 0x2083528; // qList<DoorComponent> (cabeca; +8 = primeiro no)
constexpr uintptr_t TypeActionTree  = 0x208A104; // u32: type uid do ActionTreeComponent (preenchido no inicio)
constexpr uintptr_t TypeDoor        = 0x2083508; // u32: type uid do DoorComponent
constexpr uintptr_t GetComp         = 0x190A60;  // SimObject::GetComponentOfType(this, u32)
constexpr uintptr_t GetCompHK       = 0x52BE30;  // SimObjectGame::GetComponentOfTypeHK(this, u32)
}
namespace off {
constexpr uintptr_t Comp_SimObject  = 0x28;
constexpr uintptr_t Obj_Name        = 0x48;
constexpr uintptr_t Obj_Flags       = 0x4C;
constexpr uintptr_t Obj_Transform   = 0x58;
constexpr uintptr_t Obj_Comps       = 0x68;
constexpr uintptr_t Ctrl_Context    = 0x18;  // ActionController -> ActionContext*
constexpr uintptr_t Ctx_SimObject   = 0x10;  // ActionContext -> SimObject* dono
constexpr uintptr_t ATC_Controller  = 0xC0;
constexpr uintptr_t Door_NodeL      = 0x50;
constexpr uintptr_t Door_NodeR      = 0x58;
constexpr uintptr_t Door_NodeClose  = 0x60;
constexpr uintptr_t Door_Open       = 0x78;
constexpr uintptr_t Door_AutoClose  = 0x79;
constexpr uintptr_t Node_UniqueID   = 0x1C;
constexpr uintptr_t Node_ID         = 0x20;
}

using Play_t    = void(__fastcall*)(void* ctrl, void* node, char flag);
using SetOpen_t = void(__fastcall*)(void* door, bool open);
using GetComp_t = void*(__fastcall*)(void* obj, uint32_t type);

Play_t    oPlay = nullptr;
SetOpen_t oSetOpen = nullptr;

template <typename T>
bool Rd(uintptr_t a, T& out)
{
    __try { out = *reinterpret_cast<T*>(a); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
template <typename F>
F Fn(uintptr_t r) { return reinterpret_cast<F>(game::Base() + r); }

// Quando estamos aplicando o que veio da rede, os hooks nao mandam nada de volta.
thread_local bool t_aplicando = false;
std::atomic<bool> s_diag{ true };

// Saida (thread do jogo -> rede) e entrada (rede -> thread do jogo).
std::mutex s_mtx;
std::vector<std::vector<uint8_t>> s_saida;
std::deque<PktObj> s_entrada;

// Ultima vez que cada porta (nome) mexeu: evita mandar de novo o que acabou de chegar ou de ir.
std::unordered_map<uint32_t, DWORD> s_ultimaPorta;   // so no thread do jogo
int s_linhasDiag = 0;                                 // limite de linhas de diagnostico por sessao
uint32_t s_enviadas = 0, s_recebidas = 0, s_aplicadas = 0, s_semPorta = 0;

bool Conectado() { return net::Remote().connected; }

void* Componente(uintptr_t obj, uint32_t type)
{
    if (!obj || type == 0 || type == 0xFFFFFFFFu) return nullptr;
    uint16_t fl = 0;
    if (!Rd(obj + off::Obj_Flags, fl)) return nullptr;
    bool hk = (fl & 0x4000) || (fl & 0x8000) || (fl & 0x2000) || (fl & 0x1000);
    return hk ? Fn<GetComp_t>(rva::GetCompHK)(reinterpret_cast<void*>(obj), type)
              : Fn<GetComp_t>(rva::GetComp)(reinterpret_cast<void*>(obj), type);
}

uint32_t TipoPorta() { uint32_t t = 0; Rd(game::Base() + rva::TypeDoor, t); return t; }

// ActionTreeComponent do objeto, pelo mesmo caminho da UpdateOpenedState.
uintptr_t ArvoreDe(uintptr_t obj)
{
    uint16_t fl = 0; uintptr_t tab = 0, c = 0;
    if (!Rd(obj + off::Obj_Flags, fl)) return 0;
    if ((fl & 0x4000) || (fl & 0x8000)) { if (Rd(obj + off::Obj_Comps, tab) && tab) Rd(tab + 0x70, c); return c; }
    if (fl & 0x2000) { if (Rd(obj + off::Obj_Comps, tab) && tab) Rd(tab + 0x60, c); return c; }
    uint32_t t = 0; Rd(game::Base() + rva::TypeActionTree, t);
    return reinterpret_cast<uintptr_t>(Componente(obj, t));
}

bool Posicao(uintptr_t obj, float p[3])
{
    float m[16];
    if (!fantoche::util::LerMatriz(obj, m)) return false;
    p[0] = m[12]; p[1] = m[13]; p[2] = m[14];
    return true;
}

void Enfileirar(uint8_t tipo, uint8_t arg, uint32_t nome, uint32_t a = 0, uint32_t b = 0)
{
    if (teste::Quebrado(teste::Q_PORTA)) return;   // gemeo mutante: o teste das portas tem que falhar
    PktObj p{};
    p.type = PKT_OBJ; p.kind = tipo; p.arg = arg; p.name = nome; p.a = a ? a : GetTickCount(); p.b = b;
    std::vector<uint8_t> v(sizeof(p));
    memcpy(v.data(), &p, sizeof(p));
    std::lock_guard<std::mutex> lk(s_mtx);
    if (s_saida.size() < 256) s_saida.push_back(std::move(v));
}

const char* NomeAnim(int q) { return q == 0 ? "abrir (esq)" : q == 1 ? "abrir (dir)" : "fechar"; }

// ---------------------------------------------------------------------------------------------
// Hooks (thread do jogo)

// Ultima animacao de porta vista (por nome): o envio so acontece quando a porta muda de estado de
// verdade (SetOpen). Assim as animacoes que a porta toca ao carregar (de longe) nao vao para a rede.
struct Pend { int q; DWORD t; bool enviada; };
std::unordered_map<uint32_t, Pend> s_pend;   // so no thread do jogo

// Lado pela posicao do jogador local: o eixo 0 da matriz da porta aponta para fora dela
// (teste de 23/11: jogador na frente da porta deu d0 0.67, d1 0.03; abrir pelo eixo 1 errou o lado).
int LadoPeloJogador(uintptr_t dono, float* d0out = nullptr, float* d1out = nullptr)
{
    float m[16];
    Vec3 j{};
    if (!dono || !fantoche::util::LerMatriz(dono, m) || !game::LocalPlayerPos(j)) return -1;
    float dx = j.x - m[12], dy = j.y - m[13], dz = j.z - m[14];
    float d0 = dx * m[0] + dy * m[1] + dz * m[2];
    float d1 = dx * m[4] + dy * m[5] + dz * m[6];
    if (d0out) *d0out = d0;
    if (d1out) *d1out = d1;
    return d0 >= 0 ? 1 : 0;
}

// Uma animacao comecou num objeto. Porta: guarda qual das 3 (o envio e no SetOpen). Outro objeto: log.
void Observar(void* ctrl, void* node)
{
    uintptr_t ctx = 0, dono = 0;
    if (!Rd(reinterpret_cast<uintptr_t>(ctrl) + off::Ctrl_Context, ctx) || !ctx) return;
    if (!Rd(ctx + off::Ctx_SimObject, dono) || !dono) return;
    uint16_t fl = 0;
    if (!Rd(dono + off::Obj_Flags, fl)) return;
    if (fl & 0xC000) return;                     // personagem ou veiculo: nao e com a gente
    uint32_t nome = 0; Rd(dono + off::Obj_Name, nome);
    uintptr_t n = reinterpret_cast<uintptr_t>(node);

    uintptr_t porta = reinterpret_cast<uintptr_t>(Componente(dono, TipoPorta()));
    if (porta) {
        uintptr_t L = 0, R = 0, C = 0;
        Rd(porta + off::Door_NodeL, L); Rd(porta + off::Door_NodeR, R); Rd(porta + off::Door_NodeClose, C);
        int q = n == L ? 0 : n == R ? 1 : n == C ? 2 : -1;
        if (t_aplicando) return;
        DWORD agora = GetTickCount();
        Pend pe{ q, agora, false };
        // Abrir com o jogador perto (nao e animacao de carga): manda ja, no inicio da animacao. Esperar o
        // SetOpen deixava a porta atrasada no outro jogo (teste de 25/11).
        uint8_t aberta = 1; Rd(porta + off::Door_Open, aberta);
        float pp[3]; Vec3 j{};
        bool perto = Posicao(dono, pp) && game::LocalPlayerPos(j) &&
                     (pp[0] - j.x) * (pp[0] - j.x) + (pp[1] - j.y) * (pp[1] - j.y) + (pp[2] - j.z) * (pp[2] - j.z) < 5.f * 5.f;
        if ((q == 0 || q == 1) && !aberta && perto && Conectado()) {
            Enfileirar(OBJ_PORTA, static_cast<uint8_t>(q), nome);
            ++s_enviadas;
            s_ultimaPorta[nome] = agora;
            pe.enviada = true;
            if (s_diag) Log("[obj] porta %08X: %s mandada no inicio da animacao.", nome, NomeAnim(q));
        }
        s_pend[nome] = pe;
        if (s_diag && q >= 0 && q < 2) {
            // Calibracao do lado: compara o lado que o jogo escolheu com o que a conta daria.
            float d0 = 0, d1 = 0;
            int conta = LadoPeloJogador(dono, &d0, &d1);
            if (conta >= 0) Log("[obj] porta %08X: jogo escolheu %s; conta d0 %.2f d1 %.2f daria %s%s", nome, NomeAnim(q), d0, d1,
                                NomeAnim(conta), conta == q ? "" : " (DIFERENTE)");
        }
        return;
    }
    if (s_diag && s_linhasDiag < 400) {
        // So objetos perto do jogador (geladeira etc.): os de longe sao animacoes de carga.
        float p[3] = {};
        Vec3 j{};
        if (!Posicao(dono, p) || !game::LocalPlayerPos(j)) return;
        float dx = p[0] - j.x, dy = p[1] - j.y, dz = p[2] - j.z;
        if (dx * dx + dy * dy + dz * dz > 6.f * 6.f) return;
        uint32_t uniq = 0, id = 0; Rd(n + off::Node_UniqueID, uniq); Rd(n + off::Node_ID, id);
        static uint32_t ultNome = 0; static uintptr_t ultNo = 0;
        if (nome != ultNome || n != ultNo) {
            ultNome = nome; ultNo = n;
            ++s_linhasDiag;
            Log("[obj] objeto %08X (flags %04X, em %.1f %.1f %.1f) tocou animacao: no %p unique %08X id %08X", nome, fl, p[0], p[1], p[2],
                node, uniq, id);
        }
    }
}

void __fastcall hkPlay(void* ctrl, void* node, char flag)
{
    if (node) {
        __try { Observar(ctrl, node); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    oPlay(ctrl, node, flag);
}

// A porta mudou de estado de verdade: manda para o outro jogo. Abrir usa a animacao vista logo antes
// (s_pend); se foi uma animacao que a porta nao lista (algumas portas tem outras), o lado vem da conta.
void ObservarSetOpen(uintptr_t porta, bool abrir)
{
    uint8_t aberta = 0, auto_ = 0;
    Rd(porta + off::Door_Open, aberta);
    Rd(porta + off::Door_AutoClose, auto_);
    if ((aberta != 0) == abrir) return;          // nada muda
    uintptr_t dono = 0; Rd(porta + off::Comp_SimObject, dono);
    uint32_t nome = 0; if (dono) Rd(dono + off::Obj_Name, nome);
    if (t_aplicando || !nome) return;
    DWORD agora = GetTickCount();
    auto it = s_ultimaPorta.find(nome);
    bool recente = it != s_ultimaPorta.end() && agora - it->second < 1000;   // acabou de chegar da rede
    int q = 2;
    const char* origem = "";
    if (abrir) {
        auto pe = s_pend.find(nome);
        if (pe != s_pend.end() && pe->second.enviada && agora - pe->second.t < 5000) {
            if (s_diag) Log("[obj] porta %08X: SetOpen(1) %u ms depois do inicio da animacao (ja mandada).", nome, agora - pe->second.t);
            pe->second.enviada = false;
            return;
        }
        if (pe != s_pend.end() && agora - pe->second.t < 1500 && (pe->second.q == 0 || pe->second.q == 1)) {
            q = pe->second.q; origem = "animacao do jogo";
        } else {
            float d0 = 0, d1 = 0;
            q = LadoPeloJogador(dono, &d0, &d1);
            if (q < 0) q = 0;
            origem = "conta pela posicao";
            if (s_diag) Log("[obj]   lado pela conta: d0 %.2f d1 %.2f -> %s", d0, d1, NomeAnim(q));
        }
    }
    if (s_diag) Log("[obj] porta %08X: %s (%s)%s%s", nome, abrir ? NomeAnim(q) : "fechou", abrir ? origem : (auto_ ? "fecha sozinha" : "fechada por alguem"),
                    recente ? ", veio da rede ha pouco" : "", Conectado() ? "" : ", sem amigo");
    if (recente || !Conectado()) return;
    if (!abrir && auto_) return;                 // cada jogo fecha a sua
    s_ultimaPorta[nome] = agora;
    Enfileirar(OBJ_PORTA, static_cast<uint8_t>(q), nome);
    ++s_enviadas;
}

void __fastcall hkSetOpen(void* porta, bool abrir)
{
    __try { ObservarSetOpen(reinterpret_cast<uintptr_t>(porta), abrir); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
    oSetOpen(porta, abrir);
}

// ---------------------------------------------------------------------------------------------
// Aplicar (thread do jogo)

uintptr_t AcharPorta(uint32_t nome)
{
    uintptr_t cab = game::Base() + rva::DoorList, no = 0;
    if (!Rd(cab + 8, no)) return 0;
    for (int guarda = 0; no && no != cab && guarda < 20000; ++guarda) {
        uintptr_t porta = no - 0x40, dono = 0;
        uint32_t n = 0;
        if (Rd(porta + off::Comp_SimObject, dono) && dono && Rd(dono + off::Obj_Name, n) && n == nome) return porta;
        if (!Rd(no + 8, no)) return 0;
    }
    return 0;
}

// Porta mais perto de um ponto (para o teste pelo console).
uintptr_t PortaPerto(const float p[3], float* dist)
{
    uintptr_t cab = game::Base() + rva::DoorList, no = 0, melhor = 0;
    float md = 1e30f;
    if (!Rd(cab + 8, no)) return 0;
    for (int guarda = 0; no && no != cab && guarda < 20000; ++guarda) {
        uintptr_t porta = no - 0x40, dono = 0;
        float q[3];
        if (Rd(porta + off::Comp_SimObject, dono) && dono && Posicao(dono, q)) {
            float d = (q[0] - p[0]) * (q[0] - p[0]) + (q[1] - p[1]) * (q[1] - p[1]) + (q[2] - p[2]) * (q[2] - p[2]);
            if (d < md) { md = d; melhor = porta; }
        }
        if (!Rd(no + 8, no)) break;
    }
    if (dist) *dist = sqrtf(md);
    return melhor;
}

bool TocarPorta(uintptr_t porta, int q)
{
    uintptr_t dono = 0, node = 0;
    if (!Rd(porta + off::Comp_SimObject, dono) || !dono) return false;
    Rd(porta + (q == 0 ? off::Door_NodeL : q == 1 ? off::Door_NodeR : off::Door_NodeClose), node);
    uintptr_t atc = ArvoreDe(dono);
    uint32_t nome = 0; Rd(dono + off::Obj_Name, nome);
    if (!node || !atc) {
        Log("[obj] porta %08X: sem animacao/arvore (node %p, arvore %p).", nome, (void*)node, (void*)atc);
        return false;
    }
    t_aplicando = true;
    __try {
        oPlay(reinterpret_cast<void*>(atc + off::ATC_Controller), reinterpret_cast<void*>(node), 0);
        oSetOpen(reinterpret_cast<void*>(porta), q != 2);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        t_aplicando = false;
        Log("[obj] ERRO 0x%08X ao tocar a porta %08X.", GetExceptionCode(), nome);
        return false;
    }
    t_aplicando = false;
    s_ultimaPorta[nome] = GetTickCount();
    return true;
}

void Aplicar(const PktObj& p)
{
    if (p.kind != OBJ_PORTA || p.arg > 2) return;
    uintptr_t porta = AcharPorta(p.name);
    if (!porta) {
        ++s_semPorta;
        Log("[obj] porta %08X (%s) nao esta carregada aqui.", p.name, NomeAnim(p.arg));
        return;
    }
    uint8_t aberta = 0; Rd(porta + off::Door_Open, aberta);
    if ((p.arg != 2) == (aberta != 0)) {
        if (s_diag) Log("[obj] porta %08X ja esta %s.", p.name, aberta ? "aberta" : "fechada");
        s_ultimaPorta[p.name] = GetTickCount();
        return;
    }
    if (TocarPorta(porta, p.arg)) {
        ++s_aplicadas;
        DWORD agora = GetTickCount();
        int rede = static_cast<int>(p.b - p.a), fila = static_cast<int>(agora - p.b);
        if (rede >= 0 && rede < 10000)   // so faz sentido com o mesmo relogio (duas copias no mesmo PC)
            Log("[obj] porta %08X: %s (do amigo; rede %d ms, ate aplicar %d ms).", p.name, NomeAnim(p.arg), rede, fila);
        else
            Log("[obj] porta %08X: %s (do amigo; ate aplicar %d ms).", p.name, NomeAnim(p.arg), fila);
    }
}

void AplicarSeguro(const PktObj& p)
{
    __try { Aplicar(p); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[obj] ERRO ao aplicar a porta %08X.", p.name); }
}

void StatusAgora()
{
    float p[3] = {}, d = 0;
    Vec3 j{};
    uintptr_t porta = 0;
    uint32_t nome = 0; uint8_t aberta = 0, auto_ = 0;
    if (game::LocalPlayerPos(j)) { p[0] = j.x; p[1] = j.y; p[2] = j.z; porta = PortaPerto(p, &d); }
    if (porta) {
        uintptr_t dono = 0;
        if (Rd(porta + off::Comp_SimObject, dono) && dono) Rd(dono + off::Obj_Name, nome);
        Rd(porta + off::Door_Open, aberta); Rd(porta + off::Door_AutoClose, auto_);
    }
    Log("[obj] portas: enviadas %u, recebidas %u, aplicadas %u, nao carregadas %u; diag %s.",
        s_enviadas, s_recebidas, s_aplicadas, s_semPorta, s_diag ? "ligado" : "desligado");
    if (porta) Log("[obj] porta mais perto: %08X a %.1f m, %s, %s.", nome, d, aberta ? "aberta" : "fechada", auto_ ? "fecha sozinha" : "fica aberta");
}

std::atomic<int> s_teste{ -1 };   // 0-2 porta mais perto, 3 status, 4 listar, 5 testar todas, 6 parar

// ---------------------------------------------------------------------------------------------
// Todas as portas carregadas: lista (CSV) e teste automatico (abre uma por uma e manda para o amigo).

struct InfoPorta { uintptr_t porta; uint32_t nome; float p[3]; float d; bool L, R, C, auto_, aberta, arvore; };

std::vector<InfoPorta> ColetarPortas()
{
    std::vector<InfoPorta> v;
    Vec3 j{}; bool temJ = game::LocalPlayerPos(j);
    uintptr_t cab = game::Base() + rva::DoorList, no = 0;
    if (!Rd(cab + 8, no)) return v;
    for (int guarda = 0; no && no != cab && guarda < 20000; ++guarda) {
        uintptr_t porta = no - 0x40, dono = 0;
        InfoPorta k{};
        k.porta = porta;
        if (Rd(porta + off::Comp_SimObject, dono) && dono) {
            uintptr_t L = 0, R = 0, C = 0; uint8_t au = 0, ab = 0;
            Rd(dono + off::Obj_Name, k.nome);
            Rd(porta + off::Door_NodeL, L); Rd(porta + off::Door_NodeR, R); Rd(porta + off::Door_NodeClose, C);
            Rd(porta + off::Door_AutoClose, au); Rd(porta + off::Door_Open, ab);
            k.L = L != 0; k.R = R != 0; k.C = C != 0; k.auto_ = au != 0; k.aberta = ab != 0;
            k.arvore = ArvoreDe(dono) != 0;
            Posicao(dono, k.p);
            k.d = temJ ? sqrtf((k.p[0] - j.x) * (k.p[0] - j.x) + (k.p[1] - j.y) * (k.p[1] - j.y) + (k.p[2] - j.z) * (k.p[2] - j.z)) : 0.f;
            v.push_back(k);
        }
        if (!Rd(no + 8, no)) break;
    }
    std::sort(v.begin(), v.end(), [](const InfoPorta& a, const InfoPorta& b) { return a.d < b.d; });
    return v;
}

void ListarPortasAgora()
{
    auto v = ColetarPortas();
    std::wstring path = g_modDir + L"\\sdcoop_portas_" + std::to_wstring(g_copia) + L".csv";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"wb") == 0 && f) {
        fprintf(f, "nome,x,y,z,dist,anim_esq,anim_dir,anim_fechar,fecha_sozinha,aberta,arvore\n");
        for (auto& k : v)
            fprintf(f, "%08X,%.2f,%.2f,%.2f,%.1f,%d,%d,%d,%d,%d,%d\n", k.nome, k.p[0], k.p[1], k.p[2], k.d, k.L, k.R, k.C, k.auto_, k.aberta, k.arvore);
        fclose(f);
    }
    int abriveis = 0, soUm = 0, semArvore = 0;
    for (auto& k : v) { if (k.L || k.R) ++abriveis; if (k.L != k.R) ++soUm; if (!k.arvore) ++semArvore; }
    Log("[obj] portas carregadas agora: %d (%d com animacao de abrir, %d com so um lado, %d sem arvore). Lista: sdcoop_portas_%d.csv",
        static_cast<int>(v.size()), abriveis, soUm, semArvore, g_copia);
    for (size_t i = 0; i < v.size() && i < 8; ++i)
        Log("[obj]   %08X a %.1f m: esq %d dir %d fechar %d, %s, %s", v[i].nome, v[i].d, v[i].L, v[i].R, v[i].C,
            v[i].auto_ ? "fecha sozinha" : "fica aberta", v[i].aberta ? "aberta" : "fechada");
}

struct TesteGeral {
    bool ativo = false;
    std::vector<InfoPorta> fila;
    size_t i = 0;
    DWORD prox = 0;
    uintptr_t fecharPorta = 0; uint32_t fecharNome = 0; DWORD fecharEm = 0;
    int ok = 0, falhou = 0;
} s_tg;

void TesteGeralComecar()
{
    s_tg = TesteGeral{};
    for (auto& k : ColetarPortas())
        if ((k.L || k.R) && k.arvore && !k.aberta && k.d < 80.f && s_tg.fila.size() < 60) s_tg.fila.push_back(k);
    s_tg.ativo = !s_tg.fila.empty();
    s_tg.prox = GetTickCount();
    Log("[obj] teste geral: %d portas fechadas com animacao a ate 80 m. Uma a cada 2 s; o amigo deve abrir a mesma.%s",
        static_cast<int>(s_tg.fila.size()), Conectado() ? "" : " (SEM AMIGO CONECTADO: so abre aqui)");
}

void TesteGeralPasso()
{
    if (!s_tg.ativo) return;
    DWORD agora = GetTickCount();
    if (s_tg.fecharPorta && static_cast<int>(agora - s_tg.fecharEm) >= 0) {
        // Porta que nao fecha sozinha: fecha aqui e no amigo.
        if (TocarPorta(s_tg.fecharPorta, 2) && Conectado()) Enfileirar(OBJ_PORTA, 2, s_tg.fecharNome);
        s_tg.fecharPorta = 0;
    }
    if (static_cast<int>(agora - s_tg.prox) < 0) return;
    if (s_tg.i >= s_tg.fila.size()) {
        if (s_tg.fecharPorta) return;
        s_tg.ativo = false;
        Log("[obj] teste geral: fim. Abriram aqui: %d, falharam aqui: %d. Veja no log do amigo as linhas \"(do amigo\" e \"nao esta carregada\".",
            s_tg.ok, s_tg.falhou);
        return;
    }
    const InfoPorta& k = s_tg.fila[s_tg.i++];
    s_tg.prox = agora + 2000;
    uintptr_t porta = AcharPorta(k.nome);           // pode ter descarregado
    int q = k.L ? 0 : 1;
    if (porta && TocarPorta(porta, q)) {
        ++s_tg.ok;
        if (Conectado()) { Enfileirar(OBJ_PORTA, static_cast<uint8_t>(q), k.nome); ++s_enviadas; }
        Log("[obj] teste geral %d/%d: porta %08X (%.1f m) %s.", static_cast<int>(s_tg.i), static_cast<int>(s_tg.fila.size()), k.nome, k.d, NomeAnim(q));
        if (!k.auto_) { s_tg.fecharPorta = porta; s_tg.fecharNome = k.nome; s_tg.fecharEm = agora + 1500; }
    } else {
        ++s_tg.falhou;
        Log("[obj] teste geral %d/%d: porta %08X FALHOU aqui (%s).", static_cast<int>(s_tg.i), static_cast<int>(s_tg.fila.size()), k.nome,
            porta ? "sem animacao" : "descarregou");
    }
}

// ---------------------------------------------------------------------------------------------
// Testes automaticos: abrir/fechar uma porta pelo nome (como o jogador faria: aqui e no amigo) e
// publicar as portas perto do jogador.
struct PedidoPorta { uint32_t nome; int q; };
std::mutex s_pedMtx;
std::deque<PedidoPorta> s_pedidos;

void AtenderPedidos()
{
    std::deque<PedidoPorta> fila;
    { std::lock_guard<std::mutex> lk(s_pedMtx); fila.swap(s_pedidos); }
    for (auto& pd : fila) {
        uintptr_t porta = AcharPorta(pd.nome);
        if (!porta) { Log("[obj] porta %08X: nao esta carregada (pedido do teste).", pd.nome); continue; }
        int q = pd.q;
        if (q < 0) {   // lado nao dado: o que a porta tiver
            uintptr_t L = 0; Rd(porta + off::Door_NodeL, L);
            q = L ? 0 : 1;
        }
        if (!TocarPorta(porta, q)) continue;
        Log("[obj] porta %08X: %s (pedido do teste)%s.", pd.nome, NomeAnim(q), Conectado() ? ", mandada ao amigo" : ", sem amigo");
        if (Conectado()) { Enfileirar(OBJ_PORTA, static_cast<uint8_t>(q), pd.nome); ++s_enviadas; }
    }
}

void PublicarParaTeste()
{
    static DWORD ult = 0;
    DWORD agora = GetTickCount();
    if (!teste::Ativo() || agora - ult < 500) return;
    ult = agora;
    teste::Portas t;
    t.quandoMs = agora;
    t.enviadas = s_enviadas; t.recebidas = s_recebidas; t.aplicadas = s_aplicadas; t.naoCarregadas = s_semPorta;
    for (auto& k : ColetarPortas()) {
        if (t.perto.size() >= 40) break;
        t.perto.push_back({ k.nome, { k.p[0], k.p[1], k.p[2] }, k.d, k.aberta, k.auto_, k.L, k.R });
    }
    teste::PublicarPortas(std::move(t));
}

} // namespace

namespace obj {

bool Install()
{
    if (!game::IsKnownBuild()) return false;
    void* a = reinterpret_cast<void*>(game::Base() + rva::AC_Play);
    void* b = reinterpret_cast<void*>(game::Base() + rva::Door_SetOpen);
    bool ok = MH_CreateHook(a, &hkPlay, reinterpret_cast<void**>(&oPlay)) == MH_OK && MH_EnableHook(a) == MH_OK;
    ok = ok && MH_CreateHook(b, &hkSetOpen, reinterpret_cast<void**>(&oSetOpen)) == MH_OK && MH_EnableHook(b) == MH_OK;
    Log(ok ? "[obj] portas sincronizadas: pronto. Console: objs | porta e/d/f | portas | portas testar/parar | objs diag 0/1."
           : "[obj] falha ao instalar os hooks das portas.");
    return ok;
}

void Atualizar()
{
    std::deque<PktObj> fila;
    { std::lock_guard<std::mutex> lk(s_mtx); fila.swap(s_entrada); }
    for (auto& p : fila) AplicarSeguro(p);
    AtenderPedidos();
    PublicarParaTeste();
    TesteGeralPasso();
    int t = s_teste.exchange(-1);
    if (t == 3) { StatusAgora(); return; }
    if (t == 4) { ListarPortasAgora(); return; }
    if (t == 5) { TesteGeralComecar(); return; }
    if (t == 6) { if (s_tg.ativo) Log("[obj] teste geral parado."); s_tg.ativo = false; return; }
    if (t >= 0) {
        Vec3 j{};
        if (!game::LocalPlayerPos(j)) { Log("[obj] teste: sem jogador."); return; }
        float p[3] = { j.x, j.y, j.z }, d = 0;
        uintptr_t porta = PortaPerto(p, &d);
        uintptr_t dono = 0; uint32_t nome = 0;
        if (porta && Rd(porta + off::Comp_SimObject, dono) && dono) Rd(dono + off::Obj_Name, nome);
        if (!porta) { Log("[obj] teste: nenhuma porta carregada."); return; }
        Log("[obj] teste: porta %08X a %.1f m: %s.", nome, d, NomeAnim(t));
        TocarPorta(porta, t);
    }
}

void PegarSaida(std::vector<std::vector<uint8_t>>& out)
{
    std::lock_guard<std::mutex> lk(s_mtx);
    for (auto& v : s_saida) out.push_back(std::move(v));
    s_saida.clear();
}

void Receber(const void* data, size_t len)
{
    if (len < sizeof(PktObj)) return;
    PktObj p;
    memcpy(&p, data, sizeof(p));
    p.b = GetTickCount();                        // hora da chegada (o b do pacote nao e usado)
    std::lock_guard<std::mutex> lk(s_mtx);
    if (s_entrada.size() < 256) s_entrada.push_back(p);
    ++s_recebidas;
}

void Status() { s_teste = 3; }   // o trabalho e feito no thread do jogo

void TestarPorta(int qual) { if (qual >= 0 && qual <= 2) s_teste = qual; }
void ListarPortas() { s_teste = 4; }
void TestarTodas(bool ligar) { s_teste = ligar ? 5 : 6; }
void Diag(bool ligar) { s_diag = ligar; Log("[obj] diag %s.", ligar ? "ligado" : "desligado"); }

void MexerPorta(uint32_t nome, int qual)
{
    std::lock_guard<std::mutex> lk(s_pedMtx);
    if (s_pedidos.size() < 64) s_pedidos.push_back({ nome, qual });
}

} // namespace obj
