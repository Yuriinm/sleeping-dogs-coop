// Veiculos coop. Ver veiculo.h e docs/MODLOG.md ("Veiculos").
//
// O que o jogo tem (IDA do DE + SDK SDmodding, conferido 25/11):
//  - veiculo = SimObject com componentes; [23] VehicleDriverInterface (Human/Ai/RemoteDriverComponent),
//    [30] VehicleOccupantComponent (+0x68 motorista), [34] PhysicsMoverInterface (PMI);
//  - PMI +0x58 VehicleInput (direcao, peso, acelerador, acelerador cru, flags em +0x68),
//    +0x288 PhysicsVehicle*; PhysicsVehicle +0x60 RigidBody* (UFG), RigidBody +0xA8 hkpRigidBody*;
//  - RigidBody::Get/SetVelocity, Get/SetAngularVelocity, Get/SetTransform aceitam qVector3/qMatrix44
//    e acordam o corpo; a fisica continua normal (colisao com personagens, chao, outros carros);
//  - lista global de PMI em 0x2091398 (qNode em PMI+0x48). 0x58BF60 percorre essa lista depois do
//    passo da fisica e chama o update de cada um (input -> hkpVehicleInstance para o proximo passo):
//    e ali, antes do original, que a replica recebe correcao e input;
//  - SceneObjectProperties::GetArchetypePropertiesName (0x23C000): o arquetipo do veiculo
//    ("object-physical-vehicle-625MHCTaxi01", "...-270DX_Reward01"...), igual nos dois jogos;
//  - PlaceCharacterInVehicle(personagem, veiculo, papel, addAI, destroyEquipped, ignoreRole) 0x686500:
//    papel 4 motorista, 5 passageiro; sem IA e sem motorista o jogo cria RemoteDriverComponent;
//  - ExitVehicleNow(obj, forcarLimparMotorista, eventos, eventosCamera) 0x679040.
#include "veiculo.h"
#include "common.h"
#include "game.h"
#include "net.h"
#include "proto.h"
#include "teste.h"
#include "fantoche.h"
#include <MinHook.h>
#include <atomic>
#include <cmath>
#include <cctype>
#include <cstddef>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

using namespace proto;

namespace {

namespace rva {
constexpr uintptr_t PlaceInVehicle = 0x686500;
constexpr uintptr_t ExitNow        = 0x679040;
constexpr uintptr_t ExitNoAnim     = 0x678340;
constexpr uintptr_t LockHighLod    = 0x67FE20;  // PMI::LockHighLod(this, modo 0 = para sempre, tempo)
constexpr uintptr_t RB_GetVel      = 0xAB9F0;
constexpr uintptr_t RB_GetAng      = 0xA95D0;
constexpr uintptr_t RB_SetVel      = 0xB28F0;
constexpr uintptr_t RB_SetAng      = 0xB0670;
constexpr uintptr_t RB_SetXf       = 0xB26D0;
constexpr uintptr_t RB_GetXf       = 0xAB6F0;
constexpr uintptr_t ArqNome        = 0x23C000;
constexpr uintptr_t MoversUpdate   = 0x58BF60;
constexpr uintptr_t ListaMovers    = 0x2091398;
constexpr uintptr_t SpawnObject    = 0x5B73A0;
constexpr uintptr_t CondNegaRoubo  = 0x2919C0;  // VehicleDeniesHijackCondition::Match (arvore de acoes)
constexpr uintptr_t CondNegaPorta  = 0x291820;  // VehicleDeniesGetInDriverSideCondition::Match
constexpr uintptr_t CondNegaAliadoMot = 0x291680; // VehicleDeniesAllyDriverCondition::Match
constexpr uintptr_t CondNegaAliadoPas = 0x291750; // VehicleDeniesAllyPassengerCondition::Match
constexpr uintptr_t EntrandoSaindo = 0x53A5E0;
constexpr uintptr_t CondFaccao     = 0x2839F0;  // IsFactionStandingCondition::Match
constexpr uintptr_t SetTarget      = 0x54EF80;  // TargetingSystemBaseComponent::SetTarget(ts, slot, obj)
constexpr uintptr_t SetTargetLock  = 0x54F0A0;  // TargetingSystemBaseComponent::SetTargetLock(ts, slot, lock, ?)
constexpr uintptr_t CaminhoTexto   = 0x15DEB0;  // monta um caminho da arvore de acoes a partir do texto
constexpr uintptr_t AcharNo        = 0x26DAA0;  // caminho -> no
constexpr uintptr_t TocarNo        = 0x2705F0;  // ActionContext: toca o no agora (como Actor._animate)  // CharacterOccupantComponent::IsEnteringOrExiting
}
namespace off {
constexpr uintptr_t Obj_Flags     = 0x4C;
constexpr uintptr_t Obj_SceneObj  = 0x50;
constexpr uintptr_t Obj_Comps     = 0x68;
constexpr uintptr_t Comp_SimObj   = 0x28;
constexpr uintptr_t Occ_Veiculo   = 0x70;   // CharacterOccupantComponent::mCurrentVOC
constexpr uintptr_t Voc_Motorista = 0x68;   // VehicleOccupantComponent::mpDriver.m_pPointer
constexpr uintptr_t Pmi_No        = 0x48;
constexpr uintptr_t Pmi_Input     = 0x58;
constexpr uintptr_t Pmi_Fisica    = 0x288;
constexpr uintptr_t Pv_Rb         = 0x60;
constexpr uintptr_t Rb_Havok      = 0xA8;
constexpr uintptr_t Hp_Vida       = 0x54;
constexpr uintptr_t Rag_Peso      = 0x80;
}
namespace comp {
constexpr int Driver = 23, VehOcc = 30, Pmi = 34;          // veiculo
constexpr int Targeting = 20, Health = 6, Ragdoll = 42, Ocupante = 44;     // personagem
constexpr int FisicaPers = 27;   // CharacterPhysicsComponent (+564 modo pedido, +560 modo aplicado)
}
constexpr int kMotorista = 4, kPassageiro = 5;

using Place_t    = void(__fastcall*)(void*, void*, int, bool, bool, bool);
using ExitNow_t  = void(__fastcall*)(void*, bool, bool, bool);
using Exit_t     = void(__fastcall*)(void*);
using Lock_t     = void(__fastcall*)(void*, int, float);
using RbVec_t    = void*(__fastcall*)(void*, float*);
using RbSet_t    = void(__fastcall*)(void*, const float*);
using ArqNome_t  = const uint32_t*(__fastcall*)(void*);
using Movers_t   = void(__fastcall*)(void*);
using Spawn_t    = void*(__fastcall*)(const uint32_t*, void*, const float*, unsigned, int, void*);

template <typename F>
F Fn(uintptr_t r) { return reinterpret_cast<F>(game::Base() + r); }

template <typename T>
bool Rd(uintptr_t a, T& out)
{
    __try { out = *reinterpret_cast<T*>(a); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool RdBuf(uintptr_t a, void* out, size_t n)
{
    __try { memcpy(out, reinterpret_cast<void*>(a), n); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
template <typename T>
bool Wr(uintptr_t a, const T& v)
{
    __try { *reinterpret_cast<T*>(a) = v; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

uintptr_t Comp(uintptr_t obj, int idx)
{
    uintptr_t comps = 0, c = 0;
    if (!obj || !Rd(obj + off::Obj_Comps, comps) || !comps) return 0;
    Rd(comps + static_cast<uintptr_t>(idx) * 16, c);
    return c;
}
uintptr_t Pmi(uintptr_t veh) { return Comp(veh, comp::Pmi); }
uintptr_t RigidBody(uintptr_t veh)
{
    uintptr_t pmi = Pmi(veh), pv = 0, rb = 0;
    if (!pmi || !Rd(pmi + off::Pmi_Fisica, pv) || !pv || !Rd(pv + off::Pv_Rb, rb)) return 0;
    uintptr_t hk = 0;
    if (!rb || !Rd(rb + off::Rb_Havok, hk) || !hk) return 0;   // sem corpo Havok (LOD baixo / descarregado)
    return rb;
}

// Chamadas do jogo protegidas (as funcoes com objetos C++ nao podem ter __try).
bool Sentar(uintptr_t pers, uintptr_t veh, int papel)
{
    __try { Fn<Place_t>(rva::PlaceInVehicle)(reinterpret_cast<void*>(pers), reinterpret_cast<void*>(veh), papel, false, false, false); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void SairAgora(uintptr_t pers)
{
    __try { Fn<ExitNow_t>(rva::ExitNow)(reinterpret_cast<void*>(pers), true, true, true); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void SairSemAnim(uintptr_t pers)
{
    __try { Fn<Exit_t>(rva::ExitNoAnim)(reinterpret_cast<void*>(pers)); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
// Tira do banco so pelo lado do veiculo: VehicleOccupantComponent::RemoveOccupant (0x689760; ele tambem zera o veiculo
// do CharacterOccupantComponent). Nao toca a arvore de acoes: o ExitVehicleNoAnim toca o SeatDetach\Immediate, que
// troca a acao atual e desligava o ragdoll da queda.
bool TirarDoBanco(uintptr_t pers)
{
    uintptr_t occ = Comp(pers, comp::Ocupante), voc = 0;
    if (!occ || !Rd(occ + off::Occ_Veiculo, voc) || !voc) return false;
    __try { Fn<void(__fastcall*)(void*, void*)>(0x689760)(reinterpret_cast<void*>(voc), reinterpret_cast<void*>(occ)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}

// ------------------------------------------------------------ matematica (matriz do jogo: linhas = eixos, linha 3 = posicao)
struct Q { float x, y, z, w; };
Q Mul(const Q& a, const Q& b)
{
    return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
             a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
             a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
Q Conj(const Q& a) { return { -a.x, -a.y, -a.z, a.w }; }
Q Norm(Q q) { float n = sqrtf(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w); if (n < 1e-6f) return { 0, 0, 0, 1 }; return { q.x / n, q.y / n, q.z / n, q.w / n }; }
// R (coluna) = transposta da 3x3 do jogo: R[i][j] = m[j*4+i]
Q DeMatriz(const float* m)
{
    float r00 = m[0], r11 = m[5], r22 = m[10];
    float r21 = m[6], r12 = m[9], r02 = m[8], r20 = m[2], r10 = m[1], r01 = m[4];
    Q q;
    float tr = r00 + r11 + r22;
    if (tr > 0) { float s = sqrtf(tr + 1.0f) * 2; q = { (r21 - r12) / s, (r02 - r20) / s, (r10 - r01) / s, 0.25f * s }; }
    else if (r00 > r11 && r00 > r22) { float s = sqrtf(1.0f + r00 - r11 - r22) * 2; q = { 0.25f * s, (r01 + r10) / s, (r02 + r20) / s, (r21 - r12) / s }; }
    else if (r11 > r22) { float s = sqrtf(1.0f + r11 - r00 - r22) * 2; q = { (r01 + r10) / s, 0.25f * s, (r12 + r21) / s, (r02 - r20) / s }; }
    else { float s = sqrtf(1.0f + r22 - r00 - r11) * 2; q = { (r02 + r20) / s, (r12 + r21) / s, 0.25f * s, (r10 - r01) / s }; }
    return Norm(q);
}
void ParaMatriz(const Q& q, const float* p, float* m)
{
    float x = q.x, y = q.y, z = q.z, w = q.w;
    float R[3][3] = {
        { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w),     2 * (x * z + y * w) },
        { 2 * (x * y + z * w),     1 - 2 * (x * x + z * z), 2 * (y * z - x * w) },
        { 2 * (x * z - y * w),     2 * (y * z + x * w),     1 - 2 * (x * x + y * y) } };
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) m[j * 4 + i] = R[i][j];
    m[3] = m[7] = m[11] = 0;
    m[12] = p[0]; m[13] = p[1]; m[14] = p[2]; m[15] = 1;
}
// Gira q pela velocidade angular w (mundo) durante t segundos.
Q Integrar(const Q& q, const float* w, float t)
{
    float ang = sqrtf(w[0] * w[0] + w[1] * w[1] + w[2] * w[2]) * t;
    if (ang < 1e-6f) return q;
    float s = sinf(ang * 0.5f) / (ang / t);
    Q d = { w[0] * s, w[1] * s, w[2] * s, cosf(ang * 0.5f) };
    return Norm(Mul(d, q));
}
// Rotacao que leva a em b, como eixo*angulo (mundo).
float Erro(const Q& alvo, const Q& atual, float* eixoAng)
{
    Q e = Mul(alvo, Conj(atual));
    if (e.w < 0) e = { -e.x, -e.y, -e.z, -e.w };
    float w = e.w > 1 ? 1 : e.w;
    float ang = 2.0f * acosf(w);
    float s = sqrtf(1 - w * w);
    if (s < 1e-5f) { eixoAng[0] = eixoAng[1] = eixoAng[2] = 0; return 0; }
    eixoAng[0] = e.x / s * ang; eixoAng[1] = e.y / s * ang; eixoAng[2] = e.z / s * ang;
    return ang;
}
float Len(const float* v) { return sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
float Dist(const float* a, const float* b) { float d[3] = { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; return Len(d); }

// ------------------------------------------------------------ leitura do jogo
bool LerXf(uintptr_t obj, float* m) { return fantoche::util::LerMatriz(obj, m); }
bool LerVel(uintptr_t rb, float* v, float* w)
{
    float a[4] = {}, b[4] = {};
    __try { Fn<RbVec_t>(rva::RB_GetVel)(reinterpret_cast<void*>(rb), a); Fn<RbVec_t>(rva::RB_GetAng)(reinterpret_cast<void*>(rb), b); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    memcpy(v, a, 12); memcpy(w, b, 12);
    return true;
}
void RB_PorXf(uintptr_t rb, const float* m)
{
    alignas(16) float mm[16]; memcpy(mm, m, sizeof(mm));
    const float zero[4] = {};
    __try {
        Fn<RbSet_t>(rva::RB_SetXf)(reinterpret_cast<void*>(rb), mm);
        Fn<RbSet_t>(rva::RB_SetVel)(reinterpret_cast<void*>(rb), zero);
        Fn<RbSet_t>(rva::RB_SetAng)(reinterpret_cast<void*>(rb), zero);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
uint32_t Arquetipo(uintptr_t veh)
{
    uintptr_t sop = 0;
    if (!Rd(veh + off::Obj_SceneObj, sop) || !sop) return 0;
    uint32_t s = 0;
    __try { const uint32_t* p = Fn<ArqNome_t>(rva::ArqNome)(reinterpret_cast<void*>(sop)); if (p) s = *p; }
    __except (EXCEPTION_EXECUTE_HANDLER) { s = 0; }
    return s == 0xFFFFFFFFu ? 0 : s;
}
// Veiculo e papel (4/5) do personagem; 0 se a pe.
uintptr_t VeiculoDe(uintptr_t pers, int* papel)
{
    if (papel) *papel = 0;
    uintptr_t occ = Comp(pers, comp::Ocupante), voc = 0, veh = 0, mot = 0;
    if (!occ || !Rd(occ + off::Occ_Veiculo, voc) || !voc || !Rd(voc + off::Comp_SimObj, veh) || !veh) return 0;
    Rd(voc + off::Voc_Motorista, mot);
    if (papel) *papel = mot == pers ? kMotorista : kPassageiro;
    return veh;
}
// Animacao de entrar/sair do veiculo tocando (o personagem ainda nao esta "sentado").
bool EntrandoOuSaindo(uintptr_t pers)
{
    uintptr_t occ = Comp(pers, comp::Ocupante);
    if (!occ) return false;
    bool r = false;
    __try { r = Fn<bool(__fastcall*)(void*)>(rva::EntrandoSaindo)(reinterpret_cast<void*>(occ)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { r = false; }
    return r;
}
// Tipo do veiculo (componente 3, +168): 1 moto, 6 scooter (como no PlaceCharacterInVehicle).
int TipoVeiculo(uintptr_t veh)
{
    uintptr_t c = Comp(veh, 3);
    int t = -1;
    if (c) Rd(c + 168, t);
    return t;
}
// Ragdoll ligado agora. O peso (+0x80) fica em 1,0 depois de levantar; o estado (+136) volta a 5. Medido: 0,0/5 antes
// de cair, 1,0/1 em ragdoll, 1,0/5 de pe de novo (o RagdollImpulseTask tambem so age com estado <= 1).
bool Caido(uintptr_t pers)
{
    uintptr_t rag = Comp(pers, comp::Ragdoll);
    float peso = 0;
    uint32_t estado = 99;
    return rag && Rd(rag + off::Rag_Peso, peso) && peso > 0.3f && Rd(rag + 136, estado) && estado <= 1;
}
int Vida(uintptr_t pers)
{
    uintptr_t h = Comp(pers, comp::Health);
    float v = -1;
    if (h) Rd(h + off::Hp_Vida, v);
    return static_cast<int>(v);
}

// Todos os veiculos vivos (lista global dos PMI).
void Vivos(std::vector<uintptr_t>& out)
{
    out.clear();
    uintptr_t head = game::Base() + rva::ListaMovers, no = 0;
    if (!Rd(head + 8, no)) return;
    for (int guarda = 0; no && no != head && guarda < 2048; ++guarda) {
        uintptr_t pmi = no - off::Pmi_No, obj = 0;
        if (Rd(pmi + off::Comp_SimObj, obj) && obj) out.push_back(obj);
        if (!Rd(no + 8, no)) break;
    }
}

// ------------------------------------------------------------ tabela de veiculos
struct Amostra {
    float p[3]; Q q; float v[3], w[3];
    int8_t dir, acel; uint8_t flags;
    DWORD rx;           // GetTickCount local quando chegou
};
struct Veic {
    uint32_t id = 0, arq = 0, epoca = 0;
    uintptr_t obj = 0;
    bool souDono = false, replica = false, ok = false, travouLod = false;
    void* ps = nullptr; DWORD cargaDesde = 0;
    Amostra a{}; bool temAmostra = false;
    int papelAmigo = 0;         // onde o amigo esta sentado neste veiculo (4/5/0)
    DWORD ultEnvio = 0;
    float erro = 0, erroAng = 0, alvo[3] = {};
};
std::unordered_map<uint32_t, Veic> s_veics;   // so no thread do jogo
uint32_t s_contador = 0;

// rede (render <-> jogo)
std::mutex s_mtx;
std::deque<std::vector<uint8_t>> s_entrada;   // PKT_VEIC e PKT_VEIC_EVT recebidos
std::vector<std::vector<uint8_t>> s_saidaEst, s_saidaEvt;
uint32_t s_seq = 0;
std::atomic<uint32_t> s_enviados{0}, s_recebidos{0};
uint32_t s_criados = 0, s_teleportes = 0, s_trocasDono = 0, s_atropelamentos = 0;
std::atomic<bool> s_desconectou{false};

// estado local
uintptr_t s_fantocheVeic = 0;   // veiculo onde o fantoche esta sentado (neste jogo)
int       s_fantochePapel = 0;
uint32_t  s_meuVeicId = 0; int s_meuPapel = 0;
bool      s_eraCaido = false;
float     s_sinalAng = 1.0f;    // console "veic sinal": inverte a correcao de rotacao (diagnostico)
float     s_kp = 5.0f, s_kr = 5.0f;
std::atomic<bool> s_ligado{true};

// pedidos do console (render -> jogo)
std::mutex s_cmdMtx;
std::vector<std::string> s_cmds;
float s_empurrarKmh = 0; DWORD s_empurrarAte = 0;

veiculo::Foto s_foto; std::mutex s_fotoMtx;

bool SouHost() { return net::GetMode() == net::Mode::Host; }
bool Conectado() { return net::Remote().connected; }

void Evento(uint8_t kind, uint8_t arg, uint32_t id, uint32_t epoca)
{
    PktVeicEvt e{};
    e.type = PKT_VEIC_EVT; e.kind = kind; e.arg = arg; e.id = id; e.epoca = epoca;
    std::lock_guard<std::mutex> lk(s_mtx);
    s_saidaEvt.emplace_back(reinterpret_cast<uint8_t*>(&e), reinterpret_cast<uint8_t*>(&e) + sizeof(e));
}

Veic* PorObj(uintptr_t obj)
{
    for (auto& kv : s_veics) if (kv.second.obj == obj) return &kv.second;
    return nullptr;
}

void TravarLod(Veic& v)
{
    if (v.travouLod || !v.obj) return;
    uintptr_t pmi = Pmi(v.obj);
    if (!pmi) return;
    __try { Fn<Lock_t>(rva::LockHighLod)(reinterpret_cast<void*>(pmi), 0, 0.0f); v.travouLod = true; }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void EsquecerVeiculo(uintptr_t veh);   // a moto da descida/queda da garupa vai sumir: para de ler ela
void Destruir(Veic& v)
{
    if (v.obj) EsquecerVeiculo(v.obj);
    if (v.obj && s_fantocheVeic == v.obj) {
        uintptr_t f = fantoche::util::ObjFantoche();
        if (f) SairSemAnim(f);
        s_fantocheVeic = 0; s_fantochePapel = 0;
    }
    if (v.replica && v.obj) fantoche::util::Destruir(v.obj);
    if (v.ps && !v.obj) fantoche::util::Soltar(v.ps);
    v.obj = 0;
}

uintptr_t CriarObjeto(uint32_t id, void* ps, const float* m)
{
    char nome[40];
    snprintf(nome, sizeof(nome), "sdcoop-veic-%08x", id);
    uint32_t sym = fantoche::util::Hash32(nome);
    alignas(16) float mm[16];
    memcpy(mm, m, sizeof(mm));
    void* o = nullptr;
    __try { o = Fn<Spawn_t>(rva::SpawnObject)(&sym, ps, mm, 0 /*Mission*/, 0, nullptr); }
    __except (EXCEPTION_EXECUTE_HANDLER) { o = nullptr; }
    return reinterpret_cast<uintptr_t>(o);
}

// Um veiculo local do mesmo arquetipo parado ali mesmo (ex.: a moto da garagem nos dois jogos): usa ele.
uintptr_t Adotar(uint32_t arq, const float* p, const std::vector<uintptr_t>& vivos)
{
    for (uintptr_t o : vivos) {
        if (PorObj(o)) continue;
        alignas(16) float m[16];
        if (Arquetipo(o) == arq && LerXf(o, m) && Dist(m + 12, p) < 4.0f) return o;
    }
    return 0;
}

// ------------------------------------------------------------ dono: monta o estado
void MontarEstado(Veic& v, int papelLocal)
{
    alignas(16) float m[16];
    float vel[3] = {}, ang[3] = {};
    uintptr_t rb = RigidBody(v.obj);
    if (!LerXf(v.obj, m)) return;
    if (rb) LerVel(rb, vel, ang);
    PktVeic k{};
    k.type = PKT_VEIC; k.seq = ++s_seq; k.timeMs = GetTickCount();
    k.id = v.id; k.arq = v.arq; k.epoca = v.epoca;
    k.flags = papelLocal == kMotorista ? VF_MOTORISTA : papelLocal == kPassageiro ? VF_PASSAGEIRO : 0;
    Q q = DeMatriz(m);
    memcpy(k.pos, m + 12, 12);
    k.q[0] = q.x; k.q[1] = q.y; k.q[2] = q.z; k.q[3] = q.w;
    memcpy(k.vel, vel, 12); memcpy(k.ang, ang, 12);
    uintptr_t pmi = Pmi(v.obj);
    float in[4] = {}; uint32_t fl = 0;
    if (pmi) { RdBuf(pmi + off::Pmi_Input, in, sizeof(in)); Rd(pmi + off::Pmi_Input + 0x10, fl); }
    auto c = [](float f) { f = f > 1 ? 1 : (f < -1 ? -1 : f); return static_cast<int8_t>(lrintf(f * 127)); };
    k.direcao = c(in[0]); k.acel = c(in[2]);
    if (fl & 1) k.flags |= VF_RE;
    if (fl & 4) k.flags |= VF_FREIO_MAO;
    if (teste::Quebrado(teste::Q_VEIC)) return;
    std::lock_guard<std::mutex> lk(s_mtx);
    s_saidaEst.emplace_back(reinterpret_cast<uint8_t*>(&k), reinterpret_cast<uint8_t*>(&k) + sizeof(k));
    s_enviados++;
}

// ------------------------------------------------------------ seguidor: guia o veiculo para o estado do dono
DWORD s_ultGuiar = 0;
bool PararReplicaQueda(uintptr_t veh);   // queda da garupa (abaixo)

void Guiar(Veic& v, float dt)
{
    if (!v.temAmostra || !v.obj) return;
    uintptr_t rb = RigidBody(v.obj);
    if (!rb) return;
    if (PararReplicaQueda(v.obj)) {   // parada enquanto o jogo solta a garupa (andando, o jogo nao deixa o passageiro sair)
        const float zero[4] = {};
        __try { Fn<RbSet_t>(rva::RB_SetVel)(reinterpret_cast<void*>(rb), zero); Fn<RbSet_t>(rva::RB_SetAng)(reinterpret_cast<void*>(rb), zero); }
        __except (EXCEPTION_EXECUTE_HANDLER) {}
        return;
    }
    TravarLod(v);
    const Amostra& a = v.a;
    float idade = (GetTickCount() - a.rx) / 1000.0f + net::Remote().pingMs / 2000.0f;
    if (idade > 0.35f) idade = 0.35f;
    float pt[3] = { a.p[0] + a.v[0] * idade, a.p[1] + a.v[1] * idade, a.p[2] + a.v[2] * idade };
    Q qt = Integrar(a.q, a.w, idade);
    memcpy(v.alvo, pt, 12);

    alignas(16) float m[16];
    if (!LerXf(v.obj, m)) return;
    Q qc = DeMatriz(m);
    float err[3] = { pt[0] - m[12], pt[1] - m[13], pt[2] - m[14] };
    float ea[3];
    float ang = Erro(qt, qc, ea);
    v.erro = Len(err); v.erroAng = ang;

    if (v.erro > 5.0f || ang > 1.0f) {
        alignas(16) float mt[16];
        ParaMatriz(qt, pt, mt);
        __try {
            Fn<RbSet_t>(rva::RB_SetXf)(reinterpret_cast<void*>(rb), mt);
            Fn<RbSet_t>(rva::RB_SetVel)(reinterpret_cast<void*>(rb), a.v);
            Fn<RbSet_t>(rva::RB_SetAng)(reinterpret_cast<void*>(rb), a.w);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
        ++s_teleportes;
    } else {
        float vc[4] = {}, wc[4] = {};
        float lim = 8.0f, limA = 3.0f;
        for (int i = 0; i < 3; ++i) {
            float c = err[i] * s_kp; c = c > lim ? lim : (c < -lim ? -lim : c);
            vc[i] = a.v[i] + c;
            float r = ea[i] * s_kr * s_sinalAng; r = r > limA ? limA : (r < -limA ? -limA : r);
            wc[i] = a.w[i] + r;
        }
        __try {
            Fn<RbSet_t>(rva::RB_SetVel)(reinterpret_cast<void*>(rb), vc);
            Fn<RbSet_t>(rva::RB_SetAng)(reinterpret_cast<void*>(rb), wc);
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    (void)dt;
    // Input do dono: rodas viram, motor e luz de freio iguais.
    uintptr_t pmi = Pmi(v.obj);
    if (pmi) {
        float dir = a.dir / 127.0f, acel = a.acel / 127.0f;
        uint32_t fl = 0;
        Rd(pmi + off::Pmi_Input + 0x10, fl);
        fl &= ~5u;
        if (a.flags & VF_RE) fl |= 1;
        if (a.flags & VF_FREIO_MAO) fl |= 4;
        Wr(pmi + off::Pmi_Input, dir);
        Wr(pmi + off::Pmi_Input + 8, acel);
        Wr(pmi + off::Pmi_Input + 12, acel);
        Wr(pmi + off::Pmi_Input + 0x10, fl);
    }
}

// O carro que o amigo esta dirigindo neste jogo nao pode ser "roubado" pelo jogador local: as condicoes
// da arvore de acoes que negam o roubo e a porta do motorista dizem "nega" quando o alvo e esse carro
// (sem isso o botao de entrar puxava o boneco para fora). O alvo e lido como o proprio jogo faz:
// TargetingSystemBaseComponent (+88 alvos de 56 bytes, +96 tabela de indices), slot em cond+24.
std::atomic<uintptr_t> s_carroDoAmigo{0};
using Cond_t = char(__fastcall*)(void*, void*);
Cond_t oNegaRoubo = nullptr, oNegaPorta = nullptr, oNegaAliadoMot = nullptr, oNegaAliadoPas = nullptr;
uintptr_t AlvoDaCondicao(void* cond, void* ctx, uintptr_t* persOut)
{
    uintptr_t pers = 0, ts = 0, tab = 0, arr = 0, alvo = 0;
    uint8_t slot = 0, idx = 0;
    if (!Rd(reinterpret_cast<uintptr_t>(ctx) + 16, pers) || !pers) return 0;
    *persOut = pers;
    ts = Comp(pers, comp::Targeting);
    if (!ts || !Rd(reinterpret_cast<uintptr_t>(cond) + 24, slot) || !Rd(ts + 96, tab) || !tab || !Rd(tab + 8 + slot, idx) || !Rd(ts + 88, arr) || !arr) return 0;
    Rd(arr + 56ull * idx + 40, alvo);
    return alvo;
}
bool NegarParaJogador(void* cond, void* ctx)
{
    uintptr_t carro = s_carroDoAmigo.load(), pers = 0;
    if (!carro || !s_ligado || teste::Quebrado(teste::Q_VEIC_ALIADO)) return false;
    uintptr_t alvo = AlvoDaCondicao(cond, ctx, &pers);
    bool nega = alvo == carro && pers == reinterpret_cast<uintptr_t>(game::LocalPlayer());
    if (nega) {
        static DWORD ultLog = 0;
        if (GetTickCount() - ultLog > 10000) { ultLog = GetTickCount(); Log("[veic] o jogo negou roubar o veiculo do amigo (para carona: tecla F)."); }
    }
    return nega;
}
char __fastcall hkNegaRoubo(void* c, void* ctx) { char r = oNegaRoubo(c, ctx); return r ? r : (NegarParaJogador(c, ctx) ? 1 : 0); }
char __fastcall hkNegaPorta(void* c, void* ctx) { char r = oNegaPorta(c, ctx); return r ? r : (NegarParaJogador(c, ctx) ? 1 : 0); }
// Ramo ALLYVEHICLE da arvore do jogador (Vehicle.txt, GetIN/PLAYER): o fantoche tem a faccao do jogador, entao
// o carro do amigo conta como "carro de aliado". Pelo lado do passageiro o jogo faz a entrada animada de
// passageiro, A MENOS que o veiculo negue passageiro aliado (o taxi nega): ai ele escorrega para o volante e
// tira o motorista (SLIDEINTODRIVER). No carro do amigo: passageiro aliado sempre pode, motorista aliado nunca.
bool CarroDoAmigoParaJogador(void* cond, void* ctx)
{
    uintptr_t carro = s_carroDoAmigo.load(), pers = 0;
    if (!carro || !s_ligado || teste::Quebrado(teste::Q_VEIC_ALIADO)) return false;
    return AlvoDaCondicao(cond, ctx, &pers) == carro && pers == reinterpret_cast<uintptr_t>(game::LocalPlayer());
}
// IsFactionStanding(ALLIED, VEHICLE_DRIVER/PASSENGER) abre o ramo ALLYVEHICLE da tecla de entrar. No carro do amigo
// esse ramo briga com o fantoche no banco (o jogo manda o motorista sair). Para o jogador local, com o fantoche
// sentado, a condicao responde "nao": a tecla do jogo cai em HIJACKFAIL (nada acontece) e a carona e pela tecla F.
Cond_t oFaccao = nullptr;
uintptr_t AlvoSlot(uintptr_t pers, uint8_t slot)
{
    uintptr_t ts = Comp(pers, comp::Targeting), tab = 0, arr = 0, alvo = 0;
    uint8_t idx = 0;
    if (!ts || !Rd(ts + 96, tab) || !tab || !Rd(tab + 8 + slot, idx) || !Rd(ts + 88, arr) || !arr) return 0;
    Rd(arr + 56ull * idx + 40, alvo);
    return alvo;
}
char __fastcall hkFaccao(void* c, void* ctx)
{
    uintptr_t fv = s_fantocheVeic, pers = 0;
    if (fv && s_ligado && !teste::Quebrado(teste::Q_VEIC_ALIADO) && Rd(reinterpret_cast<uintptr_t>(ctx) + 16, pers) && pers == reinterpret_cast<uintptr_t>(game::LocalPlayer())) {
        uint8_t slot = 0;
        if (Rd(reinterpret_cast<uintptr_t>(c) + 25, slot)) {
            uintptr_t alvo = AlvoSlot(pers, slot);
            if (alvo && (alvo == fv || alvo == fantoche::util::ObjFantoche())) return 0;
        }
    }
    return oFaccao(c, ctx);
}
char __fastcall hkNegaAliadoPas(void* c, void* ctx) { return CarroDoAmigoParaJogador(c, ctx) ? 0 : oNegaAliadoPas(c, ctx); }
char __fastcall hkNegaAliadoMot(void* c, void* ctx) { return CarroDoAmigoParaJogador(c, ctx) ? 1 : oNegaAliadoMot(c, ctx); }

// Hook: antes do update de todos os veiculos (depois do passo da fisica).
Movers_t oMovers = nullptr;
void __fastcall hkMovers(void* a1)
{
    if (s_ligado && Conectado()) {
        DWORD agora = GetTickCount();
        float dt = s_ultGuiar ? (agora - s_ultGuiar) / 1000.0f : 0.033f;
        s_ultGuiar = agora;
        if (!teste::Quebrado(teste::Q_VEIC_FISICA))
            for (auto& kv : s_veics) if (!kv.second.souDono) Guiar(kv.second, dt);
        // Teste: "empurrar" o veiculo do jogador local (como se acelerasse).
        if (s_empurrarAte && static_cast<int>(agora - s_empurrarAte) < 0) {
            int papel = 0;
            uintptr_t veh = VeiculoDe(reinterpret_cast<uintptr_t>(game::LocalPlayer()), &papel);
            uintptr_t rb = veh ? RigidBody(veh) : 0;
            alignas(16) float m[16];
            if (rb && LerXf(veh, m)) {
                float v[3] = { m[4] * s_empurrarKmh / 3.6f, m[5] * s_empurrarKmh / 3.6f, m[6] * s_empurrarKmh / 3.6f };
                float vel[3], w[3];
                if (LerVel(rb, vel, w)) v[2] = vel[2];
                __try { Fn<RbSet_t>(rva::RB_SetVel)(reinterpret_cast<void*>(rb), v); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            }
        } else s_empurrarAte = 0;
    } else s_ultGuiar = 0;
    oMovers(a1);
}

// ------------------------------------------------------------ fantoche no banco
bool SegurarFantoche(uintptr_t veh);   // queda da garupa em andamento (abaixo)

void AtualizarFantoche()
{
    uintptr_t f = fantoche::util::ObjFantoche();
    uintptr_t querVeic = 0; int querPapel = 0;
    for (auto& kv : s_veics) if (kv.second.papelAmigo && kv.second.obj) { querVeic = kv.second.obj; querPapel = kv.second.papelAmigo; break; }
    if (!f) { s_fantocheVeic = 0; s_fantochePapel = 0; return; }
    int papelReal = 0;
    uintptr_t real = VeiculoDe(f, &papelReal);
    if (real == querVeic && (querVeic == 0 || papelReal == querPapel)) { s_fantocheVeic = real; s_fantochePapel = papelReal; return; }
    static DWORD ultTent = 0;
    DWORD agora = GetTickCount();
    if (agora - ultTent < 500) return;
    ultTent = agora;
    if (real) {
        // O piloto caiu da moto com a garupa: o fantoche fica no banco ate o jogo soltar a garupa. Saindo antes, o
        // jogo nao soltava mais a garupa (ficava presa, e a saida forcada desligava o ragdoll).
        if (SegurarFantoche(real)) return;
        SairSemAnim(f);
        Log("[veic] fantoche saiu do veiculo.");
        s_fantocheVeic = 0; s_fantochePapel = 0;
        return;
    }
    if (querVeic) {
        static int falhas = 0;
        static DWORD ultRefazer = 0;
        if (!Sentar(f, querVeic, querPapel)) {
            ++falhas;
            if (falhas <= 3) Log("[veic] ERRO ao sentar o fantoche.");
            // Depois de "missao falhou" o jogo passa a recusar o fantoche (excecao no PlaceCharacterInVehicle em
            // qualquer veiculo; visto em teste). 3 s seguidos assim: cria o fantoche de novo (no maximo a cada 30 s).
            if (falhas >= 6 && agora - ultRefazer > 30000) {
                ultRefazer = agora; falhas = 0;
                Log("[veic] o jogo recusa sentar o fantoche ha 3 s: criando o fantoche de novo.");
                fantoche::Refazer();
            }
            return;
        }
        falhas = 0;
        int p2 = 0;
        uintptr_t r2 = VeiculoDe(f, &p2);
        Log("[veic] fantoche sentado como %s (%s).", querPapel == kMotorista ? "motorista" : "passageiro", r2 == querVeic ? "ok" : "ainda nao");
        if (r2 == querVeic) { s_fantocheVeic = r2; s_fantochePapel = p2; }
    }
}

// ------------------------------------------------------------ carona (tecla F)
// Perto do veiculo do amigo (ele dirigindo), F entra de passageiro. Carro: toca a entrada de passageiro do proprio
// jogo (a mesma dos NPCs, GetIn\NPC\BySeat\Passenger1\DEFAULT: anima, prende no banco e vai para Ride) com o
// veiculo como alvo, como o PlaceCharacterInVehicle faz. Moto/scooter: o jogo nao tem animacao de garupa para o
// jogador; usa o GetPassengerOnNoAnim das missoes (PlaceCharacterInVehicle). Se a animacao nao sentar em 5 s,
// senta sem animacao. Sair: a tecla do jogo (E) faz a saida de passageiro normal.
struct Caminho { int32_t n = 0; int32_t pad = 0; int64_t off = 0; };
Caminho s_camPassageiro;
bool s_camFeito = false;
const char kCamPassageiro[] = "\\Global\\Vehicle\\Interactions\\Action\\GetIn\\NPC\\BySeat\\Passenger1\\DEFAULT";
void* AcharNoPassageiro()
{
    void* no = nullptr;
    __try {
        if (!s_camFeito) { Fn<void(__fastcall*)(void*, const char*)>(rva::CaminhoTexto)(&s_camPassageiro, kCamPassageiro); s_camFeito = true; }
        no = Fn<void*(__fastcall*)(void*, int)>(rva::AcharNo)(&s_camPassageiro, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { no = nullptr; }
    return no;
}
// No de acao por caminho de texto (cache por caminho; o caminho precisa ficar vivo para o jogo).
void* AcharNoSeguro(Caminho* c, const char* texto, bool montar)
{
    void* no = nullptr;
    __try {
        if (montar) Fn<void(__fastcall*)(void*, const char*)>(rva::CaminhoTexto)(c, texto);
        no = Fn<void*(__fastcall*)(void*, int)>(rva::AcharNo)(c, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { no = nullptr; }
    return no;
}
void* AcharNoTexto(const char* texto)
{
    static std::unordered_map<const char*, Caminho*> cache;
    Caminho*& c = cache[texto];
    bool montar = !c;
    if (!c) c = new Caminho();
    return AcharNoSeguro(c, texto, montar);
}

// Garupa da moto: o jogo nao tem animacao de subir na garupa (so as de ficar, pular, reagir e descer como
// passageiro: MOT_*_Passenger). Reaproveita a subida do motorista (MOT_Mount_LFT/RIT, no LEFTHANDSIDE/RIGHTHANDSIDE
// do GETON da moto) trocando, so enquanto ela toca, o osso de destino do TargetAttachTrack: banco do motorista
// (0xBB1C653D) -> banco da garupa (0xB65F43E4, o mesmo do GetPassengerOnNoAnim). A animacao, feita relativa ao
// banco, termina na garupa. Layout (sdactiontree.py): no +0x40 rel64 TrackGroup; TrackGroup +0x10 BinPtrArray
// {u32 n, +8 rel64 -> rel64[]}; ITrack +0x10 classe; TargetAttachTrack +0x48 osso de destino.
const char kCamGarupaEsq[] = "\\Global\\Bike\\Interactions\\VEHICLE\\GETON\\EnterVehicle\\DEFAULT\\Anims\\NORMAL\\LEFTSIDE\\LEFTHANDSIDE";
const char kCamGarupaDir[] = "\\Global\\Bike\\Interactions\\VEHICLE\\GETON\\EnterVehicle\\DEFAULT\\Anims\\NORMAL\\RIGHTSIDE\\RIGHTHANDSIDE";
constexpr uint32_t kClasseAnexo = 0xD1F313D1, kOssoMotorista = 0xBB1C653D, kOssoGarupa = 0xB65F43E4;
constexpr uint32_t kClasseSoltar = 0x6C3CE6F1;   // TargetDetachTrack (qStringHash32 do nome); osso de destino em +0x4C
uintptr_t Rel64(uintptr_t o) { int64_t v = 0; return (o && Rd(o, v) && v) ? o + v : 0; }
// Troca o osso de destino das trilhas da classe (TargetAttachTrack +0x48, TargetDetachTrack +0x4C) do no; guarda os
// enderecos em fora (para desfazer). Devolve quantos.
int TrocarOssoAnexo(void* no, uint32_t de, uint32_t para, std::vector<uintptr_t>* fora, uint32_t classe = kClasseAnexo, uint32_t campo = 0x48)
{
    int feitos = 0;
    __try {
        uintptr_t tg = Rel64(reinterpret_cast<uintptr_t>(no) + 0x40);
        uint32_t n = 0;
        if (!tg || !Rd(tg + 0x10, n)) return 0;
        n &= 0x7FFFFFFF;
        uintptr_t base = Rel64(tg + 0x18);
        for (uint32_t i = 0; base && i < n && i < 64; ++i) {
            uintptr_t t = Rel64(base + 8ull * i);
            uint32_t cls = 0, osso = 0;
            if (t && Rd(t + 0x10, cls) && cls == classe && Rd(t + campo, osso) && osso == de) {
                *reinterpret_cast<uint32_t*>(t + campo) = para;
                if (fora) fora->push_back(t + campo);
                ++feitos;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return feitos;
}

bool MirarVeiculo(uintptr_t pers, uintptr_t veh)
{
    uintptr_t ts = Comp(pers, comp::Targeting);
    if (!ts) return false;
    __try {
        Fn<void(__fastcall*)(void*, uint32_t, void*)>(rva::SetTarget)(reinterpret_cast<void*>(ts), 28, reinterpret_cast<void*>(veh));
        Fn<void(__fastcall*)(void*, uint32_t, void*)>(rva::SetTarget)(reinterpret_cast<void*>(ts), 40, reinterpret_cast<void*>(veh));
        Fn<void(__fastcall*)(void*, uint32_t, bool, bool)>(rva::SetTargetLock)(reinterpret_cast<void*>(ts), 28, true, false);
        Fn<void(__fastcall*)(void*, uint32_t, bool, bool)>(rva::SetTargetLock)(reinterpret_cast<void*>(ts), 40, true, false);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}
bool TocarNoEm(uintptr_t pers, void* no)
{
    uintptr_t atc = Comp(pers, 7);   // ActionTreeComponent; +192 = ActionContext (Sk Actor._animate)
    if (!atc || !no) return false;
    __try { Fn<void(__fastcall*)(void*, void*, char, float)>(rva::TocarNo)(reinterpret_cast<void*>(atc + 192), no, 0, 0.0f); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}

std::atomic<bool> s_caronaDisp{false};
std::atomic<int> s_motosFeitas{0}, s_motosBoas{0};   // "veic motos" (testes)
std::atomic<bool> s_motosCriando{false};
std::atomic<int>  s_pedidoCarona{0};
struct Carona { uintptr_t veh = 0; DWORD desde = 0, preso = 0; bool animada = false; bool subindo = false; bool carregando = false; };
constexpr DWORD kGarupaMs = 1200;          // limite da subida (senta de qualquer jeito)
constexpr DWORD kGarupaMinMs = 300;        // antes disso o anexo ainda esta puxando o boneco
constexpr float kGarupaAltura = 0.85f;     // boneco no banco: ~0,9 m acima da origem da moto
std::vector<uintptr_t> s_ossosTrocados;   // TargetAttach/DetachTrack com o osso trocado para a garupa (desfazer depois)
std::vector<uintptr_t> s_papeisTrocados;  // VehicleInteractTrack com o papel trocado de motorista (4) para passageiro (5)
constexpr uint32_t kClasseInteracao = 0x988692C3;   // VehicleInteractTrack; +0x38 papel (byte), 4 = motorista
std::vector<std::pair<uintptr_t, uint8_t>> s_bytesTrocados;   // bytes de trilhas mudados (endereco, valor original)
void DesfazerOssos()
{
    for (auto& pb : s_bytesTrocados) { __try { *reinterpret_cast<uint8_t*>(pb.first) = pb.second; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    s_bytesTrocados.clear();
    for (uintptr_t a : s_ossosTrocados) { __try { *reinterpret_cast<uint32_t*>(a) = kOssoMotorista; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    s_ossosTrocados.clear();
    for (uintptr_t a : s_papeisTrocados) { __try { *reinterpret_cast<uint8_t*>(a) = kMotorista; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    s_papeisTrocados.clear();
}
// VehicleInteractTrack do no com o papel do motorista: passa para o de passageiro (a queda do motorista, tocada na
// garupa, tirava do banco o motorista da moto em vez de quem caiu).
int TrocarPapelInteracao(void* no)
{
    int feitos = 0;
    __try {
        uintptr_t tg = Rel64(reinterpret_cast<uintptr_t>(no) + 0x40);
        uint32_t n = 0;
        if (!tg || !Rd(tg + 0x10, n)) return 0;
        n &= 0x7FFFFFFF;
        uintptr_t base = Rel64(tg + 0x18);
        for (uint32_t i = 0; base && i < n && i < 64; ++i) {
            uintptr_t t = Rel64(base + 8ull * i);
            uint32_t cls = 0; uint8_t papel = 0;
            if (t && Rd(t + 0x10, cls) && cls == kClasseInteracao && Rd(t + 0x38, papel) && papel == kMotorista) {
                *reinterpret_cast<uint8_t*>(t + 0x38) = kPassageiro;
                s_papeisTrocados.push_back(t + 0x38);
                ++feitos;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return feitos;
}
// Bancos de animacao da subida. O jogo so carrega MOT_Mount_* quando o jogador pede para entrar: a condicao
// AnimationBankRequest de GLOBAL/GlobalActions/Queries/VehicleGetInAnimsLoaded/.../BIKE. Sem eles, tocar o no da
// subida so prende o boneco no banco (em pe, teste "veic subir"). Pedimos os mesmos bancos chamando a condicao do
// jogo com uma condicao montada aqui. AnimationBankRequestCondition vf10 (0x3121E0) le:
//   +24 banco (qSymbolUC), +28 pedir, +29/+30 prioridade jogador/NPC, +32 ActionPath de quem pede, +48 no.
// Ela devolve true com o banco carregado. O pedido (0x297260) vive enquanto for renovado todo quadro.
constexpr uintptr_t kRvaCondBanco = 0x3121E0;
struct CondBanco { uint8_t cab[24]; uint32_t banco; uint8_t pedir, prioJog, prioNpc, pad; Caminho caminho; void* no; uint8_t folga[64]; };
static_assert(offsetof(CondBanco, banco) == 24 && offsetof(CondBanco, pedir) == 28 && offsetof(CondBanco, caminho) == 32 &&
              offsetof(CondBanco, no) == 48, "layout da condicao de banco");
uint32_t SimboloUC(const char* s)
{
    char b[64]; size_t i = 0;
    for (; s[i] && i < 63; ++i) b[i] = static_cast<char>(toupper(static_cast<unsigned char>(s[i])));
    b[i] = 0;
    return fantoche::util::Hash32(b);
}
// A condicao (vf10) acha o ActionTreeResourcesComponent pelo SimObject do contexto e chama o pedido:
// RequestAnimationBank (0x297260)(comp, ActionPath*, no, pedir, qSymbolUC* banco, prioridade) -> true = carregado.
// Personagem (flag 0x4000 em +76): o componente fica direto na tabela, +480 (indice 30); senao pelo tipo 0x204BAA4.
constexpr uintptr_t kRvaPedirBanco = 0x297260, kRvaTipoRecursosAT = 0x204BAA4, kRvaGetComp = 0x190A60, kRvaGetCompHK = 0x52BE30;
uintptr_t RecursosAT(uintptr_t pers)
{
    uint16_t fl = 0;
    if (!pers || !Rd(pers + 76, fl)) return 0;
    if (fl & 0x4000) return Comp(pers, 30);
    uint32_t ty = 0;
    if (!Rd(game::Base() + kRvaTipoRecursosAT, ty)) return 0;
    using GC = void*(__fastcall*)(void*, uint32_t);
    __try { return reinterpret_cast<uintptr_t>(Fn<GC>((fl & 0x3000) ? kRvaGetCompHK : kRvaGetComp)(reinterpret_cast<void*>(pers), ty)); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// 1 = carregado, 0 = ainda nao, -1 = excecao
int CondBancoSeguro(CondBanco* c, uintptr_t rec)
{
    using PB = char(__fastcall*)(void*, void*, void*, char, void*, unsigned);
    __try { return Fn<PB>(kRvaPedirBanco)(reinterpret_cast<void*>(rec), &c->caminho, c->no, 1, &c->banco, c->prioJog) != 0 ? 1 : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
CondBanco s_condBanco[3];
bool s_condBancoFeito = false;
const char* const kBancosMoto[3] = { "Motorbike_Into", "Vehicle_Into", "Motorbike_Drive" };
// Pede (ou renova) os bancos da subida da moto. true = todos carregados.
bool PedirBancosMoto(uintptr_t pers)
{
    if (!s_condBancoFeito) {
        s_condBancoFeito = true;
        for (int i = 0; i < 3; ++i) {
            CondBanco& c = s_condBanco[i];
            memset(&c, 0, sizeof(c));
            c.banco = SimboloUC(kBancosMoto[i]); c.pedir = 1; c.prioJog = 10; c.prioNpc = 7;
            c.no = AcharNoSeguro(&c.caminho, kCamGarupaEsq, true);
        }
    }
    uintptr_t rec = RecursosAT(pers);
    if (!rec) return false;
    bool todos = true;
    int r[3] = {};
    for (int i = 0; i < 3; ++i) { r[i] = CondBancoSeguro(&s_condBanco[i], rec); if (r[i] != 1) todos = false; }
    static DWORD ultLog = 0;   // diagnostico a cada 1 s enquanto pede
    if (!todos && GetTickCount() - ultLog > 1000) {
        ultLog = GetTickCount();
        Log("[veic] bancos: %s=%d %s=%d %s=%d (recursos %p, caminho n=%d, no %p).", kBancosMoto[0], r[0], kBancosMoto[1], r[1],
            kBancosMoto[2], r[2], (void*)rec, s_condBanco[0].caminho.n & 0x7FFFFFFF, s_condBanco[0].no);
    }
    return todos;
}

// ------------------------------------------------------------ descer da garupa
// A descida da moto do jogo tem o ramo da garupa (Bike: GETOFF\Dismount\OnGround\NOTMOVING\<0xA2FDCA2A>\Main\Dismount\
// RIGHTHANDSIDE\detach\passenger: so um TargetDetachTrack no banco de tras, 0xB65F43E4). O no 0xA2FDCA2A nao tem nome
// conhecido: monta o caminho com um nome qualquer e troca o id desse passo pelo hash.
uintptr_t s_garupaDe = 0;   // moto em que o jogador local esta (ou estava) de garupa
bool QuedaAtiva();
// Caminho com um passo de nome desconhecido: monta o texto com "X" nesse passo e troca o id pelo hash.
void* AcharNoHash(Caminho* c, const char* texto, int nEsperado, int idx, uint32_t hash)
{
    void* no = nullptr;
    __try {
        Fn<void(__fastcall*)(void*, const char*)>(rva::CaminhoTexto)(c, texto);
        int n = c->n & 0x7FFFFFFF;
        uintptr_t ids = Rel64(reinterpret_cast<uintptr_t>(&c->off));
        if (n != nEsperado || !ids) { Log("[veic] descer: caminho inesperado (n=%d, ids %p).", n, (void*)ids); return nullptr; }
        reinterpret_cast<uint32_t*>(ids)[idx] = hash;
        no = Fn<void*(__fastcall*)(void*, int)>(rva::AcharNo)(c, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { no = nullptr; }
    return no;
}
constexpr uint32_t kHashNotMoving = 0xA2FDCA2A;
const char kCamSoltar[] = "\\Global\\Bike\\Interactions\\VEHICLE\\GETOFF\\Dismount\\OnGround\\NOTMOVING\\X\\Main\\Dismount\\RIGHTHANDSIDE\\detach\\passenger";
const char* const kCamDescer[2] = {
    "\\Global\\Bike\\Interactions\\VEHICLE\\GETOFF\\Dismount\\OnGround\\NOTMOVING\\X\\Main\\Dismount\\RIGHTHANDSIDE",
    "\\Global\\Bike\\Interactions\\VEHICLE\\GETOFF\\Dismount\\OnGround\\NOTMOVING\\X\\Main\\Dismount\\LEFTHANDSIDE" };
void* AcharNoSoltar()
{
    static Caminho c; static bool feito = false; static void* no = nullptr;
    if (!feito) { feito = true; no = AcharNoHash(&c, kCamSoltar, 14, 8, kHashNotMoving); Log("[veic] descer: no do banco de tras %s.", no ? "achado" : "NAO achado"); }
    return no;
}
void* AcharNoDescer(int lado)
{
    static Caminho c[2]; static bool feito[2] = {}; static void* no[2] = {};
    if (!feito[lado]) { feito[lado] = true; no[lado] = AcharNoHash(&c[lado], kCamDescer[lado], 12, 8, kHashNotMoving);
        Log("[veic] descer: descida da garupa (%s) %s.", lado ? "esquerda" : "direita", no[lado] ? "achada" : "NAO achada"); }
    return no[lado];
}
// Depois de sair: solta o banco de tras (reserva, se a saida nao foi pela descida da garupa).
void SoltarGarupa(uintptr_t eu, uintptr_t moto)
{
    void* no = AcharNoSoltar();
    bool ok = no && MirarVeiculo(eu, moto) && TocarNoEm(eu, no);
    Log("[veic] descer: sai da garupa; soltei do banco de tras (%s).", ok ? "ok" : "ERRO");
}
// Descida da garupa do jogo (MOT_Dismount_*_Passenger; ramo detach\passenger no banco de tras; TargetRelease no fim).
// O VehicleInteractTrack dela e do papel do motorista (4): trocado para passageiro (5) enquanto toca, como na queda.
struct Descer { uintptr_t moto = 0; DWORD desde = 0; bool feito = false, desfeito = false; DWORD ultDiag = 0; float m0[3] = {}, j0[3] = {}; };
Descer s_descer;
std::atomic<int> s_pedidoDescer{0};
bool DescerGarupa(uintptr_t eu, uintptr_t moto)
{
    if (teste::Quebrado(teste::Q_VEIC_DESCER)) return false;
    // lado: o do jogador em relacao a moto (direita/esquerda da frente)
    alignas(16) float me[16], mv[16];
    int lado = 0;
    if (LerXf(eu, me) && LerXf(moto, mv)) {
        float d[2] = { me[12] - mv[12], me[13] - mv[13] };
        lado = (d[0] * mv[0] + d[1] * mv[1]) < 0 ? 1 : 0;   // linha 0 = lado direito da moto
    }
    void* no = AcharNoDescer(lado);
    if (!no) no = AcharNoDescer(lado ^ 1);
    if (!no) return false;
    DesfazerOssos();
    int papeis = TrocarPapelInteracao(no);
    bool ok = MirarVeiculo(eu, moto) && TocarNoEm(eu, no);
    if (!ok) { DesfazerOssos(); return false; }
    s_descer = Descer{}; s_descer.moto = moto; s_descer.desde = GetTickCount();
    Log("[veic] descer: descendo da garupa pela descida do jogo (papel trocado: %d).", papeis);
    return true;
}
void AtualizarDescer(uintptr_t eu, uintptr_t real)
{
    if (s_pedidoDescer.exchange(0) && eu && real && s_garupaDe == real && !s_descer.moto) {
        if (!DescerGarupa(eu, real)) { SairAgora(eu); Log("[veic] descer: sem a descida da garupa; saida normal."); }
    }
    if (!s_descer.moto) return;
    DWORD t = GetTickCount() - s_descer.desde;
    if (!s_descer.feito && real != s_descer.moto) {
        s_descer.feito = true;
        Log("[veic] descer: fora da moto em %.2f s.", t / 1000.0f);
    }
    // Diagnostico curto: onde o jogador fica em relacao a moto (preso nela = segue a moto). 0, 2 e 4 s.
    if ((t - s_descer.ultDiag >= 2000 && t <= 4500) || !s_descer.ultDiag) {
        alignas(16) float me[16], mv[16];
        if (LerXf(eu, me) && LerXf(s_descer.moto, mv)) {
            if (!s_descer.ultDiag) { memcpy(s_descer.m0, mv + 12, 12); memcpy(s_descer.j0, me + 12, 12); }
            Log("[veic] descer: +%.1f s jogador a %.2f %.2f %.2f da moto; moto andou %.1f m, jogador %.1f m; %s, caido %d.", t / 1000.0f,
                me[12] - mv[12], me[13] - mv[13], me[14] - mv[14], Dist(mv + 12, s_descer.m0), Dist(me + 12, s_descer.j0),
                real ? "no veiculo" : "a pe", Caido(eu));
        }
        s_descer.ultDiag = t ? t : 1;
    }
    if (t > 2500 && !s_descer.desfeito) {
        s_descer.desfeito = true;
        DesfazerOssos();
        if (real == s_descer.moto) { SairAgora(eu); Log("[veic] descer: ainda na moto em 2,5 s; saida normal."); }
    }
    if (t > 8000) s_descer = Descer{};
}

// Sobe na garupa com a animacao do motorista presa ao banco de tras. false = nao deu (usa sem animacao).
bool SubirGarupa(uintptr_t eu, uintptr_t moto)
{
    if (teste::Quebrado(teste::Q_VEIC_GARUPA)) return false;
    alignas(16) float me[16], mm[16];
    if (!LerXf(eu, me) || !LerXf(moto, mm)) return false;
    float rel[3] = { me[12] - mm[12], me[13] - mm[13], me[14] - mm[14] };
    bool direita = rel[0] * mm[0] + rel[1] * mm[1] + rel[2] * mm[2] > 0;   // linha 0 da matriz = eixo lateral
    void* no = AcharNoTexto(direita ? kCamGarupaDir : kCamGarupaEsq);
    if (!no) { Log("[veic] garupa: o jogo nao achou a subida da moto (%s).", direita ? "direita" : "esquerda"); return false; }
    DesfazerOssos();
    int n = TrocarOssoAnexo(no, kOssoMotorista, kOssoGarupa, &s_ossosTrocados);
    if (n == 0) { Log("[veic] garupa: a subida da moto nao tem o anexo do banco esperado."); return false; }
    if (!MirarVeiculo(eu, moto) || !TocarNoEm(eu, no)) { DesfazerOssos(); return false; }
    Log("[veic] garupa: subindo pela %s com a animacao do motorista presa ao banco de tras.", direita ? "direita" : "esquerda");
    return true;
}
Carona s_carona;

// Teste "veic subir": toca a subida da moto do motorista no jogador local, na moto criada.
struct SubirTeste { bool ativo = false; bool garupa = false; bool def = false; DWORD desde = 0, tocou = 0; };
SubirTeste s_subirTeste;
void TocarSubidaTeste(uintptr_t eu, uintptr_t moto, bool garupa, bool def)
{
    alignas(16) float me[16], mm[16];
    if (!eu || !moto || !LerXf(eu, me) || !LerXf(moto, mm)) { Log("[veic] subir: sem moto criada."); return; }
    float rel[3] = { me[12] - mm[12], me[13] - mm[13], me[14] - mm[14] };
    bool direita = rel[0] * mm[0] + rel[1] * mm[1] + rel[2] * mm[2] > 0;
    void* esq = AcharNoTexto(kCamGarupaEsq); void* dir = AcharNoTexto(kCamGarupaDir);
    int trocados = 0;
    if (garupa) for (void* x : { esq, dir }) if (x) trocados += TrocarOssoAnexo(x, kOssoMotorista, kOssoGarupa, &s_ossosTrocados);
    void* no = def ? AcharNoTexto("\\Global\\Bike\\Interactions\\VEHICLE\\GETON\\EnterVehicle\\DEFAULT") : (direita ? dir : esq);
    bool ok = no && MirarVeiculo(eu, moto) && TocarNoEm(eu, no);
    Log("[veic] subir: %s pela %s, osso %s (%d trocados), %s.", ok ? "tocando" : "FALHOU", direita ? "direita" : "esquerda",
        trocados ? "da garupa" : "do motorista", trocados, def ? "no DEFAULT" : "so a folha");
}
void AtualizarSubirTeste(uintptr_t eu, uintptr_t moto)
{
    SubirTeste& t = s_subirTeste;
    if (!t.ativo) return;
    bool ok = PedirBancosMoto(eu);
    DWORD agora = GetTickCount();
    if (!t.tocou && (ok || agora - t.desde > 3000)) {
        Log("[veic] subir: animacoes %s (%.1f s).", ok ? "carregadas" : "NAO carregaram", (agora - t.desde) / 1000.0f);
        TocarSubidaTeste(eu, moto, t.garupa, t.def);
        t.tocou = agora;
    }
    if (t.tocou && agora - t.tocou > 4000) t.ativo = false;
}

void AtualizarCarona(uintptr_t eu, bool conectado, const std::unordered_set<uintptr_t>& vivosSet)
{
    uintptr_t carro = s_carroDoAmigo.load();
    int p = 0;
    uintptr_t real = eu ? VeiculoDe(eu, &p) : 0;
    // Garupa de moto/scooter: mantem os bancos da moto pedidos enquanto sentado. Sem eles a queda do piloto, tocada
    // na garupa, nao soltava do banco nem ligava o ragdoll (medido na CopBike, sentada sem animacao com os bancos fora).
    if (real && p == kPassageiro && !s_carona.carregando) {
        int tp = TipoVeiculo(real);
        if (tp == 1 || tp == 6) PedirBancosMoto(eu);
        if (tp == 1) s_garupaDe = real;
    }
    AtualizarDescer(eu, real);
    // Saiu da garupa da moto (E do jogo ou "veic sair"), sem ser a queda: a saida do jogo solta o banco do motorista,
    // nao o de tras, e a garupa ficava presa a moto (arrastada por ela, caindo do mapa). Solta o banco de tras.
    if (!real && s_garupaDe && eu) {
        uintptr_t moto = s_garupaDe;
        s_garupaDe = 0;
        if (vivosSet.count(moto) && !QuedaAtiva() && s_descer.moto != moto && !teste::Quebrado(teste::Q_VEIC_DESCER)) SoltarGarupa(eu, moto);
    }
    bool perto = false;
    if (conectado && eu && carro && !real && s_fantocheVeic == carro && vivosSet.count(carro)) {
        alignas(16) float me[16], mc[16];
        perto = LerXf(eu, me) && LerXf(carro, mc) && Dist(me + 12, mc + 12) < 6.0f;
    }
    s_caronaDisp = perto;
    if (s_pedidoCarona.exchange(0) && perto && !s_carona.veh) {
        int tipo = TipoVeiculo(carro);
        bool animada = false, subindo = false, carregando = false;
        if (tipo == 1 && !teste::Quebrado(teste::Q_VEIC_GARUPA)) carregando = true;   // pede as animacoes antes de subir
        if (tipo != 1 && tipo != 6) {
            void* no = AcharNoPassageiro();
            animada = no && MirarVeiculo(eu, carro) && TocarNoEm(eu, no);
            if (!no) Log("[veic] carona: o jogo nao achou o no da entrada de passageiro.");
        }
        if (!animada && !subindo && !carregando) Sentar(eu, carro, kPassageiro);
        s_carona.veh = carro; s_carona.desde = GetTickCount(); s_carona.animada = animada; s_carona.subindo = subindo;
        s_carona.carregando = carregando;
        Log("[veic] carona: entrando no veiculo do amigo (tipo %d) %s.", tipo,
            animada ? "com a animacao do jogo" : carregando ? "pela garupa (carregando a animacao)" : "sem animacao (garupa)");
    }
    if (s_carona.veh && s_carona.carregando) {
        DWORD t = GetTickCount() - s_carona.desde;
        bool ok = PedirBancosMoto(eu);
        if (ok || t > 3000) {
            s_carona.carregando = false;
            bool viva = vivosSet.count(s_carona.veh) != 0;
            s_carona.subindo = ok && viva && SubirGarupa(eu, s_carona.veh);
            if (ok) Log("[veic] garupa: animacoes da moto carregadas em %.1f s.", t / 1000.0f);
            else Log("[veic] garupa: as animacoes da moto nao carregaram em 3 s; sento sem animacao.");
            if (!s_carona.subindo && viva) Sentar(eu, s_carona.veh, kPassageiro);
            s_carona.desde = GetTickCount();
        }
        return;
    }
    if (s_carona.veh && s_carona.subindo) {
        PedirBancosMoto(eu);   // mantem as animacoes carregadas ate o fim da subida
        // A subida do motorista nao registra o banco: quando o boneco chega na altura do banco, senta na garupa
        // (GetPassengerOnNoAnim leva a pose de passageiro, MOT_Stand_Idle_Passenger e o resto do OnBike). Medido
        // (teste "veic subir g"): sobe do chao ao banco em ~0,6 s; depois disso, sem a sequencia do DEFAULT, o
        // boneco ficava em pe no banco ate o tempo acabar.
        DWORD t = GetTickCount() - s_carona.desde;
        alignas(16) float me[16], mv[16];
        float dz = (LerXf(eu, me) && LerXf(s_carona.veh, mv)) ? me[14] - mv[14] : 0.0f;
        if (t > kGarupaMs || (t > kGarupaMinMs && dz >= kGarupaAltura)) {
            DesfazerOssos();
            s_carona.subindo = false;
            if (vivosSet.count(s_carona.veh)) Sentar(eu, s_carona.veh, kPassageiro);
            Log("[veic] garupa: chegou no banco (%.2f m acima da moto) em %.2f s; sentando.", dz, t / 1000.0f);
            s_carona.desde = GetTickCount();
        }
        return;
    }
    if (s_carona.veh) {
        bool sentado = real == s_carona.veh && !EntrandoOuSaindo(eu);
        if (sentado) {
            Log("[veic] carona: sentado como passageiro (%.1f s).", (GetTickCount() - s_carona.desde) / 1000.0f);
            s_carona = Carona{};
        } else if (real == s_carona.veh) {
            // ja preso ao veiculo, a animacao de entrar ainda corre (andar ate a porta, abrir, sentar)
            if (!s_carona.preso) { s_carona.preso = GetTickCount(); Log("[veic] carona: preso ao veiculo, animacao de entrar correndo (%.1f s).", (GetTickCount() - s_carona.desde) / 1000.0f); }
            if (GetTickCount() - s_carona.desde > 20000) {
                Log("[veic] carona: a animacao de entrar passou de 20 s; deixo o jogo terminar.");
                s_carona = Carona{};
            }
        } else if (GetTickCount() - s_carona.desde > (s_carona.preso ? 1500u : 5000u)) {
            if (s_carona.animada && !real && !s_carona.preso && vivosSet.count(s_carona.veh)) {
                Sentar(eu, s_carona.veh, kPassageiro);
                Log("[veic] carona: a animacao nao sentou em 5 s; sentei sem animacao.");
                s_carona.animada = false; s_carona.desde = GetTickCount();
            } else {
                Log("[veic] carona: nao deu para sentar%s.", s_carona.preso ? " (a entrada foi cancelada)" : "");
                s_carona = Carona{};
            }
        }
    }
}

// ------------------------------------------------------------ queda da garupa
// Batida forte de moto: o jogo do piloto joga ele da moto (Bike: OnBike\HitTree\CRASHFRONT, ou os KnockOff de
// reacao; os dois acabam em ragdoll). A garupa esta na replica, onde ninguem pilota e o jogo nao derruba ninguem:
// o jogo do piloto manda VE_QUEDA (com a velocidade de antes da batida) e o da garupa:
//  1) sai do banco sem animacao (ExitVehicleNoAnim; o CRASHFRONT tocado sentado na garupa liga o ragdoll mas nao
//     solta do banco: o TargetDetachTrack e o VehicleInteractTrack dele sao do banco do motorista);
//  2) ja fora, toca o CRASHFRONT (ragdoll, camera de queda, levantar do jogo);
//  3) com o ragdoll ligado, da o impulso de ser jogado para a frente: RagdollComponent::ApplyImpulse (o mesmo do
//     RagdollImpulseTrack) em cada osso principal, na direcao da moto, proporcional a velocidade.
const char kCamQueda[] = "\\Global\\Bike\\Interactions\\VEHICLE\\OnBike\\HitTree\\CRASHFRONT";
constexpr uintptr_t kRagImpulso = 0x4588A0;   // UFG::RagdollComponent::ApplyImpulse(this, osso, qVector3* pos, qVector3* impulso)
constexpr uintptr_t kOssoId     = 0x1B94E0;   // Skeleton::GetBoneID(esqueleto, qSymbolUC do nome)
constexpr uintptr_t kOssoMundo  = 0x3A94E0;   // Creature::GetTransform(creature, osso, qMatrix44*) no mundo
const char* const kOssosQueda[] = { "Bip01 Pelvis", "Bip01 Spine", "Bip01 Spine1", "Bip01 Spine2", "Bip01 Neck", "Bip01 Head",
    "Bip01 L Thigh", "Bip01 R Thigh", "Bip01 L Calf", "Bip01 R Calf", "Bip01 L UpperArm", "Bip01 R UpperArm",
    "Bip01 L Forearm", "Bip01 R Forearm" };
bool s_forcarSaida = false;
DWORD s_atrasoQueda = 150;    // ms com a replica parada antes de tocar a queda (console "veic atraso ms")    // console "veic forcar 0|1" (experimentos)
float s_kImpulso = 12.0f;     // impulso por osso = k * velocidade que falta (console "veic impulso k"); medido: 12-14 ~ o voo do piloto
struct Queda {
    uintptr_t veh = 0; float vel = 0, velRep = 0, dir[3] = {}, ini[3] = {};
    DWORD desde = 0, inicio = 0, tRag = 0, ultSaida = 0; int etapa = 0; bool medido = false, saiu = false, forcado = false;
    bool refazer = false, refeito = false;   // presa no banco com o ragdoll: tira e toca a queda de novo
};
constexpr DWORD kAtrasoImpulso = 150;
Queda s_queda;
bool QuedaAtiva() { return s_queda.veh != 0; }
uintptr_t MaisPertoInterno(const float* pos, float raio)
{
    std::vector<uintptr_t> vivos; Vivos(vivos);
    uintptr_t melhor = 0; float md = raio * raio;
    for (uintptr_t o : vivos) {
        alignas(16) float m[16];
        uint16_t fl = 0;
        if (!Rd(o + off::Obj_Flags, fl) || !Comp(o, comp::VehOcc)) continue;   // so veiculo
        if (!LerXf(o, m)) continue;
        Log("[teste] veiculo perto? %08X flags %04X tipo %d a %.1f m.", fantoche::util::Uid(o), fl, TipoVeiculo(o),
            sqrtf((m[12] - pos[0]) * (m[12] - pos[0]) + (m[13] - pos[1]) * (m[13] - pos[1])));
        float dx = m[12] - pos[0], dy = m[13] - pos[1], dz = m[14] - pos[2], d = dx * dx + dy * dy + dz * dz;
        if (d < md) { md = d; melhor = o; }
    }
    return melhor;
}
// Veiculo apagado (pelo mod, pelo console ou pelo jogo): a descida e a queda da garupa liam a matriz dele por ate 8 s
// e, com ele apagado, davam excecao todo quadro (o fantoche era esquecido e nao voltava).
void EsquecerVeiculo(uintptr_t veh)
{
    if (!veh || teste::Quebrado(teste::Q_VEIC_ESQUECER)) return;
    if (s_descer.moto == veh) { Log("[veic] descer: a moto sumiu; fim da descida."); s_descer = Descer{}; }
    if (s_queda.veh == veh) { Log("[veic] queda: a moto sumiu; fim da queda."); s_queda = Queda{}; }
    if (s_garupaDe == veh) s_garupaDe = 0;
}
// Piloto de moto (dono): pico de velocidade recente, para mandar com o aviso.
struct Piloto { uint32_t id = 0; uintptr_t veh = 0; DWORD ultimo = 0; float velPico = 0; bool avisou = false; };
Piloto s_piloto;

bool vivoQueda(uintptr_t veh)
{
    std::vector<uintptr_t> vv; Vivos(vv);
    for (uintptr_t o : vv) if (o == veh) return true;
    return false;
}

// A replica da moto fica parada do quadro da queda ate o jogo tirar a garupa do banco (ate 0,4 s): com ela andando o
// jogo nao deixa o passageiro sair (a garupa ficava presa, so com o ragdoll). A velocidade da batida vai no impulso.
bool PararReplicaQueda(uintptr_t veh)
{
    if (teste::Quebrado(teste::Q_VEIC_QUEDA_FANT)) return false;
    return s_queda.veh == veh && !s_queda.saiu && GetTickCount() - s_queda.inicio < s_atrasoQueda + 400;
}

bool SegurarFantoche(uintptr_t veh)
{
    if (teste::Quebrado(teste::Q_VEIC_QUEDA_FANT)) return false;
    DWORD agora = GetTickCount();
    if (s_queda.veh == veh && !s_queda.saiu && agora - s_queda.desde < 1500) return true;
    // O aviso de queda pode chegar logo depois do estado "saiu do veiculo" do amigo: sentado de garupa nele, espera um pouco.
    static uintptr_t visto = 0; static DWORD desde = 0;
    uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
    int p = 0;
    if (!eu || VeiculoDe(eu, &p) != veh) { visto = 0; return false; }
    if (visto != veh) { visto = veh; desde = agora; }
    return agora - desde < 300;
}

void Derrubar(uintptr_t veh, float vel)
{
    s_queda = Queda{};
    s_queda.veh = veh; s_queda.vel = vel; s_queda.desde = s_queda.inicio = GetTickCount();
}

// Impulso em cada osso do ragdoll; devolve quantos ossos receberam.
int Impulsionar(uintptr_t pers, const float* imp)
{
    uintptr_t rag = Comp(pers, comp::Ragdoll), anim = Comp(pers, 9), cr = 0, esq = 0, temEsq = 0;   // [9] animacao, +152 Creature
    uint32_t estado = 99;
    if (!rag || !anim || !Rd(anim + 152, cr) || !cr || !Rd(cr + 440, temEsq) || !temEsq || !Rd(cr + 480, esq) || !esq) return -1;
    if (!Rd(rag + 136, estado) || estado > 1) return -2;   // como o RagdollImpulseTask: so com o ragdoll ativo
    int feitos = 0;
    for (const char* nome : kOssosQueda) {
        uint32_t sym = SimboloUC(nome);
        __try {
            int osso = Fn<int(__fastcall*)(void*, uint32_t)>(kOssoId)(reinterpret_cast<void*>(esq), sym);
            if (osso < 0) continue;
            alignas(16) float m[16] = {};
            Fn<void(__fastcall*)(void*, int, float*)>(kOssoMundo)(reinterpret_cast<void*>(cr), osso, m);
            float pos[3] = { m[12], m[13], m[14] }, j[3] = { imp[0], imp[1], imp[2] };
            Fn<void(__fastcall*)(void*, int, const float*, const float*)>(kRagImpulso)(reinterpret_cast<void*>(rag), osso, pos, j);
            ++feitos;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return feitos;
}

void AtualizarQueda(uintptr_t eu)
{
    if (!s_queda.veh) return;
    if (!eu) { s_queda = Queda{}; return; }
    int papel = 0;
    uintptr_t real = VeiculoDe(eu, &papel);
    DWORD agora = GetTickCount(), t = agora - s_queda.desde;
    alignas(16) float me[16];
    if (s_queda.etapa == 0) {
        if (s_carona.veh) { DesfazerOssos(); s_carona = Carona{}; }
        if (real != s_queda.veh) { Log("[veic] queda: ja nao estou na moto."); s_queda = Queda{}; return; }
        if (t < s_atrasoQueda) return;   // replica parando (Guiar); o jogo so solta a garupa com a moto parada
        alignas(16) float mv[16];
        if (LerXf(real, mv)) memcpy(s_queda.dir, mv + 4, 12);   // frente da moto
        if (LerXf(eu, me)) memcpy(s_queda.ini, me + 12, 12);
        uintptr_t rb = RigidBody(real);
        float v[3], w[3];
        // Velocidade que a garupa ja leva (a da replica, para a frente): o ragdoll herda ela ao soltar do banco.
        if (rb && LerVel(rb, v, w)) s_queda.velRep = v[0] * s_queda.dir[0] + v[1] * s_queda.dir[1] + v[2] * s_queda.dir[2];
        // Para a replica ja (e nos quadros seguintes, em Guiar): o ragdoll nao herda velocidade nenhuma, o impulso leva tudo.
        if (rb && PararReplicaQueda(real)) {
            const float zero[4] = {};
            __try { Fn<RbSet_t>(rva::RB_SetVel)(reinterpret_cast<void*>(rb), zero); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            s_queda.velRep = 0;
        }
        // Sentado na garupa, toca a queda do piloto com o TargetDetachTrack trocado para o banco de tras (como na
        // subida): o jogo solta do banco, liga o ragdoll e a camera de queda, igual no piloto.
        void* no = AcharNoTexto(kCamQueda);
        DesfazerOssos();
        int trocados = no ? TrocarOssoAnexo(no, kOssoMotorista, kOssoGarupa, &s_ossosTrocados, kClasseSoltar, 0x4C) : 0;
        int papeis = no ? TrocarPapelInteracao(no) : 0;
        bool ok = no && MirarVeiculo(eu, real) && TocarNoEm(eu, no);
        Log("[veic] queda: o piloto caiu a %.0f km/h; garupa jogada da moto (%s; trocados: %d osso, %d papel).", s_queda.vel * 3.6f,
            ok ? "queda do jogo" : !no ? "ERRO: no da queda nao achado" : "ERRO ao tocar a queda", trocados, papeis);
        if (!ok) { DesfazerOssos(); SairAgora(eu); s_queda = Queda{}; return; }
        s_queda.etapa = 1; s_queda.desde = agora;
        return;
    }
    if (s_queda.etapa == 1) {
        if (Caido(eu)) {
            s_queda.etapa = 2; s_queda.tRag = agora;
            // As vezes o jogo liga o ragdoll mas nao solta a garupa do banco (preso, o ragdoll acaba): sai ja, sem
            // animacao, com o ragdoll ligado; o impulso depois leva a velocidade inteira da batida.
            if (real == s_queda.veh && s_forcarSaida && !teste::Quebrado(teste::Q_VEIC_QUEDA_FANT)) { TirarDoBanco(eu); s_queda.forcado = true; }
            int p2 = 0;
            Log("[veic] queda: ragdoll em %.2f s%s.", t / 1000.0f, !s_queda.forcado ? "" :
                VeiculoDe(eu, &p2) == s_queda.veh ? " (ainda no banco; RemoveOccupant NAO tirou)" : " (ainda no banco; tirado pelo RemoveOccupant)");
        }
        else if (t > 1000) { Log("[veic] queda: o ragdoll nao ligou em 1 s."); s_queda.etapa = 3; }
    }
    if (s_queda.etapa == 2 && agora - s_queda.tRag >= kAtrasoImpulso) {
        // Impulso depois que o ragdoll larga a pose da animacao (o RagdollAquireTrack comeca rigido, 100).
        // So a parte da velocidade da batida que a replica nao tem mais (ela pode ja ter batido e parado aqui).
        float v = s_queda.vel - (s_queda.velRep > 0 && !s_queda.forcado ? s_queda.velRep : 0), k = s_kImpulso;
        float imp[3] = { s_queda.dir[0] * v * k, s_queda.dir[1] * v * k, s_queda.dir[2] * v * k + (0.25f * v + 1.0f) * k };
        int n = k > 0 && v > 1.0f ? Impulsionar(eu, imp) : 0;
        Log("[veic] queda: impulso em %d ossos (faltam %.0f de %.0f km/h, k %.1f).", n, v * 3.6f, s_queda.vel * 3.6f, k);
        if (LerXf(eu, me)) Log("[veic] queda: dir %.2f %.2f %.2f; garupa no impulso a %.1f %.1f %.1f do banco.", s_queda.dir[0], s_queda.dir[1],
            s_queda.dir[2], me[12] - s_queda.ini[0], me[13] - s_queda.ini[1], me[14] - s_queda.ini[2]);
        if (n != -2 || agora - s_queda.tRag > 400) s_queda.etapa = 3;
    }
    if (t > 400 && (!s_ossosTrocados.empty() || !s_papeisTrocados.empty() || !s_bytesTrocados.empty())) DesfazerOssos();
    if (!s_queda.saiu && real != s_queda.veh) { s_queda.saiu = true; Log("[veic] queda: fora do veiculo em %.2f s.", t / 1000.0f); }
    // Solto do banco mas ainda registrado como passageiro: sai do veiculo sem animacao (o ragdoll continua). Nao usa a
    // saida normal (ExitVehicleNow) com o ragdoll ligado: o boneco caiu atraves do chao.
    // Presa: o CRASHFRONT as vezes so liga o ragdoll (sem a camera de queda, sem soltar do banco). Solto, a garupa sai
    // em ~0,03 s; com o ragdoll ligado e ainda no banco em 0,15 s, sai sem animacao (isso desliga o ragdoll) e, ja fora,
    // toca a queda de novo (abaixo): ragdoll e impulso como numa queda normal.
    bool ragAgora = !s_queda.saiu && Caido(eu);
    if (!s_queda.saiu && (t > 400 || (ragAgora && t > 150 && !s_queda.refeito)) && (agora - s_queda.ultSaida) > 300) {
        s_queda.ultSaida = agora;
        // Sem ragdoll (a queda nao pegou), a saida sem animacao nao tirava do banco: usa a saida normal do jogo.
        bool rag = ragAgora;
        if (rag) SairSemAnim(eu); else SairAgora(eu);
        int p2 = 0;
        bool fora = VeiculoDe(eu, &p2) != s_queda.veh;
        if (rag && fora && !s_queda.refeito && !teste::Quebrado(teste::Q_VEIC_QUEDA_FANT)) s_queda.refazer = true;
        Log("[veic] queda: ainda no veiculo depois de %.2f s; saida %s: %s.", t / 1000.0f, rag ? "sem animacao" : "normal",
            fora ? (s_queda.refazer ? "fora (toco a queda de novo)" : "fora") : "AINDA DENTRO");
    } else if (s_queda.refazer && !real) {
        s_queda.refazer = false; s_queda.refeito = true;
        DesfazerOssos();
        void* no = AcharNoTexto(kCamQueda);
        bool ok = no && MirarVeiculo(eu, s_queda.veh) && TocarNoEm(eu, no);
        s_queda.etapa = 1; s_queda.velRep = 0;   // espera o ragdoll novo; o impulso leva a velocidade inteira
        Log("[veic] queda: fora do banco, queda tocada de novo (%s).", ok ? "ok" : "ERRO");
    }
    if (t > 1200 && !s_queda.medido) {
        s_queda.medido = true;
        if (LerXf(eu, me)) {
            float d[3] = { me[12] - s_queda.ini[0], me[13] - s_queda.ini[1], me[14] - s_queda.ini[2] };
            Log("[veic] queda: 1,2 s depois, %.1f m do banco (%.1f para a frente, %.1f de altura), %s.", Len(d),
                d[0] * s_queda.dir[0] + d[1] * s_queda.dir[1] + d[2] * s_queda.dir[2], d[2], real ? "AINDA NO VEICULO" : "fora do veiculo");
        }
    }
    if (t > 3000) {
        if (real == s_queda.veh) Log("[veic] queda: ERRO: ainda registrado no veiculo em 3 s.");
        s_queda = Queda{};
    }
}

// Jogo do piloto: guarda a moto e a velocidade enquanto pilota com o amigo na garupa; se cair (ragdoll) logo
// depois, avisa a garupa.
void VigiarPiloto(uintptr_t eu, uintptr_t meuVeh, int papel, bool conectado)
{
    DWORD agora = GetTickCount();
    static DWORD ult = 0;
    float dt = ult ? (agora - ult) / 1000.0f : 0.0f;
    ult = agora;
    Veic* v = (meuVeh && papel == kMotorista) ? PorObj(meuVeh) : nullptr;
    int tipo = v ? TipoVeiculo(meuVeh) : -1;
    if (v && v->souDono && (tipo == 1 || tipo == 6)) {
        if (s_piloto.veh != meuVeh) { s_piloto = Piloto{}; s_piloto.veh = meuVeh; }
        s_piloto.id = v->id; s_piloto.ultimo = agora;
        uintptr_t rb = RigidBody(meuVeh);
        float vel[3] = {}, w[3];
        float rapido = (rb && LerVel(rb, vel, w)) ? Len(vel) : 0.0f;
        float decai = s_piloto.velPico - 15.0f * dt;   // o pico cai 15 m/s por segundo: fica o de antes da batida
        s_piloto.velPico = rapido > decai ? rapido : decai;
        if (!Caido(eu)) s_piloto.avisou = false;
    }
    if (!s_piloto.veh) return;
    if (agora - s_piloto.ultimo > 3000) { s_piloto = Piloto{}; return; }
    if (s_piloto.avisou || !eu || !Caido(eu) || agora - s_piloto.ultimo > 1500) return;
    s_piloto.avisou = true;
    auto it = s_veics.find(s_piloto.id);
    if (!conectado || it == s_veics.end() || it->second.papelAmigo != kPassageiro) return;
    if (teste::Quebrado(teste::Q_VEIC_QUEDA)) return;
    float vp = s_piloto.velPico < 0 ? 0 : (s_piloto.velPico > 255 ? 255 : s_piloto.velPico);
    Evento(VE_QUEDA, static_cast<uint8_t>(lrintf(vp)), it->second.id, it->second.epoca);
    Log("[veic] %08X: cai da moto a %.0f km/h com o amigo na garupa; avisando.", it->second.id, vp * 3.6f);
}

// Fantoche "fantasma" para veiculos: no jogo de quem dirige, o fantoche do amigo e um boneco teleportado todo
// quadro (massa infinita) e o carro batia nele como numa parede. Quem decide o atropelamento e o jogo do amigo
// (a replica bate no jogador de verdade, o ragdoll e do proprio jogo e volta pela pose). Com um veiculo perto,
// o fantoche usa o modo 5 da fisica do personagem (o mesmo das animacoes de entrar no carro, CharacterPhysicsTrack
// mode=5), que tira a colisao com veiculos; longe, volta ao modo que tinha.
uintptr_t s_fantasmaObj = 0; int s_fantasmaModoAntes = -1;
bool s_fantasmaLigado = true;
void AtualizarFantasma(const std::vector<uintptr_t>& vivos)
{
    uintptr_t f = fantoche::util::ObjFantoche();
    if (f != s_fantasmaObj) { s_fantasmaObj = f; s_fantasmaModoAntes = -1; }
    if (!f) return;
    uintptr_t fis = Comp(f, comp::FisicaPers);
    if (!fis) return;
    if (s_fantocheVeic) { s_fantasmaModoAntes = -1; return; }   // sentado: o veiculo cuida
    bool perto = false;
    alignas(16) float mf[16], mv[16];
    if (s_fantasmaLigado && !teste::Quebrado(teste::Q_VEIC_FANTASMA) && LerXf(f, mf))
        for (uintptr_t o : vivos) if (LerXf(o, mv) && Dist(mf + 12, mv + 12) < 8.0f) { perto = true; break; }
    int modo = -1;
    Rd(fis + 564, modo);
    if (perto) {
        if (s_fantasmaModoAntes < 0) { s_fantasmaModoAntes = modo; Log("[veic] fantoche sem colisao com veiculos (veiculo perto)."); }
        if (modo != 5) Wr(fis + 564, 5);
    } else if (s_fantasmaModoAntes >= 0) {
        if (modo == 5) Wr(fis + 564, s_fantasmaModoAntes == 5 ? 3 : s_fantasmaModoAntes);
        s_fantasmaModoAntes = -1;
        Log("[veic] fantoche com colisao normal de novo.");
    }
}

// ------------------------------------------------------------ entrada da rede (no thread do jogo)
void Aplicar(const std::vector<uint8_t>& b, const std::vector<uintptr_t>& vivos)
{
    if (b.empty()) return;
    if (b[0] == PKT_VEIC && b.size() >= sizeof(PktVeic)) {
        PktVeic k; memcpy(&k, b.data(), sizeof(k));
        auto it = s_veics.find(k.id);
        if (it == s_veics.end()) {
            Veic v; v.id = k.id; v.arq = k.arq; v.epoca = k.epoca;
            it = s_veics.emplace(k.id, v).first;
        }
        Veic& v = it->second;
        if (v.souDono) {
            if (k.epoca > v.epoca || (k.epoca == v.epoca && !SouHost())) {
                // O amigo pegou o veiculo (entrou de motorista): agora sigo ele.
                v.souDono = false; v.epoca = k.epoca; ++s_trocasDono;
                Log("[veic] %08X: o amigo virou dono (epoca %u).", v.id, v.epoca);
                int papel = 0;
                uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
                if (VeiculoDe(eu, &papel) == v.obj && papel == kMotorista) {
                    SairAgora(eu);
                }
            } else return;
        }
        if (k.epoca < v.epoca) return;
        v.epoca = k.epoca;
        v.a.p[0] = k.pos[0]; v.a.p[1] = k.pos[1]; v.a.p[2] = k.pos[2];
        v.a.q = Norm({ k.q[0], k.q[1], k.q[2], k.q[3] });
        memcpy(v.a.v, k.vel, 12); memcpy(v.a.w, k.ang, 12);
        v.a.dir = k.direcao; v.a.acel = k.acel; v.a.flags = k.flags; v.a.rx = GetTickCount();
        v.temAmostra = true;
        int papelAmigo = (k.flags & VF_MOTORISTA) ? kMotorista : (k.flags & VF_PASSAGEIRO) ? kPassageiro : 0;
        // Passageiro (evento) vale ate o dono dizer outra coisa; motorista vem no estado.
        if (papelAmigo || v.papelAmigo == kMotorista) v.papelAmigo = papelAmigo;
        if (!v.obj && !v.ps && !v.ok) {
            uintptr_t ad = Adotar(v.arq, v.a.p, vivos);
            if (ad) { v.obj = ad; v.replica = false; v.ok = true; Log("[veic] %08X: usando o veiculo igual que ja estava aqui.", v.id); }
            else {
                v.ps = fantoche::util::PropSet(v.arq);
                if (!v.ps) { v.ok = true; Log("[veic] %08X: arquetipo %08X desconhecido neste jogo.", v.id, v.arq); }
                else { fantoche::util::PreCarregar(v.ps); v.cargaDesde = GetTickCount(); v.replica = true; }
            }
        }
        return;
    }
    if (b[0] == PKT_VEIC_EVT && b.size() >= sizeof(PktVeicEvt)) {
        PktVeicEvt e; memcpy(&e, b.data(), sizeof(e));
        auto it = s_veics.find(e.id);
        if (it == s_veics.end()) return;
        Veic& v = it->second;
        if (e.kind == VE_PASSAGEIRO) {
            v.papelAmigo = e.arg ? kPassageiro : (v.papelAmigo == kPassageiro ? 0 : v.papelAmigo);
            Log("[veic] %08X: o amigo %s como passageiro.", v.id, e.arg ? "entrou" : "saiu");
        } else if (e.kind == VE_QUEDA) {
            int papel = 0;
            uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
            if (v.obj && eu && VeiculoDe(eu, &papel) == v.obj && papel == kPassageiro) Derrubar(v.obj, static_cast<float>(e.arg));
            else Log("[veic] %08X: o amigo caiu da moto (nao estou na garupa).", v.id);
        } else if (e.kind == VE_SOLTAR) {
            int papel = 0;
            uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
            if (v.obj && VeiculoDe(eu, &papel) == v.obj) {
                v.souDono = true; v.epoca = e.epoca + 1; v.papelAmigo = 0; ++s_trocasDono;
                Log("[veic] %08X: o amigo soltou o veiculo; estou dentro, agora o dono sou eu.", v.id);
            } else {
                Log("[veic] %08X: o amigo soltou o veiculo.", v.id);
                Destruir(v);
                s_veics.erase(it);
            }
        }
    }
}

void ProcessarComandos();

void PublicarFoto(uintptr_t eu, uintptr_t meuVeh, int meuPapel)
{
    veiculo::Foto f{};
    f.noVeiculo = meuVeh != 0; f.papel = meuPapel;
    Veic* mv = meuVeh ? PorObj(meuVeh) : nullptr;
    f.idLocal = mv ? mv->id : 0; f.arqLocal = meuVeh ? Arquetipo(meuVeh) : 0;
    alignas(16) float m[16];
    if (meuVeh && LerXf(meuVeh, m)) memcpy(f.posLocal, m + 12, 12);
    else if (eu && LerXf(eu, m)) memcpy(f.posLocal, m + 12, 12);
    uintptr_t rb = meuVeh ? RigidBody(meuVeh) : 0;
    float w[3];
    if (rb) LerVel(rb, f.velLocal, w);
    f.caido = eu && Caido(eu);
    {
        uintptr_t rag = eu ? Comp(eu, comp::Ragdoll) : 0;
        f.ragTem = rag != 0; f.ragPeso = -1; f.ragEstado = -1;
        if (rag) { Rd(rag + off::Rag_Peso, f.ragPeso); Rd(rag + 136, f.ragEstado); }
    }
    f.caronaDisp = s_caronaDisp.load();
    f.motosFeitas = s_motosFeitas.load(); f.motosBoas = s_motosBoas.load(); f.motosCriando = s_motosCriando.load();
    f.vidaLocal = eu ? Vida(eu) : -1;
    f.enviados = s_enviados; f.recebidos = s_recebidos; f.criados = s_criados; f.teleportes = s_teleportes;
    f.trocasDono = s_trocasDono; f.atropelamentos = s_atropelamentos;
    for (auto& kv : s_veics) {
        const Veic& v = kv.second;
        veiculo::InfoVeic i{};
        i.id = v.id; i.arq = v.arq; i.epoca = v.epoca; i.souDono = v.souDono; i.replica = v.replica;
        i.amigoMotorista = v.papelAmigo == kMotorista; i.amigoPassageiro = v.papelAmigo == kPassageiro;
        i.fantocheDentro = v.obj && s_fantocheVeic == v.obj; i.euDentro = v.obj && v.obj == meuVeh;
        if (v.obj && LerXf(v.obj, m)) { memcpy(i.pos, m + 12, 12); memcpy(i.lado, m, 12); memcpy(i.frente, m + 4, 12); }
        i.tipo = v.obj ? TipoVeiculo(v.obj) : -1;
        uintptr_t r = v.obj ? RigidBody(v.obj) : 0;
        if (r) LerVel(r, i.vel, w);
        i.erro = v.erro; i.erroAng = v.erroAng; memcpy(i.alvo, v.alvo, 12);
        f.lista.push_back(i);
    }
    std::lock_guard<std::mutex> lk(s_fotoMtx);
    s_foto = std::move(f);
}

} // namespace

namespace veiculo {

bool Install()
{
    if (!game::IsKnownBuild()) return false;
    void* t = reinterpret_cast<void*>(game::Base() + rva::MoversUpdate);
    if (MH_CreateHook(t, &hkMovers, reinterpret_cast<void**>(&oMovers)) != MH_OK || MH_EnableHook(t) != MH_OK) {
        Log("[veic] ERRO: hook da atualizacao dos veiculos falhou.");
        return false;
    }
    void* c1 = reinterpret_cast<void*>(game::Base() + rva::CondNegaRoubo);
    void* c2 = reinterpret_cast<void*>(game::Base() + rva::CondNegaPorta);
    if (MH_CreateHook(c1, &hkNegaRoubo, reinterpret_cast<void**>(&oNegaRoubo)) != MH_OK || MH_EnableHook(c1) != MH_OK ||
        MH_CreateHook(c2, &hkNegaPorta, reinterpret_cast<void**>(&oNegaPorta)) != MH_OK || MH_EnableHook(c2) != MH_OK)
        Log("[veic] AVISO: hook das condicoes de roubo falhou (o carro do amigo pode ser roubado).");
    void* c3 = reinterpret_cast<void*>(game::Base() + rva::CondNegaAliadoMot);
    void* c4 = reinterpret_cast<void*>(game::Base() + rva::CondNegaAliadoPas);
    if (MH_CreateHook(c3, &hkNegaAliadoMot, reinterpret_cast<void**>(&oNegaAliadoMot)) != MH_OK || MH_EnableHook(c3) != MH_OK ||
        MH_CreateHook(c4, &hkNegaAliadoPas, reinterpret_cast<void**>(&oNegaAliadoPas)) != MH_OK || MH_EnableHook(c4) != MH_OK)
        Log("[veic] AVISO: hook das condicoes de aliado falhou (entrar de passageiro pode tirar o amigo do volante).");
    void* c5 = reinterpret_cast<void*>(game::Base() + rva::CondFaccao);
    if (MH_CreateHook(c5, &hkFaccao, reinterpret_cast<void**>(&oFaccao)) != MH_OK || MH_EnableHook(c5) != MH_OK)
        Log("[veic] AVISO: hook da condicao de faccao falhou (a tecla de entrar pode tirar o amigo do volante).");
    Log("[veic] hook dos veiculos instalado.");
    return true;
}

bool FantocheSentado() { return s_fantocheVeic != 0; }

bool TeclaCarona()
{
    if (!s_caronaDisp.load()) return false;
    s_pedidoCarona = 1;
    return true;
}

void Atualizar()
{
    ProcessarComandos();
    if (s_desconectou.exchange(false)) {
        for (auto& kv : s_veics) Destruir(kv.second);
        s_veics.clear();
        s_meuVeicId = 0; s_meuPapel = 0;
    }
    uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
    static std::vector<uintptr_t> vivos;
    Vivos(vivos);
    std::unordered_set<uintptr_t> vivosSet(vivos.begin(), vivos.end());

    // Entradas da rede.
    std::deque<std::vector<uint8_t>> ent;
    { std::lock_guard<std::mutex> lk(s_mtx); ent.swap(s_entrada); }
    const bool conectado = Conectado() && s_ligado;
    for (auto& b : ent) if (conectado) Aplicar(b, vivos);

    // Veiculos que sumiram do jogo.
    for (auto it = s_veics.begin(); it != s_veics.end();) {
        Veic& v = it->second;
        if (v.obj && !vivosSet.count(v.obj)) {
            Log("[veic] %08X: o veiculo sumiu deste jogo.", v.id);
            if (v.souDono) Evento(VE_SOLTAR, 0, v.id, v.epoca);
            if (s_fantocheVeic == v.obj) { s_fantocheVeic = 0; s_fantochePapel = 0; }
            v.obj = 0; v.replica = false;
            if (v.souDono) { it = s_veics.erase(it); continue; }
            v.ok = false;   // seguidor: cria de novo no proximo estado
        }
        // Replica carregando.
        if (!v.souDono && v.ps && !v.obj && v.temAmostra) {
            if (fantoche::util::Carregado(v.ps) && GetTickCount() - v.cargaDesde > 300) {
                alignas(16) float m[16];
                ParaMatriz(v.a.q, v.a.p, m);
                v.obj = CriarObjeto(v.id, v.ps, m);
                v.ok = true;
                if (v.obj) { ++s_criados; Log("[veic] %08X: replica criada (arquetipo %08X).", v.id, v.arq); }
                else Log("[veic] %08X: ERRO ao criar a replica.", v.id);
            } else if (GetTickCount() - v.cargaDesde > 20000) {
                Log("[veic] %08X: o arquetipo nao carregou em 20 s.", v.id);
                fantoche::util::Soltar(v.ps); v.ps = nullptr; v.ok = true;
            }
        }
        ++it;
    }

    // Seguidor sem estado faz tempo.
    for (auto it = s_veics.begin(); it != s_veics.end();) {
        Veic& v = it->second;
        if (!v.souDono && v.temAmostra && GetTickCount() - v.a.rx > 5000) {
            int papel = 0;
            if (v.obj && VeiculoDe(eu, &papel) == v.obj) {
                v.souDono = true; ++v.epoca; v.papelAmigo = 0; ++s_trocasDono;
                Log("[veic] %08X: sem noticias do dono; estou dentro, agora o dono sou eu.", v.id);
            } else if (conectado) {
                Log("[veic] %08X: sem noticias do dono ha 5 s; apagando.", v.id);
                Destruir(v); it = s_veics.erase(it); continue;
            }
        }
        ++it;
    }

    // Jogador local: em que veiculo esta? So conta depois da animacao de entrar (e para de contar quando
    // a de sair comeca): enquanto isso o fantoche do outro lado segue a posicao e a pose da rede, e a
    // animacao de verdade aparece la.
    int papel = 0;
    uintptr_t meuVeh = eu ? VeiculoDe(eu, &papel) : 0;
    // EntrandoOuSaindo = fisica do personagem no modo 5 (tambem aparece no meio da direcao, em batidas): so
    // atrasa a ENTRADA. Depois de sentado, conta como dentro ate o jogo tirar ele do banco.
    static uintptr_t dentroDe = 0;
    if (meuVeh && meuVeh != dentroDe && EntrandoOuSaindo(eu)) { meuVeh = 0; papel = 0; }
    dentroDe = meuVeh;

    if (s_descer.moto && !vivosSet.count(s_descer.moto)) EsquecerVeiculo(s_descer.moto);
    if (s_queda.veh && !vivosSet.count(s_queda.veh)) EsquecerVeiculo(s_queda.veh);
    AtualizarCarona(eu, conectado, vivosSet);
    AtualizarQueda(eu);
    VigiarPiloto(eu, meuVeh, papel, conectado);
    if (meuVeh && conectado) {
        Veic* v = PorObj(meuVeh);
        if (!v) {
            uint32_t arq = Arquetipo(meuVeh);
            if (arq) {
                Veic n; n.id = (SouHost() ? 0x80000000u : 0) | (++s_contador & 0x7FFFFFFFu);
                n.arq = arq; n.obj = meuVeh; n.souDono = true; n.epoca = 1; n.ok = true;
                v = &s_veics.emplace(n.id, n).first->second;
                Log("[veic] %08X: entrei num veiculo (arquetipo %08X, %s); agora ele vai para o amigo.", n.id, arq, papel == kMotorista ? "motorista" : "passageiro");
            }
        }
        if (v) {
            TravarLod(*v);
            if (!v->souDono && papel == kMotorista && v->papelAmigo != kMotorista) {
                v->souDono = true; ++v->epoca; ++s_trocasDono;
                Log("[veic] %08X: assumi o volante (epoca %u).", v->id, v->epoca);
            }
            if (!v->souDono && papel == kPassageiro && (s_meuVeicId != v->id || s_meuPapel != papel))
                Evento(VE_PASSAGEIRO, 1, v->id, v->epoca);
            s_meuVeicId = v->id; s_meuPapel = papel;
        }
    } else if (s_meuVeicId) {
        auto it = s_veics.find(s_meuVeicId);
        if (it != s_veics.end() && !it->second.souDono && s_meuPapel == kPassageiro) Evento(VE_PASSAGEIRO, 0, s_meuVeicId, it->second.epoca);
        s_meuVeicId = 0; s_meuPapel = 0;
    }

    // Dono: manda o estado (30 Hz) e larga o que ficou longe do amigo.
    const net::RemoteInfo r = net::Remote();
    DWORD agora = GetTickCount();
    for (auto it = s_veics.begin(); it != s_veics.end();) {
        Veic& v = it->second;
        if (v.souDono && v.obj && conectado) {
            alignas(16) float m[16];
            bool longe = false;
            if (r.hasPos && LerXf(v.obj, m)) {
                float a[3] = { r.pos.x, r.pos.y, r.pos.z };
                longe = Dist(m + 12, a) > 250.0f;
            }
            if (longe && v.obj != meuVeh && !v.papelAmigo) {
                Log("[veic] %08X: longe do amigo e sem ninguem; parei de mandar.", v.id);
                Evento(VE_SOLTAR, 0, v.id, v.epoca);
                it = s_veics.erase(it);
                continue;
            }
            TravarLod(v);
            if (agora - v.ultEnvio >= 1000u / kVeicHz) { v.ultEnvio = agora; MontarEstado(v, v.obj == meuVeh ? papel : 0); }
        }
        ++it;
    }

    if (conectado) AtualizarFantoche();
    if (conectado) AtualizarFantasma(vivos);
    {
        uintptr_t c = 0;
        for (auto& kv : s_veics) if (kv.second.papelAmigo == kMotorista && kv.second.obj && !kv.second.souDono) c = kv.second.obj;
        s_carroDoAmigo = conectado ? c : 0;
    }

    // Atropelado: o jogador local caiu com um veiculo do amigo perto (a queda da garupa nao conta).
    bool caido = eu && Caido(eu);
    if (caido && !s_eraCaido && eu && !s_queda.veh) {
        alignas(16) float me[16], mv[16];
        if (LerXf(eu, me))
            for (auto& kv : s_veics)
                if (!kv.second.souDono && kv.second.obj && LerXf(kv.second.obj, mv) && Dist(me + 12, mv + 12) < 7.0f) {
                    ++s_atropelamentos;
                    Log("[veic] fui derrubado pelo veiculo %08X do amigo.", kv.second.id);
                    break;
                }
    }
    s_eraCaido = caido;

    PublicarFoto(eu, meuVeh, papel);
}

void PegarSaida(std::vector<std::vector<uint8_t>>& estados, std::vector<std::vector<uint8_t>>& eventos)
{
    std::lock_guard<std::mutex> lk(s_mtx);
    for (auto& b : s_saidaEst) estados.push_back(std::move(b));
    for (auto& b : s_saidaEvt) eventos.push_back(std::move(b));
    s_saidaEst.clear(); s_saidaEvt.clear();
}

void Receber(const void* data, size_t len)
{
    if (len < sizeof(PktVeic)) return;
    s_recebidos++;
    std::lock_guard<std::mutex> lk(s_mtx);
    // So o mais novo de cada veiculo interessa; a fila nao cresce se o jogo travar.
    if (s_entrada.size() > 256) s_entrada.pop_front();
    s_entrada.emplace_back(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + len);
}

void ReceberEvento(const void* data, size_t len)
{
    if (len < sizeof(PktVeicEvt)) return;
    std::lock_guard<std::mutex> lk(s_mtx);
    s_entrada.emplace_back(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + len);
}

void Desconectou() { s_desconectou = true; }

uintptr_t MaisPerto(const float* pos, float raio) { return MaisPertoInterno(pos, raio); }

Foto LerParaTeste()
{
    std::lock_guard<std::mutex> lk(s_fotoMtx);
    return s_foto;
}

void Comando(const char* linha)
{
    std::lock_guard<std::mutex> lk(s_cmdMtx);
    s_cmds.emplace_back(linha ? linha : "");
}

} // namespace veiculo

namespace {

// Veiculo vivo mais perto do jogador local (ate maxM).
uintptr_t MaisPerto(float maxM, float* distOut = nullptr)
{
    uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
    alignas(16) float me[16], m[16];
    if (!eu || !LerXf(eu, me)) return 0;
    std::vector<uintptr_t> vivos;
    Vivos(vivos);
    uintptr_t best = 0; float bd = maxM;
    for (uintptr_t o : vivos) if (LerXf(o, m)) { float d = Dist(m + 12, me + 12); if (d < bd) { bd = d; best = o; } }
    if (distOut) *distOut = bd;
    return best;
}

void Diag(uintptr_t veh)
{
    if (!veh) { Log("[veic] diag: nenhum veiculo."); return; }
    uintptr_t pmi = Pmi(veh), pv = 0, rb = 0, drv = Comp(veh, comp::Driver), voc = Comp(veh, comp::VehOcc), mot = 0;
    if (pmi) Rd(pmi + off::Pmi_Fisica, pv);
    if (pv) Rd(pv + off::Pv_Rb, rb);
    if (voc) Rd(voc + off::Voc_Motorista, mot);
    uint16_t fl = 0; Rd(veh + off::Obj_Flags, fl);
    float in[5] = {};
    if (pmi) RdBuf(pmi + off::Pmi_Input, in, sizeof(in));
    float vel[3] = {}, w[3] = {};
    uintptr_t rbo = RigidBody(veh);
    if (rbo) LerVel(rbo, vel, w);
    alignas(16) float m[16] = {};
    LerXf(veh, m);
    uintptr_t drvVt = 0; if (drv) Rd(drv, drvVt);
    Log("[veic] diag obj=%p flags=%04X arq=%08X pmi=%p pv=%p rb=%p(%s) voc=%p motorista=%p driver=%p(vt %p)",
        (void*)veh, fl, Arquetipo(veh), (void*)pmi, (void*)pv, (void*)rb, rbo ? "havok" : "sem havok", (void*)voc, (void*)mot,
        (void*)drv, (void*)(drvVt ? drvVt - game::Base() : 0));
    Log("[veic]   pos %.2f %.2f %.2f  vel %.2f %.2f %.2f  ang %.2f %.2f %.2f  input dir %.2f gas %.2f flags %08X",
        m[12], m[13], m[14], vel[0], vel[1], vel[2], w[0], w[1], w[2], in[0], in[2], *reinterpret_cast<uint32_t*>(&in[4]));
}

uint32_t ArqPorNome(const char* n)
{
    if (!_stricmp(n, "taxi")) return fantoche::util::Hash32("object-physical-vehicle-625MHCTaxi01");
    if (!_stricmp(n, "moto")) return fantoche::util::Hash32("object-physical-vehicle-270DX_Reward01");
    char buf[128];
    if (_strnicmp(n, "object-", 7) != 0) { snprintf(buf, sizeof(buf), "object-physical-vehicle-%s", n); n = buf; }
    return fantoche::util::Hash32(n);
}

uintptr_t s_ultimoCriado = 0;   // "veic entrar" prefere o ultimo criado pelo console

// ------------------------------------------------------------ todas as motos ("veic motos")
// Os 10 modelos de duas rodas do jogo (Vehicles-*Properties com type=Bike na tabela de fisica; as variantes
// _Race/_Reward/_18K sao pinturas e ajustes do mesmo modelo). Varios nomes por modelo: usa o primeiro que o jogo conhece.
struct ModeloMoto { const char* nome; const char* arqs[3]; };
const ModeloMoto kMotos[] = {
    { "1100 NAR",              { "1100NAR01", "1100NAR_Reward01", nullptr } },
    { "270 DX",                { "270DX01", "270DX_Reward01", nullptr } },
    { "CS 750R",               { "CS750R", "CS750R_Reward01", nullptr } },
    { "DX 305",                { "DX30501", "DX305_Reward01", nullptr } },
    { "Drag 979",              { "Drag97901", "Drag979_Reward01", nullptr } },
    { "Sting",                 { "Sting01", "Sting02", nullptr } },
    { "moto da policia",       { "CopBike", nullptr, nullptr } },
    { "Citta (scooter)",       { "Citta", nullptr, nullptr } },
    { "Little Bear (scooter)", { "LittleBear01", nullptr, nullptr } },
    { "MVR (scooter)",         { "MVR01", nullptr, nullptr } },
};
constexpr int kNumMotos = sizeof(kMotos) / sizeof(kMotos[0]);
// Frente do apartamento do Wei (North Point): trecho reto e livre da rua usado nos testes (x 895..930, y -131,5),
// longe da porta (os jogadores saem em x ~903). Fila ao longo de +x, as motos viradas para +y, 2,4 m entre elas.
constexpr float kPatio[3] = { 919.0f, -131.5f, 23.0f };
constexpr float kPatioEspaco = 2.4f;
struct FilaMotos {
    bool ativa = false; int i = 0, nome = 0; void* ps = nullptr; DWORD desde = 0; uintptr_t obj = 0;
    float origem[3] = {}, fila[3] = {}, frente[3] = {};
    alignas(16) float m[16] = {};
    int criadas = 0;
};
FilaMotos s_filaMotos;
std::vector<uintptr_t> s_doConsole;   // veiculos criados pelo console ("veic apagar" tira os vazios)

void MatrizVaga(const FilaMotos& f, int i, float* m)
{
    float d = (i - (kNumMotos - 1) * 0.5f) * kPatioEspaco;
    const float* fr = f.frente;
    // mesmo arranjo do "veic por": linha 0 = lado, linha 1 = frente
    float l[16] = { fr[1], -fr[0], 0, 0,  fr[0], fr[1], 0, 0,  0, 0, 1, 0,
                    f.origem[0] + f.fila[0] * d, f.origem[1] + f.fila[1] * d, f.origem[2], 1 };
    memcpy(m, l, sizeof(l));
}
bool ProximoNomeMoto(FilaMotos& f)
{
    while (f.i < kNumMotos) {
        const ModeloMoto& mm = kMotos[f.i];
        while (f.nome < 3 && mm.arqs[f.nome]) {
            void* ps = fantoche::util::PropSet(ArqPorNome(mm.arqs[f.nome]));
            if (ps) {
                fantoche::util::PreCarregar(ps);
                f.ps = ps; f.desde = GetTickCount(); f.obj = 0;
                return true;
            }
            Log("[veic] motos: o jogo nao conhece %s.", mm.arqs[f.nome]);
            ++f.nome;
        }
        Log("[veic] motos: %s ficou de fora (nenhum nome conhecido).", mm.nome);
        ++f.i; f.nome = 0;
    }
    return false;
}
void IniciarMotos(uintptr_t eu, bool aqui)
{
    if (s_filaMotos.ativa) { Log("[veic] motos: ja estou criando."); return; }
    FilaMotos f;
    if (aqui) {
        alignas(16) float me[16];
        if (!eu || !LerXf(eu, me)) { Log("[veic] motos: sem jogador."); return; }
        float fr[2] = { me[4], me[5] }, n = sqrtf(fr[0] * fr[0] + fr[1] * fr[1]);
        if (n < 0.1f) { fr[0] = 1; fr[1] = 0; n = 1; }
        fr[0] /= n; fr[1] /= n;
        // 6 m a frente do jogador, em fila de lado para ele, viradas para onde ele olha
        f.origem[0] = me[12] + fr[0] * 6.0f; f.origem[1] = me[13] + fr[1] * 6.0f; f.origem[2] = me[14] + 0.6f;
        f.fila[0] = fr[1]; f.fila[1] = -fr[0];
        f.frente[0] = fr[0]; f.frente[1] = fr[1];
    } else {
        memcpy(f.origem, kPatio, sizeof(kPatio));
        f.fila[0] = 1.0f; f.frente[1] = 1.0f;
    }
    f.ativa = true;
    s_filaMotos = f;
    s_motosFeitas = 0; s_motosBoas = 0;
    if (!ProximoNomeMoto(s_filaMotos)) { s_filaMotos.ativa = false; return; }
    s_motosCriando = true;
    Log("[veic] motos: criando as %d motos do jogo %s.", kNumMotos, aqui ? "na sua frente" : "na frente do apartamento");
}
void AtualizarMotos()
{
    FilaMotos& f = s_filaMotos;
    if (!f.ativa) { s_motosCriando = false; return; }
    DWORD t = GetTickCount() - f.desde;
    const ModeloMoto& mm = kMotos[f.i];
    if (!f.obj) {
        if (!fantoche::util::Carregado(f.ps) || t < 300) {
            if (t > 20000) {
                Log("[veic] motos: %s nao carregou em 20 s.", mm.arqs[f.nome]);
                fantoche::util::Soltar(f.ps); f.ps = nullptr;
                ++f.i; f.nome = 0;
                if (!ProximoNomeMoto(f)) f.ativa = false;
            }
            return;
        }
        MatrizVaga(f, f.i, f.m);
        f.obj = CriarObjeto(0x7F000000u | (++s_contador & 0xFFFFFF), f.ps, f.m);
        if (!f.obj) {
            Log("[veic] motos: ERRO ao criar %s.", mm.arqs[f.nome]);
            ++f.i; f.nome = 0;
            if (!ProximoNomeMoto(f)) f.ativa = false;
            return;
        }
        fantoche::util::Teleportar(f.obj, f.m);
        Veic tmp; tmp.obj = f.obj; TravarLod(tmp);
        s_doConsole.push_back(f.obj);
        f.desde = GetTickCount();
        return;
    }
    if (t < 1000) return;
    // 1 s depois: confere onde parou (o jogo as vezes poe noutro lugar) e o tipo (1 moto, 6 scooter: a queda da garupa vale).
    alignas(16) float m[16] = {};
    float d = LerXf(f.obj, m) ? Dist(m + 12, f.m + 12) : -1.0f;
    if (d > 3.0f) {
        fantoche::util::Teleportar(f.obj, f.m);
        if (uintptr_t rb = RigidBody(f.obj)) RB_PorXf(rb, f.m);
    }
    int tipo = TipoVeiculo(f.obj);
    ++f.criadas;
    ++s_motosFeitas; if (tipo == 1 || tipo == 6) ++s_motosBoas;
    Log("[veic] motos: %d/%d %s (%s) em %.1f %.1f %.1f, tipo %d%s%s.", f.i + 1, kNumMotos, mm.nome, mm.arqs[f.nome],
        f.m[12], f.m[13], f.m[14], tipo, d > 3.0f ? ", reposicionada" : "",
        (tipo == 1 || tipo == 6) ? "" : " - AVISO: nao e moto, a queda da garupa nao vale nela");
    ++f.i; f.nome = 0;
    if (!ProximoNomeMoto(f)) {
        f.ativa = false;
        Log("[veic] motos: pronto, %d motos criadas.", f.criadas);
    }
}
// Tira os veiculos criados pelo console que ninguem esta usando (o amigo apaga a replica pelo VE_SOLTAR).
void ApagarDoConsole(uintptr_t eu)
{
    std::vector<uintptr_t> vivos; Vivos(vivos);
    std::unordered_set<uintptr_t> vs(vivos.begin(), vivos.end());
    uintptr_t meu = eu ? VeiculoDe(eu, nullptr) : 0;
    int apagados = 0, ficaram = 0;
    std::vector<uintptr_t> resto;
    for (uintptr_t o : s_doConsole) {
        if (!vs.count(o)) continue;
        uintptr_t voc = Comp(o, comp::VehOcc), mot = 0;
        if (voc) Rd(voc + off::Voc_Motorista, mot);
        if (o == meu || o == s_fantocheVeic || mot) { resto.push_back(o); ++ficaram; continue; }
        if (o == s_ultimoCriado) s_ultimoCriado = 0;
        EsquecerVeiculo(o);
        fantoche::util::Destruir(o);
        ++apagados;
    }
    s_doConsole.swap(resto);
    Log("[veic] apagar: %d veiculo(s) criado(s) pelo console apagado(s)%s.", apagados, ficaram ? " (os ocupados ficaram)" : "");
}

// Criacao pedida pelo console (espera carregar).
struct Pedido { uint32_t arq = 0; void* ps = nullptr; DWORD desde = 0; };
Pedido s_pedidoCriar;
// Acompanha o veiculo criado pelo console: onde ele esta, se entrou na lista dos veiculos, se tem motorista.
struct Observa { uintptr_t obj = 0; DWORD desde = 0; int etapa = 0; float alvo[16] = {}; };
Observa s_obs;

void ObservarCriado()
{
    if (!s_obs.obj) return;
    static const DWORD marcos[] = { 0, 200, 1000, 3000 };
    if (s_obs.etapa >= 4) { s_obs.obj = 0; return; }
    if (GetTickCount() - s_obs.desde < marcos[s_obs.etapa]) return;
    alignas(16) float m[16] = {};
    bool ok = LerXf(s_obs.obj, m);
    std::vector<uintptr_t> vivos; Vivos(vivos);
    bool naLista = false; for (uintptr_t o : vivos) if (o == s_obs.obj) naLista = true;
    uintptr_t voc = Comp(s_obs.obj, comp::VehOcc), mot = 0;
    if (voc) Rd(voc + off::Voc_Motorista, mot);
    uintptr_t rb = RigidBody(s_obs.obj);
    // Se nao esta onde pedimos (mais de 3 m), poe de novo.
    float d = ok ? Dist(m + 12, s_obs.alvo + 12) : -1.0f;
    Log("[veic] criado +%u ms: pos %.1f %.1f %.1f (%.1f m do pedido), na lista %d, corpo %p, motorista %p.",
        marcos[s_obs.etapa], m[12], m[13], m[14], d, naLista, (void*)rb, (void*)mot);
    if (ok && d > 3.0f && s_obs.etapa < 3) {
        fantoche::util::Teleportar(s_obs.obj, s_obs.alvo);
        if (rb) RB_PorXf(rb, s_obs.alvo);
        Log("[veic] criado: reposicionado.");
    }
    ++s_obs.etapa;
}

void ProcessarComandos()
{
    ObservarCriado();
    AtualizarMotos();
    // criacao pendente
    if (s_pedidoCriar.ps) {
        if (fantoche::util::Carregado(s_pedidoCriar.ps) && GetTickCount() - s_pedidoCriar.desde > 300) {
            uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
            alignas(16) float m[16];
            if (eu && LerXf(eu, m)) {
                // 5 m a frente do jogador, virado para o lado (mesma orientacao do jogador)
                m[12] += m[4] * 5.0f; m[13] += m[5] * 5.0f; m[14] += m[6] * 5.0f + 0.5f;
                uintptr_t o = CriarObjeto(0x7F000000u | (++s_contador & 0xFFFFFF), s_pedidoCriar.ps, m);
                Log("[veic] criar: %s (%p) em %.1f %.1f %.1f.", o ? "pronto" : "FALHOU", (void*)o, m[12], m[13], m[14]);
                if (o) {
                    fantoche::util::Teleportar(o, m);
                    Veic tmp; tmp.obj = o; TravarLod(tmp);
                    s_ultimoCriado = o;
                    s_doConsole.push_back(o);
                    s_obs = Observa{}; s_obs.obj = o; s_obs.desde = GetTickCount(); memcpy(s_obs.alvo, m, sizeof(m));
                }
            }
            s_pedidoCriar = Pedido{};
        } else if (GetTickCount() - s_pedidoCriar.desde > 20000) {
            Log("[veic] criar: nao carregou em 20 s.");
            fantoche::util::Soltar(s_pedidoCriar.ps);
            s_pedidoCriar = Pedido{};
        }
    }
    AtualizarSubirTeste(reinterpret_cast<uintptr_t>(game::LocalPlayer()), s_ultimoCriado);
    std::vector<std::string> cmds;
    { std::lock_guard<std::mutex> lk(s_cmdMtx); cmds.swap(s_cmds); }
    for (const auto& c : cmds) {
        char a[8][64] = {};
        int n = sscanf_s(c.c_str(), "%63s %63s %63s %63s", a[0], 64u, a[1], 64u, a[2], 64u, a[3], 64u);
        uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
        if (n < 2 || !_stricmp(a[1], "status")) {
            int papel = 0;
            uintptr_t mv = eu ? VeiculoDe(eu, &papel) : 0;
            Log("[veic] %s; voce: %s%s. Veiculos coop: %zu. Enviados %u, recebidos %u, replicas %u, teleportes %u, trocas de dono %u, atropelamentos %u.",
                s_ligado ? "ligado" : "DESLIGADO", mv ? (papel == kMotorista ? "motorista" : "passageiro") : "a pe",
                s_fantocheVeic ? "; o amigo esta sentado num veiculo" : "", s_veics.size(),
                s_enviados.load(), s_recebidos.load(), s_criados, s_teleportes, s_trocasDono, s_atropelamentos);
            for (auto& kv : s_veics) {
                const Veic& v = kv.second;
                Log("[veic]   %08X arq %08X epoca %u %s%s amigo:%s erro %.2f m %.1f graus", v.id, v.arq, v.epoca, v.souDono ? "DONO" : "segue",
                    v.replica ? " (replica)" : "", v.papelAmigo == kMotorista ? "motorista" : v.papelAmigo == kPassageiro ? "passageiro" : "-",
                    v.erro, v.erroAng * 57.3f);
            }
        } else if (!_stricmp(a[1], "criar") && n >= 3) {
            if (s_pedidoCriar.ps) { Log("[veic] criar: ja tem um carregando."); continue; }
            uint32_t arq = ArqPorNome(a[2]);
            void* ps = fantoche::util::PropSet(arq);
            if (!ps) { Log("[veic] criar: o jogo nao conhece '%s'.", a[2]); continue; }
            fantoche::util::PreCarregar(ps);
            s_pedidoCriar.arq = arq; s_pedidoCriar.ps = ps; s_pedidoCriar.desde = GetTickCount();
            Log("[veic] criar: carregando %s...", a[2]);
        } else if (!_stricmp(a[1], "motos")) {
            // Todas as motos do jogo em fila: na frente do apartamento, ou "veic motos aqui" na frente do jogador.
            IniciarMotos(eu, n >= 3 && !_stricmp(a[2], "aqui"));
        } else if (!_stricmp(a[1], "apagar")) {
            ApagarDoConsole(eu);
        } else if (!_stricmp(a[1], "entrar")) {
            int papel = (n >= 3 && (a[2][0] == 'p' || a[2][0] == 'P')) ? kPassageiro : kMotorista;
            float d = 0;
            uintptr_t veh = MaisPerto(12.0f, &d);
            if (s_ultimoCriado && eu) {
                std::vector<uintptr_t> vv; Vivos(vv);
                alignas(16) float me[16], mc[16];
                for (uintptr_t o : vv)
                    if (o == s_ultimoCriado && LerXf(eu, me) && LerXf(o, mc) && Dist(me + 12, mc + 12) < 12.0f) veh = o;
            }
            if (!veh || !eu) { Log("[veic] entrar: nenhum veiculo a menos de 12 m."); continue; }
            if (!Sentar(eu, veh, papel)) { Log("[veic] entrar: ERRO."); continue; }
            int p2 = 0; uintptr_t r2 = VeiculoDe(eu, &p2);
            Log("[veic] entrar como %s: %s (papel lido %d).", papel == kMotorista ? "motorista" : "passageiro", r2 == veh ? "ok" : "NAO entrou", p2);
        } else if (!_stricmp(a[1], "carona")) {
            if (s_caronaDisp.load()) { s_pedidoCarona = 1; Log("[veic] carona: pedido."); }
            else Log("[veic] carona: nenhum veiculo do amigo (com ele dirigindo) a menos de 6 m.");
        } else if (!_stricmp(a[1], "sair")) {
            if (!eu) continue;
            // "veic sair j": sai na hora, sem animacao (testes: a saida animada com o carro recem-parado deixava o
            // boneco preso nele e o teleporte do teste nao pegava).
            bool ja = n >= 3 && (a[2][0] == 'j' || a[2][0] == 'J');
            int pp = 0;
            uintptr_t vv = VeiculoDe(eu, &pp);
            if (!ja && vv && pp == kPassageiro && vv == s_garupaDe) { s_pedidoDescer = 1; Log("[veic] sair: pedido (garupa da moto)."); continue; }
            if (ja) SairSemAnim(eu); else SairAgora(eu);
            Log("[veic] sair: pedido%s.", ja ? " (sem animacao)" : "");
        } else if (!_stricmp(a[1], "empurrar") && n >= 3) {
            s_empurrarKmh = static_cast<float>(atof(a[2]));
            float seg = n >= 4 ? static_cast<float>(atof(a[3])) : 3.0f;
            s_empurrarAte = GetTickCount() + static_cast<DWORD>(seg * 1000);
            Log("[veic] empurrar: %.0f km/h por %.1f s.", s_empurrarKmh, seg);
        } else if (!_stricmp(a[1], "por") && n >= 4) {
            // Teste: poe o veiculo do jogador local em x y z, virado para o angulo (graus, 0 = +x), parado.
            float x = 0, y = 0, z = 0, ang = 0;
            if (sscanf_s(c.c_str(), "%*s %*s %f %f %f %f", &x, &y, &z, &ang) < 3) { Log("[veic] por: uso veic por x y z [graus]."); continue; }
            int papel = 0;
            uintptr_t veh = eu ? VeiculoDe(eu, &papel) : 0;
            uintptr_t rb = veh ? RigidBody(veh) : 0;
            if (!rb) { Log("[veic] por: voce nao esta num veiculo."); continue; }
            float r = ang * 3.14159265f / 180.0f, cs = cosf(r), sn = sinf(r);
            alignas(16) float m[16] = { sn, -cs, 0, 0,  cs, sn, 0, 0,  0, 0, 1, 0,  x, y, z, 1 };
            RB_PorXf(rb, m);
            Log("[veic] por: veiculo em %.1f %.1f %.1f, virado %.0f graus.", x, y, z, ang);
        } else if (!_stricmp(a[1], "subir") && n >= 3) {
            // Teste: toca a subida da moto do motorista no jogador local, no veiculo criado.
            // veic subir <m|g|fim> [d|b]: m = osso do motorista, g = banco de tras, d = toca o DEFAULT, b = sem pedir
            // os bancos de animacao (como antes). Sem b, espera os bancos (ate 3 s) antes de tocar.
            DesfazerOssos();
            s_subirTeste = SubirTeste{};
            if (!_stricmp(a[2], "fim")) { Log("[veic] subir: ossos desfeitos."); continue; }
            bool semBanco = n >= 4 && (a[3][0] == 'b' || a[3][0] == 'B');
            if (!semBanco) {
                s_subirTeste.ativo = true; s_subirTeste.desde = GetTickCount();
                s_subirTeste.garupa = a[2][0] == 'g' || a[2][0] == 'G';
                s_subirTeste.def = n >= 4 && (a[3][0] == 'd' || a[3][0] == 'D');
                Log("[veic] subir: pedindo as animacoes da moto...");
                continue;
            }
            TocarSubidaTeste(eu, s_ultimoCriado, a[2][0] == 'g' || a[2][0] == 'G', false);
        } else if (!_stricmp(a[1], "queda")) {
            // Teste. Garupa: como se o piloto tivesse caido (VE_QUEDA). Piloto: toca no jogador local a queda que o
            // jogo toca numa batida (CRASHFRONT); dai segue o caminho normal (ragdoll -> aviso para a garupa).
            int papel = 0;
            uintptr_t veh = eu ? VeiculoDe(eu, &papel) : 0;
            if (!veh) { Log("[veic] queda: voce nao esta num veiculo."); continue; }
            if (papel == kMotorista) {
                void* no = AcharNoTexto(kCamQueda);
                bool ok = no && MirarVeiculo(eu, veh) && TocarNoEm(eu, no);
                Log("[veic] queda (teste): piloto %s.", ok ? "jogado da moto pela queda do jogo" : "ERRO ao tocar a queda");
            } else Derrubar(veh, n >= 3 ? static_cast<float>(atof(a[2])) / 3.6f : 0.0f);
        } else if (!_stricmp(a[1], "atraso") && n >= 3) {
            s_atrasoQueda = static_cast<DWORD>(atoi(a[2]));
            Log("[veic] queda: replica parada %u ms antes da queda.", s_atrasoQueda);
        } else if (!_stricmp(a[1], "forcar") && n >= 3) {
            s_forcarSaida = atoi(a[2]) != 0;
            Log("[veic] queda: tirar do banco a forca %s.", s_forcarSaida ? "ligado" : "desligado");
        } else if (!_stricmp(a[1], "impulso") && n >= 3) {
            s_kImpulso = static_cast<float>(atof(a[2]));
            Log("[veic] impulso da queda: k %.1f.", s_kImpulso);
        } else if (!_stricmp(a[1], "diag")) {
            int papel = 0;
            uintptr_t veh = eu ? VeiculoDe(eu, &papel) : 0;
            if (!veh) veh = MaisPerto(30.0f);
            Diag(veh);
            std::vector<uintptr_t> vivos; Vivos(vivos);
            Log("[veic]   veiculos vivos na lista: %zu.", vivos.size());
        } else if (!_stricmp(a[1], "sinal")) {
            s_sinalAng = -s_sinalAng;
            Log("[veic] sinal da correcao de rotacao: %+.0f.", s_sinalAng);
        } else if (!_stricmp(a[1], "ganho") && n >= 4) {
            s_kp = static_cast<float>(atof(a[2])); s_kr = static_cast<float>(atof(a[3]));
            Log("[veic] ganhos: posicao %.1f, rotacao %.1f.", s_kp, s_kr);
        } else if (!_stricmp(a[1], "ligar") && n >= 3) {
            s_ligado = atoi(a[2]) != 0;
            Log("[veic] sincronizacao de veiculos %s.", s_ligado ? "ligada" : "desligada");
        } else {
            Log("Uso: veic [status] | veic criar <taxi|moto|nome> | veic motos [aqui] | veic apagar | veic entrar [m|p] | veic sair | veic empurrar <kmh> [s] | veic por x y z [graus] | veic diag | veic ligar 0|1");
        }
    }
}

} // namespace
