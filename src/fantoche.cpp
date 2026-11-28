// Fase 1: fantoche do amigo. Ver fantoche.h e docs/MODLOG.md ("Fase 1").
#include "fantoche.h"
#include "common.h"
#include "game.h"
#include "net.h"
#include "proto.h"
#include "npc.h"
#include "marcador.h"
#include "mundo.h"
#include "combate.h"
#include "obj.h"
#include "veiculo.h"
#include "menu.h"
#include "teste.h"
#include <MinHook.h>
#include <atomic>
#include <cmath>
#include <mutex>

namespace {

// RVAs confirmados no IDA (build conhecido). Origem de cada um no MODLOG.
namespace rva {
constexpr uintptr_t InGame_Update     = 0x412490;  // GameStateInGame::vf4(this, float dt): update por quadro, thread do jogo
constexpr uintptr_t GetPropSet        = 0x1F76B0;  // qPropertySet* UFG::GetPropSet(const qSymbol*)
constexpr uintptr_t ORM_Instance      = 0x24015E8; // UFG::ObjectResourceManager* (sub_14043F270 devolve isto)
constexpr uintptr_t ORM_PreLoad       = 0x43FDF0;  // ObjectResourceManager::PreLoadCriticalResource(this, qPropertySet*)
constexpr uintptr_t ORM_IsLoaded      = 0x43F460;  // bool ObjectResourceManager::IsLoaded(this, qPropertySet*)
constexpr uintptr_t ORM_Release       = 0x441B20;  // ObjectResourceManager::ReleaseCriticalResource(this, qPropertySet*)
constexpr uintptr_t SpawnObject       = 0x5B73A0;  // SimObject* SpawnInfoInterface::SpawnObject(qSymbol*, qPropertySet*, qMatrix44*, prioridade, camada, cena)
constexpr uintptr_t SkFromSimObj      = 0x510480;  // TSActor* TSActor::SkookumObjFromSimObj(SimObject*) (devolve o "nil" se nao tiver)
constexpr uintptr_t SkNil             = 0x2175580; // SSInstance* nil do SkookumScript
constexpr uintptr_t SkScriptControl   = 0x4E0750;  // Character.enable_script_control (TSActor*, bool): IA cede o controle ao script
constexpr uintptr_t Simulation        = 0x235C3A0; // UFG::Simulation (objeto global)
constexpr uintptr_t QueueDestroy      = 0x190F30;  // Simulation::QueueSimObjectToBeDestroyedRecursive(this, SimObject*)
constexpr uintptr_t UpdateWorldXform  = 0x191CF0;  // TransformNodeComponent::UpdateWorldTransform(this)
constexpr uintptr_t Alloc             = 0x187C90;  // void* qMalloc(tamanho, nome, flags)
constexpr uintptr_t TeleportEventCtor = 0x202C50;  // TeleportEvent(this, qMatrix44*, uid do SimObject, 0, nome, 0, -2)
constexpr uintptr_t TeleportEventName = 0x203E8A8; // const char* passado ao construtor (Sk_Transform__teleport_xform)
constexpr uintptr_t EventDispatcher   = 0x235F740; // UFG::EventDispatcher (o objeto, nao um ponteiro)
constexpr uintptr_t DispatchEvent     = 0x1B65D0;  // EventDispatcher::DispatchEvent(this, Event*)
// Roupas por pecas (o sistema do jogador). Sequencia igual a sub_1403DE930 (o jogo vestindo um personagem).
constexpr uintptr_t SRC_Unload        = 0x43FBB0;  // StreamedResourceComponent::vf10: descarrega malhas (+88) e pecas (+584)
constexpr uintptr_t SRC_ResetParts    = 0x4430A0;  // StreamedResourceComponent::ResetResources: zera a lista de pecas
constexpr uintptr_t SRC_AddPart       = 0x438760;  // StreamedResourceComponent::AddPart(this, PartDefinition*, qSymbolUC* textura)
constexpr uintptr_t Parts_QueueLoad   = 0x159E40;  // PartLoader::QueueLoad(this)
// Lista de modelos (o que o jogador usa no DE): o jogo troca o visual de um pedestre com vf10 + SetResourceSignature.
constexpr uintptr_t SRC_SetSignature  = 0x443410;
// Animacao: cada quadro o jogo calcula a pose (tarefa), sincroniza e chama ApplyPoseDrivers (sub_1403B88E0)
// no fim de Creature::UpdateTransforms (sub_1403B4AB0). Ali a pose em espaco de modelo esta pronta.
constexpr uintptr_t Creature_ApplyDrivers = 0x3B88E0; // void (Creature*)
constexpr uintptr_t Pose_AccessModel      = 0xB1BC50; // hkaPose::accessUnsyncedPoseModelSpace(this) -> hkArray<hkQsTransform>*  // StreamedResourceComponent::SetResourceSignature(this, TrueCrowdSet::Instance*)
}

namespace off {
constexpr uintptr_t SimObject_UID       = 0x40;  // qNodeRB::mUID (u32), o alvo do TeleportEvent
constexpr uintptr_t SimObject_Name      = 0x48;  // qSymbol
constexpr uintptr_t SimObject_Transform = 0x58;  // TransformNodeComponent*
constexpr uintptr_t Transform_World     = 0x80;  // qMatrix44 mundo (linha 3 = posicao, +0xB0)
constexpr uintptr_t SimObject_Flags     = 0x4C;  // u16; 0x4000 = personagem
constexpr uintptr_t SimObject_Comps     = 0x68;  // tabela de componentes; personagem: +0xA0 = StreamedResourceComponent
constexpr uintptr_t SRC_UseMeshLoader   = 0x50;  // bool: usa a lista de modelos (ResourceList) alem das pecas
constexpr uintptr_t SRC_MeshCount       = 0x5C;  // MeshResourceLoader::mResourceCount (loader em +0x58)
constexpr uintptr_t SRC_MeshRequests    = 0x60;  // ResourceRequest*[18]: +0x14 estado, +0xB0 nome (char[48])
constexpr uintptr_t SRC_TrueCrowdInst   = 0x110; // TrueCrowdSet::Instance (0x118 bytes): quais modelos e texturas
constexpr uintptr_t SRC_PartLoader      = 0x248;
constexpr uintptr_t Comps_Anim          = 0x90;  // personagem: CharacterAnimationComponent* na tabela de componentes
constexpr uintptr_t Anim_Creature       = 0x98;  // BaseAnimationComponent::mCreature
constexpr uintptr_t Creature_HavokPose  = 0x1E8; // mPose (+0xF0) . mHavokPose (+0xF8)
constexpr uintptr_t Pose_ModelData      = 0x18;  // hkaPose::m_modelPose.m_data (hkQsTransform, 48 bytes por osso)
constexpr uintptr_t Pose_ModelSize      = 0x20;  // m_modelPose.m_size // PartLoader: +4 quantidade, +8 pedidos, +0x10 PartDefinition*[32], +0x110 texturas u32[32]
}

using InGameUpdate_t  = __int64(__fastcall*)(void*, float);
using GetPropSet_t    = void*(__fastcall*)(const uint32_t*);
using OrmFn_t         = void(__fastcall*)(void*, void*);
using OrmIsLoaded_t   = bool(__fastcall*)(void*, void*);
using SpawnObject_t   = void*(__fastcall*)(const uint32_t*, void*, const float*, unsigned, int, void*);
using SkFromSim_t     = void*(__fastcall*)(void*);
using SkScriptCtl_t   = void(__fastcall*)(void*, char);
using QueueDestroy_t  = void(__fastcall*)(void*, void*);
using UpdateXform_t   = void(__fastcall*)(void*);
using Alloc_t         = void*(__fastcall*)(uint64_t, const char*, uint64_t);
using TeleportCtor_t  = void*(__fastcall*)(void*, const float*, int, int, const char*, char, int);
using Dispatch_t      = void(__fastcall*)(void*, void*);
using ObjFn_t         = void(__fastcall*)(void*);
using AddPart_t       = void(__fastcall*)(void*, void*, const uint32_t*);
using SetSig_t        = void(__fastcall*)(void*, void*);
using ApplyDrivers_t  = void(__fastcall*)(void*);
using AccessModel_t   = void*(__fastcall*)(void*);
ApplyDrivers_t oApplyDrivers = nullptr;

// Pose copiada (espaco de modelo). Capturada no jogador, escrita no fantoche.
constexpr int kMaxOssos = 256;
alignas(16) float  s_pose[kMaxOssos * 12];
std::atomic<int>   s_poseOssos{0};
std::atomic<uint32_t> s_poseSeq{0};     // seqlock: impar = escrevendo
std::atomic<uintptr_t> s_crJogador{0};   // Creature* do jogador local
std::atomic<uintptr_t> s_crFantoche{0};  // Creature* do fantoche (0 = nao copiar)
std::atomic<bool>  s_fonteRede{false};   // true: pose do fantoche vem da rede; false: espelhar

// Pose vinda da rede, ja interpolada (escrita no update do jogo, lida no hook da pose). Dois buffers.
alignas(16) float  s_poseRede[2][kMaxOssos * 12];
std::atomic<int>   s_poseRedeIdx{0};
std::atomic<int>   s_poseRedeN{0};
std::atomic<float> s_altAntes{0};   // testes: altura da pose do fantoche que o jogo fez, antes de escrevermos
std::atomic<uint32_t> s_posesRede{0};   // testes: quantas vezes a pose da rede foi escrita no fantoche
std::atomic<uint32_t> s_estadosRx{0};   // testes: pacotes de estado recebidos
std::atomic<uint32_t> s_avaliacoes{0};  // testes: quantas vezes o jogo calculou a pose do fantoche
uintptr_t s_crFantocheVisto = 0;        // creature do fantoche vivo (mesmo sem pose da rede)

// ---- rede: o que mandamos (montado no update do jogo, enviado pelo net.cpp)
std::mutex  s_saidaMtx;
uint8_t     s_saida[proto::kMaxState];
size_t      s_saidaLen = 0;
DWORD       s_saidaTick = 0;

// ---- rede: o que recebemos (fila de estados do amigo para a interpolacao)
struct Snap {
    uint32_t seq, t;
    uint8_t  flags;
    float    pos[3], rot[4];
    int      n;
    float    osso[proto::kMaxOssosRede][7];  // t xyz + q xyzw
};
constexpr int kSnaps = 16;
constexpr int kAtrasoMs = 100;     // desenha o amigo 100 ms no passado (3 pacotes a 30 Hz)
std::mutex  s_rxMtx;
Snap        s_snaps[kSnaps];       // ordenados por t; s_snapN validos
int         s_snapN = 0;
uint32_t    s_ultimoSeq = 0;
float       s_offset = 0;          // nosso relogio - relogio do amigo (latencia minima vista)
bool        s_temOffset = false;
DWORD       s_ultimoRx = 0;
std::atomic<bool> s_eco{false};    // netprobe eco: o "amigo" e o proprio jogador; fantoche 1,5 m ao lado
bool        s_autoFeito = false;   // ja tentamos criar o fantoche nesta conexao
bool        s_autoCriado = false;  // o fantoche atual foi criado sozinho (apaga ao desconectar)

InGameUpdate_t oInGameUpdate = nullptr;

// qStringHash32 do motor (CRC32 sem reflexao, polinomio 0x04C11DB7, inicio -1). Conferido:
// "object-physical-character-npcPlayer" = 0x16237E96 e "PlayerOne_Havok" = 0x90ECB5FF.
uint32_t Hash32(const char* s)
{
    uint32_t h = 0xFFFFFFFFu;
    for (; *s; ++s) {
        uint32_t c = (h >> 24 ^ static_cast<uint8_t>(*s)) << 24;
        for (int j = 0; j < 8; ++j) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : (c << 1);
        h = (h << 8) ^ c;
    }
    return h;
}

const char* kPropSet = "object-physical-character-npcPlayer";
const char* kNome    = "sdcoop_amigo";

enum class Estado { Nada, Carregando, Vivo };

std::atomic<int>  s_pedido{0};        // 1 criar, 2 apagar, 3 copiar as roupas de novo
std::atomic<bool> s_espelhar{false};
Estado            s_estado = Estado::Nada;
void*             s_propSet = nullptr;   // pedido de carga ativo (segura as pecas na memoria)
DWORD             s_cargaDesde = 0;
uintptr_t         s_obj = 0;          // SimObject* do fantoche
uint32_t          s_nomeSym = 0;
DWORD             s_diagEm = 0;       // quando escrever o diagnostico das roupas no log
DWORD             s_vestirEm = 0;     // quando copiar as roupas do jogador (alguns quadros depois de nascer)
char              s_status[96] = "sem fantoche";

template <typename T>
bool Rd(uintptr_t a, T& out)
{
    __try { out = *reinterpret_cast<T*>(a); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

template <typename F>
F Fn(uintptr_t r) { return reinterpret_cast<F>(game::Base() + r); }

void* Orm() { uintptr_t p = 0; Rd(game::Base() + rva::ORM_Instance, p); return reinterpret_cast<void*>(p); }

void SetStatus(const char* s) { strncpy_s(s_status, s, _TRUNCATE); }

// Matriz de mundo atual (forca o calculo antes de ler, como o jogo faz).
bool LerMatriz(uintptr_t obj, float m[16])
{
    uintptr_t tr = 0;
    if (!Rd(obj + off::SimObject_Transform, tr) || !tr) return false;
    Fn<UpdateXform_t>(rva::UpdateWorldXform)(reinterpret_cast<void*>(tr));
    __try { memcpy(m, reinterpret_cast<void*>(tr + off::Transform_World), 64); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Igual ao Transform.teleport_xform do SkookumScript: manda um TeleportEvent para o objeto.
bool Teleportar(uintptr_t obj, const float m[16])
{
    uint32_t uid = 0;
    if (!Rd(obj + off::SimObject_UID, uid)) return false;
    void* ev = Fn<Alloc_t>(rva::Alloc)(144, "TeleportEvent", 0);
    if (!ev) return false;
    const char* nome = nullptr;
    Rd(game::Base() + rva::TeleportEventName, nome);
    Fn<TeleportCtor_t>(rva::TeleportEventCtor)(ev, m, static_cast<int>(uid), 0, nome, 0, -2);
    // O despachante e o proprio objeto global (Frida: o jogo passa base+0x235F740 em todas as chamadas).
    Fn<Dispatch_t>(rva::DispatchEvent)(reinterpret_cast<void*>(game::Base() + rva::EventDispatcher), ev);
    return true;
}

// StreamedResourceComponent de um personagem (mesmo caminho rapido que o jogo usa com a flag 0x4000).
uintptr_t Roupas(uintptr_t obj)
{
    uint16_t flags = 0;
    uintptr_t comps = 0, src = 0;
    if (!Rd(obj + off::SimObject_Flags, flags) || !(flags & 0x4000)) return 0;
    if (!Rd(obj + off::SimObject_Comps, comps) || !comps) return 0;
    Rd(comps + 0xA0, src);
    return src;
}

// Escreve no log os modelos que cada um pediu e o estado (3 = carregado).
void DiagRoupas(const char* quem, uintptr_t obj)
{
    uintptr_t src = obj ? Roupas(obj) : 0;
    if (!src) { Log("[fantoche] diag %s: sem componente de roupas.", quem); return; }
    uint32_t n = 0, np = 0; uint8_t usa = 0;
    Rd(src + off::SRC_MeshCount, n); Rd(src + off::SRC_PartLoader + 4, np); Rd(src + off::SRC_UseMeshLoader, usa);
    Log("[fantoche] diag %s: usa lista=%u, modelos=%u, pecas=%u", quem, usa, n, np);
    for (uint32_t i = 0; i < 18; ++i) {
        uintptr_t r = 0;
        if (!Rd(src + off::SRC_MeshRequests + i * 8, r) || !r) continue;
        int st = -1; char nome[49] = {};
        Rd(r + 0x14, st);
        __try { memcpy(nome, reinterpret_cast<void*>(r + 0xB0), 48); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Log("[fantoche]   %2u: %s (estado %d)", i, nome, st);
    }
}

// O modelo npcPlayer traz calca e botas na lista antiga (ResourceList), que no DE nao carrega:
// o fantoche aparecia sem a metade de baixo. O jogador usa pecas (PartLoader); copiamos as pecas
// dele, que ja estao na memoria, e desligamos a lista antiga.
void VestirComoJogador()
{
    uintptr_t player = reinterpret_cast<uintptr_t>(game::LocalPlayer());
    uintptr_t srcP = player ? Roupas(player) : 0;
    uintptr_t srcF = Roupas(s_obj);
    if (!srcP || !srcF) { Log("[fantoche] roupas: componente nao encontrado (jogador %p, fantoche %p).", (void*)srcP, (void*)srcF); return; }
    uintptr_t plP = srcP + off::SRC_PartLoader, plF = srcF + off::SRC_PartLoader;
    uint32_t n = 0, nF = 0;
    Rd(plP + 4, n); Rd(plF + 4, nF);
    if (n == 0) {
        // Sem pecas: copia a assinatura de modelos do jogador (cabeca, camisa, calca, sapato ja carregados).
        void* f = reinterpret_cast<void*>(srcF);
        Fn<ObjFn_t>(rva::SRC_Unload)(f);
        Fn<SetSig_t>(rva::SRC_SetSignature)(f, reinterpret_cast<void*>(srcP + off::SRC_TrueCrowdInst));
        *reinterpret_cast<uint8_t*>(srcF + off::SRC_UseMeshLoader) = 1;
        Log("[fantoche] roupas: copiada a lista de modelos do jogador (sem pecas).");
        s_diagEm = GetTickCount() + 3000;
        return;
    }
    if (n > 32) { Log("[fantoche] roupas: o jogador tem %u pecas; nada copiado.", n); return; }
    void* partes[32] = {};
    uint32_t texturas[32] = {};
    __try {
        memcpy(partes, reinterpret_cast<void*>(plP + 0x10), n * sizeof(void*));
        memcpy(texturas, reinterpret_cast<void*>(plP + 0x110), n * sizeof(uint32_t));
    } __except (EXCEPTION_EXECUTE_HANDLER) { Log("[fantoche] roupas: falha ao ler as pecas do jogador."); return; }

    void* f = reinterpret_cast<void*>(srcF);
    Fn<ObjFn_t>(rva::SRC_Unload)(f);
    Fn<ObjFn_t>(rva::SRC_ResetParts)(f);
    *reinterpret_cast<uint8_t*>(srcF + off::SRC_UseMeshLoader) = 0;
    uint32_t copiadas = 0;
    for (uint32_t i = 0; i < n; ++i)
        if (partes[i]) { Fn<AddPart_t>(rva::SRC_AddPart)(f, partes[i], &texturas[i]); ++copiadas; }
    uint32_t pedidos = 1;
    Rd(plF + 8, pedidos);
    if (pedidos == 0) Fn<ObjFn_t>(rva::Parts_QueueLoad)(reinterpret_cast<void*>(plF));
    Log("[fantoche] roupas: %u pecas copiadas do jogador (o fantoche tinha %u).", copiadas, nF);
}

uintptr_t CreatureDe(uintptr_t obj)
{
    uintptr_t comps = 0, anim = 0, cr = 0;
    if (!obj || !Rd(obj + off::SimObject_Comps, comps) || !comps) return 0;
    if (!Rd(comps + off::Comps_Anim, anim) || !anim) return 0;
    Rd(anim + off::Anim_Creature, cr);
    return cr;
}

void CapturarPose(uintptr_t cr)
{
    uintptr_t pose = 0, dados = 0; int n = 0;
    if (!Rd(cr + off::Creature_HavokPose, pose) || !pose) return;
    Rd(pose + off::Pose_ModelData, dados); Rd(pose + off::Pose_ModelSize, n);
    if (!dados || n <= 0 || n > kMaxOssos) return;
    s_poseSeq.fetch_add(1);
    memcpy(s_pose, reinterpret_cast<void*>(dados), static_cast<size_t>(n) * 48);
    s_poseOssos = n;
    s_poseSeq.fetch_add(1);
    static bool primeiro = true;
    if (primeiro) { primeiro = false; Log("[fantoche] pose: capturando %d ossos do jogador.", n); }
}

// Copia a ultima pose do jogador sem pegar ela pela metade. Devolve o numero de ossos (0 = nada).
int LerPoseLocal(float* out)
{
    for (int tentativa = 0; tentativa < 8; ++tentativa) {
        uint32_t a = s_poseSeq.load();
        if (a & 1) continue;
        int n = s_poseOssos;
        if (n <= 0) return 0;
        memcpy(out, s_pose, static_cast<size_t>(n) * 48);
        if (s_poseSeq.load() == a) return n;
    }
    return 0;
}

void AplicarPose(uintptr_t cr)
{
    const bool rede = s_fonteRede;
    alignas(16) static float local[kMaxOssos * 12];
    const float* src;
    int n;
    if (rede) { n = s_poseRedeN; src = s_poseRede[s_poseRedeIdx.load()]; }
    else      { n = LerPoseLocal(local); src = local; }
    uintptr_t pose = 0; int nF = 0;
    if (n <= 0 || !Rd(cr + off::Creature_HavokPose, pose) || !pose) return;
    Rd(pose + off::Pose_ModelSize, nF);
    static int avisos = 0;
    if (nF != n) { if (avisos++ < 3) Log("[fantoche] pose: esqueletos diferentes (origem %d ossos, fantoche %d).", n, nF); return; }
    // Igual a tarefa de pose do jogo: pede o array de modelo (marca o espaco local como desatualizado) e escreve.
    void* arr = Fn<AccessModel_t>(rva::Pose_AccessModel)(reinterpret_cast<void*>(pose));
    float* dst = arr ? *reinterpret_cast<float**>(arr) : nullptr;
    if (!dst) return;
    { float lo = 1e9f, hi = -1e9f; for (int i = 0; i < n; ++i) { float z = dst[i * 12 + 2]; lo = z < lo ? z : lo; hi = z > hi ? z : hi; } s_altAntes = hi - lo; }
    if (!rede) {
        memcpy(dst, src, static_cast<size_t>(n) * 48);
    } else {
        // hkQsTransform: posicao (+0), rotacao (+16), escala (+32). A escala fica a do proprio fantoche.
        for (int i = 0; i < n; ++i) {
            memcpy(dst + i * 12, src + i * 12, 12);
            memcpy(dst + i * 12 + 4, src + i * 12 + 4, 16);
        }
    }
    if (rede) s_posesRede.fetch_add(1);
    static bool primeiro[2] = {true, true};
    if (primeiro[rede]) { primeiro[rede] = false; Log("[fantoche] pose: aplicando no fantoche (%d ossos, %s).", n, rede ? "vinda da rede" : "espelhar"); }
}

// ------------------------------------------------------------ rede: matriz <-> quaternion
void MatParaQuat(const float* m, float q[4])
{
    float m00 = m[0], m01 = m[1], m02 = m[2], m10 = m[4], m11 = m[5], m12 = m[6], m20 = m[8], m21 = m[9], m22 = m[10];
    float tr = m00 + m11 + m22;
    if (tr > 0) { float s = sqrtf(tr + 1.0f) * 2; q[3] = 0.25f * s; q[0] = (m21 - m12) / s; q[1] = (m02 - m20) / s; q[2] = (m10 - m01) / s; }
    else if (m00 > m11 && m00 > m22) { float s = sqrtf(1.0f + m00 - m11 - m22) * 2; q[3] = (m21 - m12) / s; q[0] = 0.25f * s; q[1] = (m01 + m10) / s; q[2] = (m02 + m20) / s; }
    else if (m11 > m22) { float s = sqrtf(1.0f + m11 - m00 - m22) * 2; q[3] = (m02 - m20) / s; q[0] = (m01 + m10) / s; q[1] = 0.25f * s; q[2] = (m12 + m21) / s; }
    else { float s = sqrtf(1.0f + m22 - m00 - m11) * 2; q[3] = (m10 - m01) / s; q[0] = (m02 + m20) / s; q[1] = (m12 + m21) / s; q[2] = 0.25f * s; }
}

void QuatParaMat(const float q[4], float* m)
{
    float x = q[0], y = q[1], z = q[2], w = q[3];
    m[0] = 1 - 2 * (y * y + z * z); m[1] = 2 * (x * y - z * w);     m[2] = 2 * (x * z + y * w);     m[3] = 0;
    m[4] = 2 * (x * y + z * w);     m[5] = 1 - 2 * (x * x + z * z); m[6] = 2 * (y * z - x * w);     m[7] = 0;
    m[8] = 2 * (x * z - y * w);     m[9] = 2 * (y * z + x * w);     m[10] = 1 - 2 * (x * x + y * y); m[11] = 0;
    m[15] = 1;
}

// Mistura de rotacoes (nlerp pelo caminho curto).
void MisturarQuat(const float* a, const float* b, float k, float* out)
{
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    float sb = d < 0 ? -k : k, sa = 1 - k, n = 0;
    for (int i = 0; i < 4; ++i) { out[i] = a[i] * sa + b[i] * sb; n += out[i] * out[i]; }
    n = n > 1e-12f ? 1.0f / sqrtf(n) : 1.0f;
    for (int i = 0; i < 4; ++i) out[i] *= n;
}

// ------------------------------------------------------------ rede: enviar
// Monta o pacote do jogador local (chamado todo quadro no update do jogo, so com a rede ligada).
void MontarSaida()
{
    uintptr_t player = reinterpret_cast<uintptr_t>(game::LocalPlayer());
    alignas(16) float m[16];
    if (!player || !LerMatriz(player, m)) { std::lock_guard<std::mutex> lk(s_saidaMtx); s_saidaLen = 0; return; }
    alignas(16) static float pose[kMaxOssos * 12];
    int n = LerPoseLocal(pose);
    if (n > proto::kMaxOssosRede) n = 0;

    uint8_t buf[proto::kMaxState];
    proto::PktState* h = reinterpret_cast<proto::PktState*>(buf);
    memset(h, 0, sizeof(*h));
    h->type = proto::PKT_STATE;
    h->timeMs = GetTickCount();
    h->flags = proto::ST_POS | proto::ST_ROT | (n > 0 ? proto::ST_POSE : 0);
    h->x = m[12]; h->y = m[13]; h->z = m[14];
    float q[4];
    MatParaQuat(m, q);
    h->rot = proto::PackQuat(q);
    h->nOssos = static_cast<uint8_t>(n);
    proto::OssoRede* o = reinterpret_cast<proto::OssoRede*>(buf + sizeof(proto::PktState));
    for (int i = 0; i < n; ++i) {
        const float* b = pose + i * 12;
        o[i].rot = proto::PackQuat(b + 4);
        o[i].t[0] = proto::PackMm(b[0]); o[i].t[1] = proto::PackMm(b[1]); o[i].t[2] = proto::PackMm(b[2]);
    }
    size_t len = sizeof(proto::PktState) + static_cast<size_t>(n) * sizeof(proto::OssoRede);
    std::lock_guard<std::mutex> lk(s_saidaMtx);
    memcpy(s_saida, buf, len);
    s_saidaLen = len;
    s_saidaTick = GetTickCount();
}

// ------------------------------------------------------------ rede: receber e interpolar
void LimparRecebidos()
{
    std::lock_guard<std::mutex> lk(s_rxMtx);
    s_snapN = 0; s_ultimoSeq = 0; s_temOffset = false; s_ultimoRx = 0;
}

// Estado do amigo no instante "agora - latencia - 100 ms", misturando os dois pacotes vizinhos.
// Devolve false se nao ha nada recebido.
bool EstadoInterpolado(Snap& out)
{
    std::lock_guard<std::mutex> lk(s_rxMtx);
    if (s_snapN == 0) return false;
    float alvo = static_cast<float>(GetTickCount()) - s_offset - kAtrasoMs;
    const Snap* a = &s_snaps[0];
    const Snap* b = nullptr;
    float k = 0;
    if (alvo >= static_cast<float>(s_snaps[s_snapN - 1].t)) {
        a = &s_snaps[s_snapN - 1];          // chegou atrasado: segura o ultimo
    } else if (alvo > static_cast<float>(s_snaps[0].t)) {
        for (int i = 0; i + 1 < s_snapN; ++i) {
            float t0 = static_cast<float>(s_snaps[i].t), t1 = static_cast<float>(s_snaps[i + 1].t);
            if (alvo >= t0 && alvo <= t1) {
                a = &s_snaps[i]; b = &s_snaps[i + 1];
                k = t1 > t0 ? (alvo - t0) / (t1 - t0) : 0.0f;
                break;
            }
        }
    }
    out = *a;
    if (!b) return true;
    for (int i = 0; i < 3; ++i) out.pos[i] = a->pos[i] + (b->pos[i] - a->pos[i]) * k;
    if ((a->flags & b->flags) & proto::ST_ROT) MisturarQuat(a->rot, b->rot, k, out.rot);
    if (((a->flags & b->flags) & proto::ST_POSE) && a->n == b->n) {
        for (int j = 0; j < a->n; ++j) {
            for (int i = 0; i < 3; ++i) out.osso[j][i] = a->osso[j][i] + (b->osso[j][i] - a->osso[j][i]) * k;
            MisturarQuat(a->osso[j] + 3, b->osso[j] + 3, k, out.osso[j] + 3);
        }
    } else if (k > 0.5f) {
        out.n = b->n; out.flags = static_cast<uint8_t>((out.flags & ~proto::ST_POSE) | (b->flags & proto::ST_POSE));
        memcpy(out.osso, b->osso, sizeof(out.osso));
    }
    return true;
}

// Move e anima o fantoche pelo estado recebido.
// teleporta=false: o fantoche esta sentado num veiculo (o banco leva o boneco), mas a pose da rede continua.
void MoverPelaRede(bool teleporta = true)
{
    alignas(16) static Snap e;
    if (!EstadoInterpolado(e)) { s_crFantoche = 0; return; }
    alignas(16) float m[16];
    if (!(e.flags & proto::ST_POS)) return;
    if (e.flags & proto::ST_ROT) QuatParaMat(e.rot, m);
    else if (!LerMatriz(s_obj, m)) return;   // sem rotacao: mantem a atual
    m[12] = e.pos[0]; m[13] = e.pos[1]; m[14] = e.pos[2]; m[15] = 1;
    if (s_eco) { m[12] += m[0] * 1.5f; m[13] += m[1] * 1.5f; m[14] += m[2] * 1.5f; }
    if (teleporta && !teste::Quebrado(teste::Q_POS)) Teleportar(s_obj, m);

    if ((e.flags & proto::ST_POSE) && e.n > 0 && !teste::Quebrado(teste::Q_POSE)) {
        int idx = s_poseRedeIdx.load() ^ 1;
        float* d = s_poseRede[idx];
        for (int j = 0; j < e.n; ++j) {
            float* b = d + j * 12;
            b[0] = e.osso[j][0]; b[1] = e.osso[j][1]; b[2] = e.osso[j][2]; b[3] = 0;
            memcpy(b + 4, e.osso[j] + 3, 16);
        }
        s_poseRedeN = e.n;
        s_poseRedeIdx = idx;
        s_fonteRede = true;
        s_crFantoche = CreatureDe(s_obj);
    } else {
        s_crFantoche = 0;   // sem pose: o fantoche usa a animacao parada dele
    }
}

void __fastcall hkApplyDrivers(void* cr)
{
    oApplyDrivers(cr);
    __try {
        uintptr_t c = reinterpret_cast<uintptr_t>(cr);
        if (!c) return;
        if (c == s_crFantocheVisto) s_avaliacoes.fetch_add(1);
        if (c == s_crJogador) CapturarPose(c);
        else if (c == s_crFantoche) AplicarPose(c);
        else npc::NaPose(c);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n = 0;
        if (n++ < 3) Log("[fantoche] ERRO: excecao 0x%08X ao copiar a pose.", GetExceptionCode());
        s_crFantoche = 0;
    }
}

bool FantocheValido()
{
    if (!s_obj) return false;
    uint32_t nome = 0;
    return game::LocalPlayer() && Rd(s_obj + off::SimObject_Name, nome) && nome == s_nomeSym;
}

std::atomic<uint64_t> s_ultimaDestruicao{0};

void ApagarAgora(const char* motivo)
{
    s_crFantoche = 0;
    s_autoCriado = false;
    if (s_propSet) Fn<OrmFn_t>(rva::ORM_Release)(Orm(), s_propSet);
    if (s_estado == Estado::Vivo && FantocheValido()) {
        Fn<QueueDestroy_t>(rva::QueueDestroy)(reinterpret_cast<void*>(game::Base() + rva::Simulation), reinterpret_cast<void*>(s_obj));
        s_ultimaDestruicao = GetTickCount64();
    }
    s_estado = Estado::Nada;
    s_obj = 0;
    s_propSet = nullptr;
    SetStatus("sem fantoche");
    Log("[fantoche] apagado (%s).", motivo);
}

void ComecarCarga()
{
    if (!game::LocalPlayer()) { Log("[fantoche] sem jogador carregado: entre no jogo primeiro."); return; }
    uint32_t sym = Hash32(kPropSet);
    s_propSet = Fn<GetPropSet_t>(rva::GetPropSet)(&sym);
    if (!s_propSet) { Log("[fantoche] modelo %s nao encontrado.", kPropSet); return; }
    Fn<OrmFn_t>(rva::ORM_PreLoad)(Orm(), s_propSet);
    s_cargaDesde = GetTickCount();
    s_estado = Estado::Carregando;
    SetStatus("carregando o modelo...");
    Log("[fantoche] carregando o modelo %s (propset %p).", kPropSet, s_propSet);
}

void TerminarCarga()
{
    void* orm = Orm();
    // Espera pelo menos 3 s: o IsLoaded ja diz "sim" com so a cabeca e a camisa (pecas do jogador local),
    // e sem esperar a calca e as botas do modelo nao chegam (fantoche sem a metade de baixo).
    DWORD passou = GetTickCount() - s_cargaDesde;
    if (!Fn<OrmIsLoaded_t>(rva::ORM_IsLoaded)(orm, s_propSet) || passou < 3000) {
        if (passou > 15000) ApagarAgora("o modelo nao carregou em 15 s");
        return;
    }
    uintptr_t player = reinterpret_cast<uintptr_t>(game::LocalPlayer());
    alignas(16) float m[16];
    if (!player || !LerMatriz(player, m)) return;
    // Nasce 1,5 m ao lado do jogador (linha 0 da matriz).
    m[12] += m[0] * 1.5f; m[13] += m[1] * 1.5f; m[14] += m[2] * 1.5f;
    s_nomeSym = Hash32(kNome);
    void* obj = Fn<SpawnObject_t>(rva::SpawnObject)(&s_nomeSym, s_propSet, m, 0 /*Mission*/, 0, nullptr);
    // O pedido de carga fica ativo enquanto o fantoche existir (solta no ApagarAgora).
    if (!obj) { Fn<OrmFn_t>(rva::ORM_Release)(orm, s_propSet); s_propSet = nullptr; s_estado = Estado::Nada; SetStatus("falhou ao criar"); Log("[fantoche] SpawnObject falhou."); return; }
    s_obj = reinterpret_cast<uintptr_t>(obj);
    s_estado = Estado::Vivo;
    s_vestirEm = GetTickCount() + 500;

    void* sk = Fn<SkFromSim_t>(rva::SkFromSimObj)(obj);
    void* nil = nullptr;
    Rd(game::Base() + rva::SkNil, nil);
    if (sk && sk != nil) {
        Fn<SkScriptCtl_t>(rva::SkScriptControl)(sk, 1);
        Log("[fantoche] criado: SimObject %p, ator %p, IA em controle por script.", obj, sk);
    } else {
        Log("[fantoche] criado: SimObject %p, mas sem ator Skookum (a IA continua ligada).", obj);
    }
    SetStatus("fantoche no mundo");
}

void Mover()
{
    alignas(16) float m[16];
    if (s_espelhar) {
        uintptr_t player = reinterpret_cast<uintptr_t>(game::LocalPlayer());
        if (!player || !LerMatriz(player, m)) return;
        m[12] += m[0] * 1.5f; m[13] += m[1] * 1.5f; m[14] += m[2] * 1.5f;
        Teleportar(s_obj, m);
        return;
    }
    // sentado: o banco do veiculo leva o boneco; so a pose vem da rede (antes ela parava e o fantoche ficava
    // em pe em cima da moto, com a ultima pose de antes de subir)
    MoverPelaRede(!veiculo::FantocheSentado());
}

// Testes: teleporte do jogador local pedido pelo console (thread do Present -> thread do jogo).
std::mutex s_moverMtx;
bool       s_moverPedido = false;
float      s_moverD[3] = {};

void MoverJogadorAgora()
{
    float d[3];
    {
        std::lock_guard<std::mutex> lk(s_moverMtx);
        if (!s_moverPedido) return;
        s_moverPedido = false;
        memcpy(d, s_moverD, sizeof(d));
    }
    uintptr_t player = reinterpret_cast<uintptr_t>(game::LocalPlayer());
    alignas(16) float m[16];
    if (!player || !LerMatriz(player, m)) { Log("[teste] mover: sem jogador."); return; }
    m[12] += d[0]; m[13] += d[1]; m[14] += d[2];
    bool ok = Teleportar(player, m);
    Log("[teste] jogador teleportado para %.2f %.2f %.2f%s.", m[12], m[13], m[14], ok ? "" : " (FALHOU)");
}

// Testes: publica o estado do fantoche (4 vezes por segundo).
void PublicarParaTeste()
{
    static DWORD ult = 0;
    DWORD agora = GetTickCount();
    if (agora - ult < 250) return;
    ult = agora;
    teste::Fantoche f;
    f.existe = s_estado != Estado::Nada;
    f.vivo = s_estado == Estado::Vivo;
    strncpy_s(f.status, s_status, _TRUNCATE);
    alignas(16) float m[16];
    if (f.vivo && LerMatriz(s_obj, m)) { f.temPos = true; f.pos[0] = m[12]; f.pos[1] = m[13]; f.pos[2] = m[14]; }
    f.posesRede = s_posesRede.load();
    f.estadosRx = s_estadosRx.load();
    f.avaliacoes = s_avaliacoes.load();
    f.capturas = s_poseSeq.load() / 2;
    auto altura = [](const float* p, int n) { float lo = 1e9f, hi = -1e9f; for (int i = 0; i < n; ++i) { float z = p[i * 12 + 2]; lo = z < lo ? z : lo; hi = z > hi ? z : hi; } return n > 0 ? hi - lo : 0.0f; };
    { alignas(16) static float loc[kMaxOssos * 12]; int n = LerPoseLocal(loc); f.alturaLocal = altura(loc, n); }
    if (s_poseRedeN > 0) f.alturaRede = altura(s_poseRede[s_poseRedeIdx.load()], s_poseRedeN);
    f.alturaAntes = s_altAntes.load();
    {   // a pose que ficou no fantoche agora (depois do quadro): se for a de antes, algo do jogo sobrescreveu a nossa
        uintptr_t cr = s_crFantoche, pose = 0, dados = 0; int n = 0;
        if (cr && Rd(cr + off::Creature_HavokPose, pose) && pose && Rd(pose + off::Pose_ModelData, dados) && dados &&
            Rd(pose + off::Pose_ModelSize, n) && n > 0 && n <= kMaxOssos) {
            alignas(16) static float tmp[kMaxOssos * 12];
            __try { memcpy(tmp, reinterpret_cast<void*>(dados), static_cast<size_t>(n) * 48); f.alturaFant = altura(tmp, n); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }
    }
    teste::PublicarFantoche(f);
}

void Protegido(void (*f)(), const char* nome)
{
    __try { f(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n = 0;
        if (n++ < 10) Log("[%s] ERRO: excecao 0x%08X no update (o fantoche continua).", nome, GetExceptionCode());
    }
}

void Atualizar()
{
    if (s_estado != Estado::Vivo) s_crFantoche = 0;
    s_crFantocheVisto = s_estado == Estado::Vivo ? CreatureDe(s_obj) : 0;
    // A pose do jogador e capturada sempre (espelhar e rede usam).
    s_crJogador = CreatureDe(reinterpret_cast<uintptr_t>(game::LocalPlayer()));

    // Rede: monta o que vamos mandar; cria o fantoche sozinho quando o amigo aparece e apaga quando ele sai.
    const net::RemoteInfo r = net::Remote();
    if (r.connected) {
        MontarSaida();
        if (!s_autoFeito && r.hasPos && s_estado == Estado::Nada && game::LocalPlayer()) {
            s_autoFeito = true;
            s_autoCriado = true;
            Log("[fantoche] o amigo esta no mapa: criando o fantoche dele.");
            s_pedido = 1;
        }
    } else if (s_autoFeito) {
        s_autoFeito = false;
        LimparRecebidos();
        if (s_autoCriado && s_estado != Estado::Nada) ApagarAgora("o amigo desconectou");
        s_autoCriado = false;
    }

    int ped = s_pedido.exchange(0);
    if (ped == 2 && s_estado != Estado::Nada) ApagarAgora("pedido");
    if (ped == 5) {
        bool autoC = s_autoCriado;
        if (s_estado != Estado::Nada) ApagarAgora("refazer: o jogo nao aceita mais o fantoche");
        s_autoCriado = autoC;
        if (s_estado == Estado::Nada) ComecarCarga();
    }
    if (ped == 1) {
        if (s_estado == Estado::Nada) ComecarCarga();
        else Log("[fantoche] ja existe (%s).", s_status);
    }
    switch (s_estado) {
    case Estado::Carregando: TerminarCarga(); break;
    case Estado::Vivo:
        if (!FantocheValido()) {
            if (s_propSet) { Fn<OrmFn_t>(rva::ORM_Release)(Orm(), s_propSet); s_propSet = nullptr; }
            s_estado = Estado::Nada; s_obj = 0;
            SetStatus("sem fantoche");
            if (s_autoCriado) {
                // Criado pela conexao: cria de novo sozinho quando o jogador voltar ao mapa.
                s_autoCriado = false;
                s_autoFeito = false;
                Log("[fantoche] sumiu (carregamento ou o jogo apagou); volta sozinho quando voce estiver no mapa.");
            } else {
                Log("[fantoche] sumiu (carregamento ou o jogo apagou). Use 'fantoche' para criar de novo.");
            }
            break;
        }
        if (ped == 3) s_vestirEm = GetTickCount();
        if (ped == 4) s_diagEm = GetTickCount();
        if (s_diagEm && static_cast<int>(GetTickCount() - s_diagEm) >= 0) {
            s_diagEm = 0;
            DiagRoupas("jogador", reinterpret_cast<uintptr_t>(game::LocalPlayer()));
            DiagRoupas("fantoche", s_obj);
        }
        if (s_vestirEm && static_cast<int>(GetTickCount() - s_vestirEm) >= 0) { s_vestirEm = 0; VestirComoJogador(); }
        if (s_espelhar) { s_fonteRede = false; s_crFantoche = CreatureDe(s_obj); }
        npc::AnimacaoCheia(s_obj);   // o boneco do amigo anima todo quadro, mesmo fora da camera deste jogo
        Mover();
        break;
    default: break;
    }
    MoverJogadorAgora();
    PublicarParaTeste();
    // Cada parte com a sua protecao: uma excecao nos veiculos (ou em outra parte) nao pode esquecer o fantoche.
    Protegido(npc::Atualizar, "npc");
    Protegido(obj::Atualizar, "obj");
    Protegido(combate::Atualizar, "combate");
    Protegido(mundo::Atualizar, "mundo");
    Protegido(veiculo::Atualizar, "veiculo");
    Protegido(marcador::Atualizar, "marcador");
    Protegido(menu::Atualizar, "menu");
}

__int64 __fastcall hkInGameUpdate(void* self, float dt)
{
    __int64 r = oInGameUpdate(self, dt);
    __try { Atualizar(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n = 0;
        if (n++ < 5) Log("[fantoche] ERRO: excecao 0x%08X no update; fantoche esquecido.", GetExceptionCode());
        s_estado = Estado::Nada; s_obj = 0; s_propSet = nullptr;
        s_crFantoche = 0; s_crJogador = 0;
        SetStatus("erro (ver log)");
    }
    return r;
}

} // namespace

namespace fantoche {

bool Install()
{
    if (!game::IsKnownBuild()) { Log("[fantoche] build desconhecido: fantoche desligado."); return false; }
    void* t = reinterpret_cast<void*>(game::Base() + rva::InGame_Update);
    if (MH_CreateHook(t, &hkInGameUpdate, reinterpret_cast<void**>(&oInGameUpdate)) != MH_OK || MH_EnableHook(t) != MH_OK) {
        Log("[fantoche] falha ao instalar o hook do update.");
        return false;
    }
    void* d = reinterpret_cast<void*>(game::Base() + rva::Creature_ApplyDrivers);
    if (MH_CreateHook(d, &hkApplyDrivers, reinterpret_cast<void**>(&oApplyDrivers)) != MH_OK || MH_EnableHook(d) != MH_OK)
        Log("[fantoche] falha ao instalar o hook da pose (sem animacao).");
    Log("[fantoche] pronto. Console: fantoche | fantoche apagar | fantoche espelhar.");
    return true;
}

void Criar() { s_pedido = 1; }
void Apagar() { s_pedido = 2; }
void Refazer() { s_pedido = 5; }
void Vestir() { s_pedido = 3; }
void Diag() { s_pedido = 4; }
void Espelhar(bool ligar)
{
    s_espelhar = ligar;
    Log("[fantoche] espelhar o jogador local: %s.", ligar ? "ligado" : "desligado");
}
const char* Status() { return s_status; }

void MoverJogador(float dx, float dy, float dz)
{
    std::lock_guard<std::mutex> lk(s_moverMtx);
    s_moverD[0] = dx; s_moverD[1] = dy; s_moverD[2] = dz;
    s_moverPedido = true;
}

size_t MontarEstado(void* buf, size_t cap)
{
    std::lock_guard<std::mutex> lk(s_saidaMtx);
    if (!s_saidaLen || s_saidaLen > cap || GetTickCount() - s_saidaTick > 500) return 0;
    memcpy(buf, s_saida, s_saidaLen);
    return s_saidaLen;
}

void ReceberEstado(const void* data, size_t len)
{
    if (len < sizeof(proto::PktState)) return;
    proto::PktState h;
    memcpy(&h, data, sizeof(h));
    int n = (h.flags & proto::ST_POSE) ? h.nOssos : 0;
    if (n > proto::kMaxOssosRede || len < sizeof(h) + static_cast<size_t>(n) * sizeof(proto::OssoRede)) return;
    const proto::OssoRede* o = reinterpret_cast<const proto::OssoRede*>(static_cast<const uint8_t*>(data) + sizeof(h));
    DWORD agora = GetTickCount();

    std::lock_guard<std::mutex> lk(s_rxMtx);
    if (s_ultimoSeq && h.seq <= s_ultimoSeq) return;     // pacote velho ou repetido
    s_ultimoSeq = h.seq;
    float amostra = static_cast<float>(agora) - static_cast<float>(h.timeMs);
    if (!s_temOffset || amostra < s_offset) { s_offset = amostra; s_temOffset = true; }
    else s_offset += (amostra - s_offset) * 0.01f;       // sobe devagar se a latencia aumentar
    if (s_snapN == kSnaps) { memmove(&s_snaps[0], &s_snaps[1], sizeof(Snap) * (kSnaps - 1)); --s_snapN; }
    Snap& sn = s_snaps[s_snapN];
    sn.seq = h.seq; sn.t = h.timeMs; sn.flags = h.flags; sn.n = n;
    sn.pos[0] = h.x; sn.pos[1] = h.y; sn.pos[2] = h.z;
    proto::UnpackQuat(h.rot, sn.rot);
    for (int j = 0; j < n; ++j) {
        sn.osso[j][0] = o[j].t[0] / 1000.0f; sn.osso[j][1] = o[j].t[1] / 1000.0f; sn.osso[j][2] = o[j].t[2] / 1000.0f;
        proto::UnpackQuat(o[j].rot, sn.osso[j] + 3);
    }
    // Mantem a ordem por tempo (o canal ja e sequenciado, mas o relogio do amigo pode pular).
    if (s_snapN > 0 && sn.t < s_snaps[s_snapN - 1].t) { s_snapN = 0; s_snaps[0] = sn; }
    ++s_snapN;
    s_ultimoRx = agora;
    s_estadosRx.fetch_add(1);
    static bool primeiro = true;
    if (primeiro) { primeiro = false; Log("[fantoche] rede: recebendo o estado do amigo (%d ossos, %u bytes).", n, static_cast<unsigned>(len)); }
}

void AmigoConectou(const char* nome)
{
    LimparRecebidos();
    s_eco = nome && !_stricmp(nome, "eco");
    if (s_eco) Log("[fantoche] teste solo (eco): o fantoche vai repetir voce, vindo pela rede, 1,5 m ao lado.");
}


namespace util {
uint32_t  Hash32(const char* s) { return ::Hash32(s); }
bool      LerMatriz(uintptr_t obj, float m[16]) { return ::LerMatriz(obj, m); }
bool      Teleportar(uintptr_t obj, const float m[16]) { return ::Teleportar(obj, m); }
uintptr_t CreatureDe(uintptr_t obj) { return ::CreatureDe(obj); }
uint32_t  Uid(uintptr_t obj) { uint32_t u = 0; Rd(obj + off::SimObject_UID, u); return u; }
bool      NomeE(uintptr_t obj, uint32_t nomeSym) { uint32_t n = 0; return obj && Rd(obj + off::SimObject_Name, n) && n == nomeSym; }
void*     PropSet(uint32_t sym) { return sym ? Fn<GetPropSet_t>(rva::GetPropSet)(&sym) : nullptr; }
void      PreCarregar(void* ps) { Fn<OrmFn_t>(rva::ORM_PreLoad)(Orm(), ps); }
bool      Carregado(void* ps) { return Fn<OrmIsLoaded_t>(rva::ORM_IsLoaded)(Orm(), ps); }
void      Soltar(void* ps) { if (ps) Fn<OrmFn_t>(rva::ORM_Release)(Orm(), ps); }
uintptr_t Criar(uint32_t* nomeSym, void* ps, const float m[16])
{
    alignas(16) float mm[16];
    memcpy(mm, m, sizeof(mm));
    void* obj = Fn<SpawnObject_t>(rva::SpawnObject)(nomeSym, ps, mm, 0 /*Mission*/, 0, nullptr);
    if (!obj) return 0;
    void* sk = Fn<SkFromSim_t>(rva::SkFromSimObj)(obj);
    void* nil = nullptr;
    Rd(game::Base() + rva::SkNil, nil);
    if (sk && sk != nil) Fn<SkScriptCtl_t>(rva::SkScriptControl)(sk, 1);
    return reinterpret_cast<uintptr_t>(obj);
}
void      Destruir(uintptr_t obj)
{
    if (!obj) return;
    Fn<QueueDestroy_t>(rva::QueueDestroy)(reinterpret_cast<void*>(game::Base() + rva::Simulation), reinterpret_cast<void*>(obj));
    s_ultimaDestruicao = GetTickCount64();
}
uint64_t  UltimaDestruicao() { return s_ultimaDestruicao; }
int       LerPose(uintptr_t cr, float* out, int max)
{
    uintptr_t pose = 0, dados = 0; int n = 0;
    if (!cr || !Rd(cr + off::Creature_HavokPose, pose) || !pose) return 0;
    Rd(pose + off::Pose_ModelData, dados); Rd(pose + off::Pose_ModelSize, n);
    if (!dados || n <= 0 || n > max) return 0;
    __try { memcpy(out, reinterpret_cast<void*>(dados), static_cast<size_t>(n) * 48); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return n;
}
bool      EscreverPose(uintptr_t cr, const float* src, int n)
{
    uintptr_t pose = 0; int nF = 0;
    if (n <= 0 || !Rd(cr + off::Creature_HavokPose, pose) || !pose) return false;
    Rd(pose + off::Pose_ModelSize, nF);
    if (nF != n) return false;
    void* arr = Fn<AccessModel_t>(rva::Pose_AccessModel)(reinterpret_cast<void*>(pose));
    float* dst = arr ? *reinterpret_cast<float**>(arr) : nullptr;
    if (!dst) return false;
    for (int i = 0; i < n; ++i) {
        memcpy(dst + i * 12, src + i * 12, 12);
        memcpy(dst + i * 12 + 4, src + i * 12 + 4, 16);
    }
    return true;
}
uintptr_t ObjFantoche() { return s_estado == Estado::Vivo ? s_obj : 0; }
} // namespace util

} // namespace fantoche
