// Fase 2: NPCs do host no jogo do convidado. Ver npc.h e docs/MODLOG.md ("Fase 2").
#include "npc.h"
#include "common.h"
#include "game.h"
#include "net.h"
#include "proto.h"
#include "fantoche.h"
#include "teste.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

namespace {

using namespace fantoche::util;

// Conferidos no IDA do DE (PedSpawnManager do SDK SDmodding; os globais nao mudaram de lugar).
namespace rva {
constexpr uintptr_t PedMgr_Instance     = 0x23DC610; // UFG::PedSpawnManager*
constexpr uintptr_t AmbientEnableHelper = 0x413870;  // PedSpawning_AmbientPedEnableHelper(bool): false = ReInitAmbient + ResetSpawnZones
constexpr uintptr_t AmbientSpawnEnable  = 0x207AE69; // bool msAmbientSpawningEnable
constexpr uintptr_t AmbientEnableLocked = 0x23DE418; // bool sAmbientPedEnableLocked (o helper nao faz nada se true)
constexpr uintptr_t ParaInativo         = 0x408A40;  // PedSpawnManager::ChangeStatusToInactive(this, PedSpawningInfo&): destroi o pedestre
constexpr uintptr_t QuadroAtual         = 0x235C0BC; // contador de quadros que o gerenciador grava em mStatusChangedFrame
}
namespace off {
constexpr uintptr_t Mgr_AmbientPed    = 0x30;    // PedSpawningInfo[260] (0x338 cada); scripted logo depois (+0x34510)
constexpr uintptr_t Info_Size         = 0x338;
constexpr int       Mgr_NumAmbient    = 260;
constexpr uintptr_t Info_ActiveStatus = 0xA8;    // 1 = Active (>= 2 usa o proxy de baixo custo)
constexpr uintptr_t Info_SimObject    = 0xC0;    // qSafePointerWithCallbacks<SimObjectCharacter>.m_pPointer
constexpr uintptr_t Info_PropSet      = 0x284;   // qSymbol mPropSetSymbol
constexpr uintptr_t Info_Archetype    = 0x288;   // qSymbol mArchetypePropSetSymbol
constexpr uintptr_t Info_MudouQuadro  = 0x334;   // u32 mStatusChangedFrame (no maximo uma troca de estado por quadro)
// Conferidos com os tipos do IDA do DE (25/11).
constexpr uintptr_t SimObject_Comps   = 0x68;    // tabela de componentes, 16 bytes por entrada (ponteiro no inicio)
constexpr uintptr_t Hp_Invulneravel   = 0x75;    // HealthComponent::m_bIsInvulnerable
constexpr uintptr_t Lod_Flags         = 0x138;   // AnimationLODComponent: bit0 mForceHighLOD (bit3 mRagdollLock)
constexpr uintptr_t Occ_Veiculo       = 0x70;    // CharacterOccupantComponent::mCurrentVOC.m_pSimComponent
constexpr uintptr_t Src_Instancia     = 0x110;   // StreamedResourceComponent: TrueCrowdSet::Instance (0x118 bytes)
constexpr uintptr_t Inst_Partes       = 0x08;    // Instance::mNumParts
constexpr uintptr_t Inst_Morph        = 0x0C;    // Instance::mMorphWeights[2]
constexpr uintptr_t Inst_Peca         = 0x18;    // Instance::mPart[16] (modelo u32, textura u32, qColour*)
constexpr uintptr_t Set_Chave         = 0x10;    // TrueCrowdSet::mKey (16 bytes); +0x00 e o qNode da lista do banco
constexpr uintptr_t Set_Arquivo       = 0x20;    // mResourceFilename
constexpr uintptr_t Set_Entidade      = 0x24;    // mEntityIndex
constexpr uintptr_t Set_Arquivos      = 0x30;    // qArray<TrueCrowdModel*> mFiles[16] (u32 tamanho, u32 cap, ptr)
constexpr uintptr_t Rag_Peso          = 0x80;    // RagdollComponent::mRagDollWeight
}
// Indices na tabela de componentes do personagem (enum Character_* / CVBase_* do SDK; RagdollComponent::Acquire usa 42).
namespace comp {
constexpr int Health = 6, Recursos = 10, AnimLod = 13, Ragdoll = 42, Ocupante = 44;
}
namespace rva2 {
constexpr uintptr_t SRC_Unload       = 0x43FBB0;  // StreamedResourceComponent::vf10 (o mesmo do fantoche)
constexpr uintptr_t SRC_SetSignature = 0x443410;  // StreamedResourceComponent::SetResourceSignature(this, Instance*)
constexpr uintptr_t Ragdoll_Release  = 0x472BE0;  // RagdollComponent::Release(SimObject*, bool forcar) (estatica; conferida no IDA)
}

using Helper_t = void(__fastcall*)(bool);

template <typename T>
bool Rd(uintptr_t a, T& out)
{
    __try { out = *reinterpret_cast<T*>(a); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

constexpr int kMaxOssos = proto::kMaxOssosRede;

uintptr_t Comp(uintptr_t obj, int idx)
{
    uintptr_t comps = 0, c = 0;
    if (!obj || !Rd(obj + off::SimObject_Comps, comps) || !comps) return 0;
    Rd(comps + static_cast<uintptr_t>(idx) * 16, c);
    return c;
}

// Motorista ou passageiro: o carro do host nao existe no convidado (etapa 8). Mandar o NPC fazia ele aparecer
// sentado no ar ("dentro de um carro invisivel").
bool NoVeiculo(uintptr_t obj)
{
    uintptr_t occ = Comp(obj, comp::Ocupante), voc = 0;
    return occ && Rd(occ + off::Occ_Veiculo, voc) && voc;
}

// ------------------------------------------------------------ juntos ou separados (os dois lados calculam igual)
std::atomic<bool> s_separados{false};
bool s_regiaoLigada = true;   // console "npcs regiao 0": sempre juntos (comportamento antigo)
float s_separaM = proto::kSeparaM, s_juntaM = proto::kJuntaM;   // console "npcs regiao dist <separa> <junta>" (testes)
float s_distAmigo = -1;

bool AtualizarSeparacao(bool conectado)
{
    if (!conectado || !s_regiaoLigada || teste::Quebrado(teste::Q_REGIAO)) {
        s_distAmigo = -1;
        if (s_separados.exchange(false)) Log("[npc] juntos de novo (conexao ou regiao desligada).");
        return false;
    }
    Vec3 eu{};
    const net::RemoteInfo r = net::Remote();
    if (!r.hasPos || !game::LocalPlayerPos(eu)) return s_separados.load();
    float dx = r.pos.x - eu.x, dy = r.pos.y - eu.y, dz = r.pos.z - eu.z;
    float d = sqrtf(dx * dx + dy * dy + dz * dz);
    s_distAmigo = d;
    if (!s_separados.load() && d > s_separaM) {
        s_separados = true;
        Log("[npc] separados (%.0f m): cada jogo simula os NPCs em volta do proprio jogador.", d);
    } else if (s_separados.load() && d < s_juntaM) {
        s_separados = false;
        Log("[npc] juntos (%.0f m): o host volta a mandar os NPCs.", d);
    }
    return s_separados.load();
}

// Corpo "esticado": a caixa que envolve todos os ossos (pose em espaco de modelo) fica grande demais.
// Mede a diagonal da caixa, que nao depende de onde o corpo caiu em relacao a raiz.
float TamanhoCorpo(const float* pose, int n)
{
    if (n <= 0) return 0;
    float lo[3] = { pose[0], pose[1], pose[2] }, hi[3] = { pose[0], pose[1], pose[2] };
    for (int i = 1; i < n; ++i) {
        const float* p = pose + i * 12;
        for (int k = 0; k < 3; ++k) { if (p[k] < lo[k]) lo[k] = p[k]; if (p[k] > hi[k]) hi[k] = p[k]; }
    }
    float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    return sqrtf(dx * dx + dy * dy + dz * dz);
}
constexpr float kEsticadoM = 3.0f;   // em pe ~1,9 m; deitado com os bracos abertos ~2,4 m
std::atomic<uint32_t> s_esticadosHost{0}, s_esticadosBoneco{0};

// ------------------------------------------------------------ matematica (igual ao fantoche.cpp)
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

void MisturarQuat(const float* a, const float* b, float k, float* out)
{
    float d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    float sb = d < 0 ? -k : k, sa = 1 - k, n = 0;
    for (int i = 0; i < 4; ++i) { out[i] = a[i] * sa + b[i] * sb; n += out[i] * out[i]; }
    n = n > 1e-12f ? 1.0f / sqrtf(n) : 1.0f;
    for (int i = 0; i < 4; ++i) out[i] *= n;
}

float Dist2(const float* p, const Vec3& v)
{
    float dx = p[0] - v.x, dy = p[1] - v.y, dz = p[2] - v.z;
    return dx * dx + dy * dy + dz * dz;
}

// ------------------------------------------------------------ pedestres deste jogo
bool s_forcarSemPedestres = false;  // console: "npcs pedestres 0"
bool s_desligamos = false;          // fomos nos que desligamos (religar ao sair)

void ChamarHelper(bool ligar)
{
    uint8_t* trava = reinterpret_cast<uint8_t*>(game::Base() + rva::AmbientEnableLocked);
    uint8_t antes = *trava;
    *trava = 0;  // missoes travam o liga/desliga; aqui a gente passa por cima e devolve como estava
    reinterpret_cast<Helper_t>(game::Base() + rva::AmbientEnableHelper)(ligar);
    *trava = antes;
}

// Desligar o spawn nao tira os pedestres que ja existem: o jogo leva 20 a 40 s para eles sumirem. Quando os
// jogadores se juntam de novo, o convidado ficava com os pedestres dele ao lado dos bonecos do host (gente a mais).
// Faz o mesmo que o gerenciador faz com o pedestre "pior" de cada quadro (CheckActiveStatusOfPeds, DE 0x408B30):
// ChangeStatusToInactive e grava o quadro atual. O jogo tira um por quadro; aqui no maximo 3, para nao travar.
using ParaInativo_t = void(__fastcall*)(uintptr_t mgr, uintptr_t info);
uint32_t s_pedestresApagados = 0;
void ApagarPedestresProprios()
{
    uintptr_t mgr = 0;
    uint32_t quadro = 0;
    if (!Rd(game::Base() + rva::PedMgr_Instance, mgr) || !mgr || !Rd(game::Base() + rva::QuadroAtual, quadro)) return;
    int n = 0;
    for (int i = 0; i < off::Mgr_NumAmbient && n < 3; ++i) {
        uintptr_t info = mgr + off::Mgr_AmbientPed + i * off::Info_Size, obj = 0;
        uint32_t mudou = 0;
        if (!Rd(info + off::Info_SimObject, obj) || !obj || !Rd(info + off::Info_MudouQuadro, mudou) || mudou == quadro) continue;
        reinterpret_cast<ParaInativo_t>(game::Base() + rva::ParaInativo)(mgr, info);
        *reinterpret_cast<uint32_t*>(info + off::Info_MudouQuadro) = quadro;
        ++n;
    }
    if (n) {
        s_pedestresApagados += n;
        if (s_pedestresApagados <= 30 || s_pedestresApagados % 100 < 3)
            Log("[npc] convidado: %d pedestres proprios tirados do mundo (%u no total; os NPCs vem do host).", n, s_pedestresApagados);
    }
}

void CuidarDosPedestres(bool convidado)
{
    const bool querDesligado = s_forcarSemPedestres || convidado;
    uint8_t ligado = 0;
    Rd(game::Base() + rva::AmbientSpawnEnable, ligado);
    if (convidado && !teste::Quebrado(teste::Q_PEDESTRES)) ApagarPedestresProprios();
    if (querDesligado && ligado) {
        ChamarHelper(false);
        if (!s_desligamos)
            Log("[npc] pedestres deste jogo desligados (%s).", convidado ? "convidado: os NPCs vem do host" : "pedido no console");
        s_desligamos = true;
    } else if (!querDesligado && s_desligamos) {
        ChamarHelper(true);
        s_desligamos = false;
        Log("[npc] pedestres deste jogo religados.");
    }
}

// ------------------------------------------------------------ host: coletar e montar os pacotes
std::mutex s_saidaMtx;
std::vector<std::vector<uint8_t>> s_saida;
DWORD    s_ultColeta = 0;
struct Cand;
const Cand* s_hostCand = nullptr;   // ultima coleta (para a foto do sync)
int         s_hostCandN = 0;
uint32_t s_seq = 0;
int      s_ultEnviados = 0, s_ultComPose = 0;

struct Cand { uintptr_t obj; float d2; uint32_t prop, prop2; uint32_t uid; bool envia; };
uint32_t s_enviadosUid[proto::kNpcMax];
int      s_enviadosN = 0;
uint32_t s_tick = 0;

bool JaEnviado(uint32_t uid)
{
    for (int i = 0; i < s_enviadosN; ++i) if (s_enviadosUid[i] == uid) return true;
    return false;
}

// LOD de animacao: o jogo anima cada NPC a cada N quadros conforme a distancia ate o ponto de teste da CAMERA
// do host (AnimationLODComponent, update em sub_140559100; longe = periodo grande). Os NPCs perto do convidado
// e longe da camera do host ficavam em camera lenta ou parados. mForceHighLOD faz o jogo animar todo quadro.
uintptr_t s_lodForcados[proto::kNpcMax];
int       s_lodForcadosN = 0;
uint32_t  s_lodTotal = 0;

void ForcarLod(uintptr_t obj, bool forcar)
{
    uintptr_t lod = Comp(obj, comp::AnimLod);
    uint8_t fl = 0;
    if (!lod || !Rd(lod + off::Lod_Flags, fl)) return;
    uint8_t novo = forcar ? (fl | 1) : (fl & ~1);
    if (novo != fl) __try { *reinterpret_cast<uint8_t*>(lod + off::Lod_Flags) = novo; } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// Chamado com a lista de pedestres ativos desta coleta (ponteiros validos agora). So mexe nos que nos forcamos.
void AtualizarLods(const Cand* c, int nc, bool ligar)
{
    uintptr_t novos[proto::kNpcMax];
    int nn = 0;
    for (int i = 0; i < nc; ++i) {
        bool estava = false;
        for (int j = 0; j < s_lodForcadosN; ++j) if (s_lodForcados[j] == c[i].obj) { estava = true; break; }
        bool quer = ligar && c[i].envia && !teste::Quebrado(teste::Q_LOD);
        if (quer) { ForcarLod(c[i].obj, true); if (nn < proto::kNpcMax) novos[nn++] = c[i].obj; if (!estava) ++s_lodTotal; }
        else if (estava) ForcarLod(c[i].obj, false);
    }
    memcpy(s_lodForcados, novos, sizeof(uintptr_t) * nn);
    s_lodForcadosN = nn;
}

// ------------------------------------------------------------ roupa dos NPCs (TrueCrowd)
// O host sorteia a roupa de cada pedestre (TrueCrowdSet::Instance no StreamedResourceComponent). O boneco do
// convidado nascia do archetype e sorteava outra: terno de um lado, outra roupa do outro.
struct RoupaEnv { uint32_t uid; DWORD t; };
RoupaEnv s_roupaEnv[proto::kNpcMax * 2];
uint32_t s_roupasEnviadas = 0;

bool MontarRoupa(uintptr_t obj, uint32_t uid, std::vector<uint8_t>& b)
{
    uintptr_t src = Comp(obj, comp::Recursos), set = 0;
    uint32_t n = 0;
    if (!src || !Rd(src + off::Src_Instancia, set) || !set || !Rd(src + off::Src_Instancia + off::Inst_Partes, n)) return false;
    if (n == 0 || n > 16) return false;
    b.assign(sizeof(proto::PktNpcRoupa) + n * sizeof(proto::PecaRede), 0);
    proto::PktNpcRoupa* h = reinterpret_cast<proto::PktNpcRoupa*>(b.data());
    h->type = proto::PKT_NPC_ROUPA;
    h->uid = uid;
    h->nPartes = static_cast<uint8_t>(n);
    __try {
        h->arquivo = *reinterpret_cast<uint32_t*>(set + off::Set_Arquivo);
        h->entidade = *reinterpret_cast<uint32_t*>(set + off::Set_Entidade);
        memcpy(h->chave, reinterpret_cast<void*>(set + off::Set_Chave), 16);
        memcpy(h->morph, reinterpret_cast<void*>(src + off::Src_Instancia + off::Inst_Morph), 8);
        proto::PecaRede* p = reinterpret_cast<proto::PecaRede*>(b.data() + sizeof(proto::PktNpcRoupa));
        for (uint32_t i = 0; i < n; ++i) {
            uintptr_t pc = src + off::Src_Instancia + off::Inst_Peca + i * 16;
            p[i].modelo = static_cast<uint16_t>(*reinterpret_cast<uint32_t*>(pc));
            p[i].textura = static_cast<uint16_t>(*reinterpret_cast<uint32_t*>(pc + 4));
            const float* tint = *reinterpret_cast<const float* const*>(pc + 8);
            p[i].temTint = tint ? 1 : 0;
            if (tint) memcpy(p[i].tint, tint, 16);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return true;
}

// Resumo da roupa de um personagem (conjunto + pecas + tons), para os testes compararem host e convidado.
uint32_t HashRoupa(uintptr_t obj)
{
    std::vector<uint8_t> b;
    if (!MontarRoupa(obj, 0, b)) return 0;
    uint32_t h = 2166136261u;
    for (size_t i = offsetof(proto::PktNpcRoupa, arquivo); i < b.size(); ++i) { h ^= b[i]; h *= 16777619u; }
    return h ? h : 1;
}

bool HoraDaRoupa(uint32_t uid, DWORD agora)
{
    RoupaEnv* livre = &s_roupaEnv[0];
    for (auto& e : s_roupaEnv) {
        if (e.uid == uid) {
            if (agora - e.t < static_cast<DWORD>(proto::kNpcRoupaMs)) return false;
            e.t = agora;
            return true;
        }
        if (agora - e.t > agora - livre->t) livre = &e;   // o mais antigo
    }
    livre->uid = uid; livre->t = agora;
    return true;
}

void HostColetar(bool separados)
{
    DWORD agora = GetTickCount();
    if (agora - s_ultColeta < 1000u / proto::kNpcHz) return;
    s_ultColeta = agora;
    ++s_tick;
    uintptr_t mgr = 0;
    Vec3 eu{};
    if (!Rd(game::Base() + rva::PedMgr_Instance, mgr) || !mgr || !game::LocalPlayerPos(eu)) return;
    const net::RemoteInfo r = net::Remote();
    const uintptr_t fantoche = ObjFantoche();
    const float raio2 = proto::kNpcRaio * proto::kNpcRaio;
    // Quem ve os bonecos e o convidado: a distancia que conta e a dele (antes era a menor entre os dois, e os NPCs
    // perto do host roubavam as vagas de animacao).
    const Vec3 centro = r.hasPos ? r.pos : eu;

    static Cand c[off::Mgr_NumAmbient];
    int nc = 0;
    int noCarro = 0;
    for (int i = 0; i < off::Mgr_NumAmbient; ++i) {
        uintptr_t info = mgr + off::Mgr_AmbientPed + i * off::Info_Size;
        uintptr_t obj = 0; int st = 0;
        if (!Rd(info + off::Info_SimObject, obj) || !obj || obj == fantoche) continue;
        if (!Rd(info + off::Info_ActiveStatus, st) || st != 1) continue;
        alignas(16) float m[16];
        if (!LerMatriz(obj, m)) continue;
        float d2 = Dist2(m + 12, centro);
        if (d2 > raio2) continue;
        Cand& k = c[nc++];
        k.obj = obj; k.d2 = d2; k.prop = 0; k.prop2 = 0; k.uid = Uid(obj); k.envia = false;
        if (NoVeiculo(obj)) { k.d2 = 1e30f; ++noCarro; continue; }   // fica na lista (para o LOD voltar ao normal), nao vai
        if (JaEnviado(k.uid)) k.d2 *= 0.5f;   // ~70% mais longe antes de trocar por outro
        Rd(info + off::Info_Archetype, k.prop);
        Rd(info + off::Info_PropSet, k.prop2);
    }
    int n = separados ? 0 : std::min(nc - noCarro, proto::kNpcMax);
    std::partial_sort(c, c + std::min(nc, proto::kNpcMax), c + nc, [](const Cand& a, const Cand& b) { return a.d2 < b.d2; });
    s_enviadosN = 0;
    for (int k = 0; k < n; ++k) { c[k].envia = true; s_enviadosUid[s_enviadosN++] = c[k].uid; }
    s_hostCand = c; s_hostCandN = nc;
    AtualizarLods(c, nc, true);

    std::vector<std::vector<uint8_t>> pacotes;
    pacotes.reserve(n + 4);
    alignas(16) static float pose[256 * 12];
    int comPose = 0;
    for (int k = 0; k < n; ++k) {
        alignas(16) float m[16];
        if (!LerMatriz(c[k].obj, m)) continue;
        int nos = 0;
        // Os mais perto levam a animacao sempre; os outros, 1 pacote a cada kNpcPoseLonge (o convidado repete a
        // ultima pose entre um e outro). Antes os de longe nunca levavam e deslizavam parados pelo chao.
        if (k < proto::kNpcComPose || (s_tick + k) % proto::kNpcPoseLonge == 0) {
            nos = LerPose(CreatureDe(c[k].obj), pose, 256);
            if (nos > kMaxOssos) nos = 0;
            if (nos > 0) {
                float tam = TamanhoCorpo(pose, nos);
                if (tam > kEsticadoM) {
                    uint32_t q = ++s_esticadosHost;
                    if (q <= 5 || q % 100 == 0) Log("[npc] NPC %08X esticado NO HOST (corpo com %.1f m).", c[k].uid, tam);
                }
            }
        }
        std::vector<uint8_t> b(sizeof(proto::PktNpc) + static_cast<size_t>(nos) * sizeof(proto::OssoRede));
        proto::PktNpc* h = reinterpret_cast<proto::PktNpc*>(b.data());
        h->type = proto::PKT_NPC;
        h->seq = ++s_seq;
        h->timeMs = agora;
        h->uid = c[k].uid;
        h->prop = c[k].prop;
        h->prop2 = c[k].prop2;
        h->flags = proto::ST_POS | proto::ST_ROT | (nos > 0 ? proto::ST_POSE : 0);
        h->x = m[12]; h->y = m[13]; h->z = m[14];
        float q[4];
        MatParaQuat(m, q);
        h->rot = proto::PackQuat(q);
        h->nOssos = static_cast<uint8_t>(nos);
        proto::OssoRede* o = reinterpret_cast<proto::OssoRede*>(b.data() + sizeof(proto::PktNpc));
        for (int i = 0; i < nos; ++i) {
            const float* p = pose + i * 12;
            o[i].rot = proto::PackQuat(p + 4);
            o[i].t[0] = proto::PackMm(p[0]); o[i].t[1] = proto::PackMm(p[1]); o[i].t[2] = proto::PackMm(p[2]);
        }
        if (nos > 0) ++comPose;
        pacotes.push_back(std::move(b));
    }
    // Roupa: 1 vez por segundo por NPC (canal sem garantia; se perder, vai de novo no proximo segundo).
    if (!teste::Quebrado(teste::Q_ROUPA)) {
        int roupas = 0;
        for (int k = 0; k < n && roupas < 6; ++k) {
            if (!HoraDaRoupa(c[k].uid, agora)) continue;
            std::vector<uint8_t> b;
            if (!MontarRoupa(c[k].obj, c[k].uid, b)) continue;
            pacotes.push_back(std::move(b));
            ++roupas; ++s_roupasEnviadas;
        }
    }
    if (pacotes.size() && !s_ultEnviados) Log("[npc] host: mandando %d NPCs para o amigo (%d com animacao).", static_cast<int>(pacotes.size()), comPose);
    s_ultEnviados = static_cast<int>(pacotes.size());
    s_ultComPose = comPose;
    if (teste::Quebrado(teste::Q_NPC)) pacotes.clear();   // gemeo mutante: o teste dos NPCs tem que falhar
    std::lock_guard<std::mutex> lk(s_saidaMtx);
    s_saida.swap(pacotes);
}

// ------------------------------------------------------------ convidado: bonecos dos NPCs do host
struct Snap {
    uint32_t seq, t;
    uint8_t  flags;
    float    pos[3], rot[4];
    int      n;
    float    osso[kMaxOssos][7];
};
constexpr int kSnaps = 6;
constexpr int kAtrasoMs = 120;      // um pouco mais que o jogador: os NPCs chegam a 12 Hz
constexpr DWORD kSomeEm = 2000;     // sem pacote ha 2 s: o NPC saiu do alcance (ou sumiu no host)

enum class Ef { Livre, Carregando, Vivo, Falhou };

struct Slot {
    // rede (s_rxMtx)
    uint32_t uid = 0, prop = 0, prop2 = 0;
    Snap     snaps[kSnaps];
    int      snapN = 0;
    uint32_t ultSeq = 0;
    DWORD    ultRx = 0;
    // thread do jogo
    Ef        estado = Ef::Livre;
    uint32_t  uidJogo = 0;          // de qual uid e o boneco atual
    int       tentativa = 0;        // 0 archetype, 1 propset, 2 npcPlayer
    void*     ps = nullptr;
    DWORD     desde = 0;
    uintptr_t obj = 0;
    uint32_t  nome = 0;
    DWORD     vivoDesde = 0;
    // pose (hook)
    std::atomic<uintptr_t> cr{0};
    alignas(16) float pose[2][kMaxOssos * 12];
    std::atomic<int> poseIdx{0}, poseN{0};
    // roupa (rede: s_rxMtx)
    uint32_t           roupaVer = 0;          // muda quando chega uma roupa diferente (0 = nenhuma)
    proto::PktNpcRoupa roupaH{};
    proto::PecaRede    roupaP[16]{};
    // roupa (thread do jogo)
    uint32_t  roupaAplicada = 0;              // roupaVer ja vestida no boneco atual
    DWORD     roupaTentou = 0;
    bool      roupaAvisou = false;
    alignas(16) float tint[16][4]{};          // o qColour* da Instance aponta para ca (vive enquanto o slot existir)
    // esticado (diagnostico)
    bool      esticadoAvisou = false;
};

std::mutex s_rxMtx;
Slot       s_slots[proto::kNpcMax];
float      s_offset = 0;
bool       s_temOffset = false;
std::atomic<int> s_vivos{0};
uint32_t   s_contNome = 0;
int        s_logsCriar = 0;

bool Interpolar(Slot& sl, Snap& out)
{
    std::lock_guard<std::mutex> lk(s_rxMtx);
    if (sl.snapN == 0) return false;
    float alvo = static_cast<float>(GetTickCount()) - s_offset - kAtrasoMs;
    const Snap* a = &sl.snaps[0];
    const Snap* b = nullptr;
    float k = 0;
    if (alvo >= static_cast<float>(sl.snaps[sl.snapN - 1].t)) {
        a = &sl.snaps[sl.snapN - 1];
    } else if (alvo > static_cast<float>(sl.snaps[0].t)) {
        for (int i = 0; i + 1 < sl.snapN; ++i) {
            float t0 = static_cast<float>(sl.snaps[i].t), t1 = static_cast<float>(sl.snaps[i + 1].t);
            if (alvo >= t0 && alvo <= t1) { a = &sl.snaps[i]; b = &sl.snaps[i + 1]; k = t1 > t0 ? (alvo - t0) / (t1 - t0) : 0.0f; break; }
        }
    }
    out = *a;
    if (!b) return true;
    for (int i = 0; i < 3; ++i) out.pos[i] = a->pos[i] + (b->pos[i] - a->pos[i]) * k;
    MisturarQuat(a->rot, b->rot, k, out.rot);
    if (((a->flags & b->flags) & proto::ST_POSE) && a->n == b->n) {
        for (int j = 0; j < a->n; ++j) {
            for (int i = 0; i < 3; ++i) out.osso[j][i] = a->osso[j][i] + (b->osso[j][i] - a->osso[j][i]) * k;
            MisturarQuat(a->osso[j] + 3, b->osso[j] + 3, k, out.osso[j] + 3);
        }
    } else if (k > 0.5f) {
        out.n = b->n;
        out.flags = b->flags;
        memcpy(out.osso, b->osso, sizeof(out.osso));
    }
    return true;
}

void Matriz(const Snap& e, float m[16])
{
    QuatParaMat(e.rot, m);
    m[12] = e.pos[0]; m[13] = e.pos[1]; m[14] = e.pos[2]; m[15] = 1;
}

void ApagarBoneco(Slot& sl, const char* motivo)
{
    if (sl.estado == Ef::Vivo || sl.estado == Ef::Carregando) {
        if (sl.estado == Ef::Vivo) s_vivos.fetch_sub(1);
        sl.cr = 0;
        if (sl.estado == Ef::Vivo && NomeE(sl.obj, sl.nome)) Destruir(sl.obj);
        Soltar(sl.ps);
    }
    (void)motivo;
    sl.estado = Ef::Livre; sl.obj = 0; sl.ps = nullptr; sl.tentativa = 0; sl.uidJogo = 0;
    sl.roupaAplicada = 0; sl.roupaTentou = 0; sl.roupaAvisou = false; sl.esticadoAvisou = false;
}

// ------------------------------------------------------------ convidado: vestir o boneco igual ao NPC do host
std::atomic<uint32_t> s_roupasAplicadas{0}, s_roupasSemSet{0}, s_roupasParecidas{0};

bool SetBate(uintptr_t s, const proto::PktNpcRoupa& h, bool exato)
{
    uint32_t a = 0, e = 0;
    if (!Rd(s + off::Set_Arquivo, a) || !Rd(s + off::Set_Entidade, e) || a != h.arquivo || e != h.entidade) return false;
    if (!exato) return true;
    uint8_t ch[16];
    __try { memcpy(ch, reinterpret_cast<void*>(s + off::Set_Chave), 16); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return memcmp(ch, h.chave, 16) == 0;
}

// O set do NPC do host neste jogo. Os sets conhecidos ficam numa lista (qNode: +0 anterior, +8 proximo) do
// TrueCrowdDataBase; o set do proprio boneco e um no dela, entao da para andar a partir dele.
uintptr_t AcharSet(uintptr_t meuSet, const proto::PktNpcRoupa& h, bool exato)
{
    if (!meuSet) return 0;
    if (SetBate(meuSet, h, exato)) return meuSet;
    uintptr_t s = 0;
    Rd(meuSet + 8, s);
    for (int i = 0; i < 4096 && s && s != meuSet; ++i) {
        if (SetBate(s, h, exato)) return s;
        uintptr_t nx = 0;
        if (!Rd(s + 8, nx)) break;
        s = nx;
    }
    return 0;
}

// Devolve true quando terminou (vestiu, ou nao tem como); false = tentar de novo depois.
bool VestirBoneco(Slot& sl, const proto::PktNpcRoupa& h, const proto::PecaRede* p)
{
    using Fn1_t = void(__fastcall*)(void*);
    using Sig_t = void(__fastcall*)(void*, void*);
    uintptr_t src = Comp(sl.obj, comp::Recursos), meuSet = 0;
    if (!src || !Rd(src + off::Src_Instancia, meuSet) || !meuSet) return false;
    bool exato = true;
    uintptr_t set = AcharSet(meuSet, h, true);
    if (!set) { set = AcharSet(meuSet, h, false); exato = false; }
    if (!set) {
        ++s_roupasSemSet;
        if (!sl.roupaAvisou) {
            sl.roupaAvisou = true;
            Log("[npc] roupa do NPC %08X: o conjunto %08X/%u do host nao existe neste jogo (fica a roupa sorteada aqui).",
                sl.uidJogo, h.arquivo, h.entidade);
        }
        return false;   // pode aparecer depois (outro boneco carrega o conjunto)
    }
    const uint32_t n = h.nPartes;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t tam = 0;
        if (!Rd(set + off::Set_Arquivos + i * 16, tam) || p[i].modelo >= tam) {
            if (!sl.roupaAvisou) {
                sl.roupaAvisou = true;
                Log("[npc] roupa do NPC %08X: peca %u usa o modelo %u, o conjunto daqui tem %u.", sl.uidJogo, i, p[i].modelo, tam);
            }
            return true;
        }
    }
    alignas(16) uint8_t inst[0x118] = {};
    *reinterpret_cast<uintptr_t*>(inst) = set;
    *reinterpret_cast<uint32_t*>(inst + off::Inst_Partes) = n;
    memcpy(inst + off::Inst_Morph, h.morph, 8);
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t* pc = inst + off::Inst_Peca + i * 16;
        *reinterpret_cast<uint32_t*>(pc) = p[i].modelo;
        *reinterpret_cast<uint32_t*>(pc + 4) = p[i].textura;
        float* tint = nullptr;
        if (p[i].temTint) { memcpy(sl.tint[i], p[i].tint, 16); tint = sl.tint[i]; }
        *reinterpret_cast<float**>(pc + 8) = tint;
    }
    // Mesma sequencia do jogo quando ele troca o visual de um personagem (sub_1403E3270): vf10 + SetResourceSignature.
    Fn1_t unload = reinterpret_cast<Fn1_t>(game::Base() + rva2::SRC_Unload);
    Sig_t sig = reinterpret_cast<Sig_t>(game::Base() + rva2::SRC_SetSignature);
    unload(reinterpret_cast<void*>(src));
    sig(reinterpret_cast<void*>(src), inst);
    uint32_t q = ++s_roupasAplicadas;
    if (!exato) ++s_roupasParecidas;
    if (q <= 10 || q % 100 == 0)
        Log("[npc] boneco do NPC %08X vestido igual ao host (%u pecas, conjunto %s).", sl.uidJogo, n, exato ? "igual" : "mesmo arquivo, outra chave");
    return true;
}

bool VestirSeguro(Slot& sl, const proto::PktNpcRoupa& h, const proto::PecaRede* p)
{
    __try { return VestirBoneco(sl, h, p); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n = 0;
        if (n++ < 3) Log("[npc] ERRO: excecao 0x%08X ao vestir o boneco do NPC %08X.", GetExceptionCode(), sl.uidJogo);
        return true;
    }
}

void CuidarDaRoupa(Slot& sl)
{
    const DWORD agora = GetTickCount();
    if (agora - sl.vivoDesde < 400 || agora - sl.roupaTentou < 1500) return;
    proto::PktNpcRoupa h;
    proto::PecaRede p[16];
    uint32_t ver;
    {
        std::lock_guard<std::mutex> lk(s_rxMtx);
        ver = sl.roupaVer;
        if (!ver || ver == sl.roupaAplicada) return;
        h = sl.roupaH;
        memcpy(p, sl.roupaP, sizeof(p));
    }
    sl.roupaTentou = agora;
    if (VestirSeguro(sl, h, p)) sl.roupaAplicada = ver;
}

void ComecarCarga(Slot& sl, uint32_t prop, uint32_t prop2)
{
    static const uint32_t npcPlayer = Hash32("object-physical-character-npcPlayer");
    for (; sl.tentativa < 3; ++sl.tentativa) {
        uint32_t sym = sl.tentativa == 0 ? prop : (sl.tentativa == 1 ? prop2 : npcPlayer);
        void* ps = PropSet(sym);
        if (!ps) continue;
        sl.ps = ps;
        PreCarregar(ps);
        sl.desde = GetTickCount();
        sl.estado = Ef::Carregando;
        return;
    }
    sl.estado = Ef::Falhou;
    Log("[npc] NPC %08X: nenhum modelo serve (tipo %08X / %08X).", sl.uidJogo, prop, prop2);
}

void Invulneravel(uintptr_t obj)
{
    if (uintptr_t hp = Comp(obj, comp::Health))
        __try { *reinterpret_cast<uint8_t*>(hp + off::Hp_Invulneravel) = 1; } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void TerminarCarga(Slot& sl, int idx)
{
    DWORD passou = GetTickCount() - sl.desde;
    if (!Carregado(sl.ps) || passou < 300) {
        if (passou > 10000) {  // nao carregou: tenta o proximo modelo
            Soltar(sl.ps); sl.ps = nullptr; ++sl.tentativa;
            uint32_t p1, p2;
            { std::lock_guard<std::mutex> lk(s_rxMtx); p1 = s_slots[idx].prop; p2 = s_slots[idx].prop2; }
            ComecarCarga(sl, p1, p2);
        }
        return;
    }
    alignas(16) static Snap e;
    alignas(16) float m[16];
    if (!Interpolar(sl, e)) return;
    Matriz(e, m);
    char nome[48];
    sprintf_s(nome, "sdcoop_npc_%d_%u", idx, ++s_contNome);
    sl.nome = Hash32(nome);
    sl.obj = Criar(&sl.nome, sl.ps, m);
    if (!sl.obj) {
        Soltar(sl.ps); sl.ps = nullptr; sl.estado = Ef::Falhou;
        Log("[npc] NPC %08X: SpawnObject falhou.", sl.uidJogo);
        return;
    }
    sl.estado = Ef::Vivo;
    sl.vivoDesde = GetTickCount();
    s_vivos.fetch_add(1);
    // O boneco so mostra o NPC do host: nao pode morrer aqui. Morrendo aqui, o ragdoll local brigava com a pose
    // da rede (corpo esticado). Quem morre e o NPC do host, e a pose dele (com o ragdoll) chega pela rede.
    Invulneravel(sl.obj);
    static const char* via[3] = {"archetype", "propset", "npcPlayer (plano C)"};
    if (s_logsCriar++ < 40) Log("[npc] boneco %d criado para o NPC %08X (modelo via %s).", idx, sl.uidJogo, via[sl.tentativa]);
}

void MoverBoneco(Slot& sl)
{
    if (!NomeE(sl.obj, sl.nome)) {  // o jogo apagou (carregamento): cria de novo no proximo quadro
        s_vivos.fetch_sub(1);
        sl.cr = 0; Soltar(sl.ps);
        sl.estado = Ef::Livre; sl.obj = 0; sl.ps = nullptr; sl.tentativa = 0; sl.uidJogo = 0;
        return;
    }
    alignas(16) static Snap e;
    alignas(16) float m[16];
    if (!Interpolar(sl, e)) { sl.cr = 0; return; }
    Matriz(e, m);
    Teleportar(sl.obj, m);
    CuidarDaRoupa(sl);
    // Ragdoll local ligado no boneco (morte ou queda daqui): a fisica e a pose da rede brigam. Solta a fisica.
    if (uintptr_t rag = Comp(sl.obj, comp::Ragdoll)) {
        float peso = 0;
        if (Rd(rag + off::Rag_Peso, peso) && peso > 0.01f) {
            static int avisos = 0;
            if (avisos++ < 5) Log("[npc] boneco do NPC %08X com ragdoll local (peso %.2f): desligado, quem manda e a pose do host.", sl.uidJogo, peso);
            using Rel_t = void(__fastcall*)(uintptr_t, bool);
            reinterpret_cast<Rel_t>(game::Base() + rva2::Ragdoll_Release)(sl.obj, true);
        }
    }
    if ((e.flags & proto::ST_POSE) && e.n > 0) {
        if (!sl.esticadoAvisou) {
            static float tmp[kMaxOssos * 12];
            for (int j = 0; j < e.n; ++j) { tmp[j * 12] = e.osso[j][0]; tmp[j * 12 + 1] = e.osso[j][1]; tmp[j * 12 + 2] = e.osso[j][2]; }
            float tam = TamanhoCorpo(tmp, e.n);
            if (tam > kEsticadoM) {
                sl.esticadoAvisou = true;
                ++s_esticadosBoneco;
                Log("[npc] pose recebida do NPC %08X esticada (corpo com %.1f m).", sl.uidJogo, tam);
            }
        }
        int idx = sl.poseIdx.load() ^ 1;
        float* d = sl.pose[idx];
        for (int j = 0; j < e.n; ++j) {
            float* b = d + j * 12;
            b[0] = e.osso[j][0]; b[1] = e.osso[j][1]; b[2] = e.osso[j][2]; b[3] = 0;
            memcpy(b + 4, e.osso[j] + 3, 16);
        }
        sl.poseN = e.n;
        sl.poseIdx = idx;
        sl.cr = CreatureDe(sl.obj);
    } else {
        sl.cr = 0;  // longe: so posicao e direcao, o boneco fica com a animacao parada dele
    }
}

void ConvidadoAtualizar()
{
    const DWORD agora = GetTickCount();
    for (int i = 0; i < proto::kNpcMax; ++i) {
        Slot& sl = s_slots[i];
        uint32_t uid, p1, p2;
        bool sumiu;
        {
            std::lock_guard<std::mutex> lk(s_rxMtx);
            uid = sl.uid; p1 = sl.prop; p2 = sl.prop2;
            sumiu = uid && agora - sl.ultRx > kSomeEm;
            if (sumiu) { sl.uid = 0; sl.snapN = 0; sl.ultSeq = 0; uid = 0; }
        }
        // O slot passou para outro NPC (ou ficou livre): tira o boneco antigo.
        if (sl.estado != Ef::Livre && sl.uidJogo != uid) ApagarBoneco(sl, "saiu");
        if (!uid) continue;
        switch (sl.estado) {
        case Ef::Livre:      sl.uidJogo = uid; sl.tentativa = 0; ComecarCarga(sl, p1, p2); break;
        case Ef::Carregando: TerminarCarga(sl, i); break;
        case Ef::Vivo:       MoverBoneco(sl); break;
        default: break;
        }
    }
}

void ApagarTodos()
{
    for (auto& sl : s_slots) if (sl.estado != Ef::Livre) ApagarBoneco(sl, "fim");
    std::lock_guard<std::mutex> lk(s_rxMtx);
    for (auto& sl : s_slots) { sl.uid = 0; sl.snapN = 0; sl.ultSeq = 0; }
    s_temOffset = false;
}

// ------------------------------------------------------------ foto do sync (teste com duas copias)
// A cada 500 ms, conectado: grava em sdcoop_sync_N.csv (pasta do jogo) as posicoes do jogador, do amigo,
// dos NPCs (host) ou dos bonecos e do que chegou (convidado). As duas copias usam o mesmo relogio
// (GetTickCount), entao da para comparar o mesmo instante nos dois arquivos.
bool  s_fotoLigada = true;
DWORD s_ultFoto = 0;

int ContarPedestresAtivos()
{
    uintptr_t mgr = 0;
    if (!Rd(game::Base() + rva::PedMgr_Instance, mgr) || !mgr) return -1;
    int n = 0;
    for (int i = 0; i < off::Mgr_NumAmbient; ++i) {
        uintptr_t info = mgr + off::Mgr_AmbientPed + i * off::Info_Size, obj = 0; int st = 0;
        if (Rd(info + off::Info_SimObject, obj) && obj && Rd(info + off::Info_ActiveStatus, st) && st == 1) ++n;
    }
    return n;
}

void Foto(bool host, bool convidado)
{
    DWORD agora = GetTickCount();
    if (!s_fotoLigada || agora - s_ultFoto < 500) return;
    s_ultFoto = agora;
    std::wstring path = g_modDir + L"\\sdcoop_sync_" + std::to_wstring(g_copia) + L".csv";
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"ab") != 0 || !f) return;
    if (_ftelli64(f) > 8ll * 1024 * 1024) { fclose(f); if (_wfopen_s(&f, path.c_str(), L"wb") != 0 || !f) return; }
    Vec3 eu{};
    if (game::LocalPlayerPos(eu)) fprintf(f, "%lu;P;%.2f;%.2f;%.2f\n", agora, eu.x, eu.y, eu.z);
    const net::RemoteInfo r = net::Remote();
    if (r.hasPos) fprintf(f, "%lu;A;%.2f;%.2f;%.2f\n", agora, r.pos.x, r.pos.y, r.pos.z);
    fprintf(f, "%lu;L;%d\n", agora, ContarPedestresAtivos());
    if (host) {
        for (int i = 0; i < s_hostCandN; ++i) {
            const Cand& k = s_hostCand[i];
            alignas(16) float m[16];
            if (!LerMatriz(k.obj, m)) continue;
            fprintf(f, "%lu;N;%08X;%.2f;%.2f;%.2f;%d\n", agora, k.uid, m[12], m[13], m[14], k.envia ? 1 : 0);
        }
    }
    if (convidado) {
        for (int i = 0; i < proto::kNpcMax; ++i) {
            Slot& sl = s_slots[i];
            uint32_t uid; float rp[3] = {}; DWORD idade = 0;
            {
                std::lock_guard<std::mutex> lk(s_rxMtx);
                uid = sl.uid;
                if (uid && sl.snapN) { memcpy(rp, sl.snaps[sl.snapN - 1].pos, sizeof(rp)); idade = agora - sl.ultRx; }
            }
            if (!uid && sl.estado == Ef::Livre) continue;
            alignas(16) float m[16] = {};
            bool temBoneco = sl.estado == Ef::Vivo && NomeE(sl.obj, sl.nome) && LerMatriz(sl.obj, m);
            fprintf(f, "%lu;B;%d;%08X;%d;%.2f;%.2f;%.2f;%.2f;%.2f;%.2f;%lu;%d\n", agora, i, uid, static_cast<int>(sl.estado),
                    rp[0], rp[1], rp[2], temBoneco ? m[12] : 0.f, temBoneco ? m[13] : 0.f, temBoneco ? m[14] : 0.f,
                    idade, sl.cr.load() ? 1 : 0);
        }
    }
    fclose(f);
}

// Testes: publica os NPCs (host) ou os bonecos (convidado) 4 vezes por segundo.
void PublicarParaTeste(bool host, bool convidado)
{
    static DWORD ult = 0;
    DWORD agora = GetTickCount();
    if (agora - ult < 250) return;
    ult = agora;
    teste::Npcs n;
    n.quandoMs = agora;
    n.host = host; n.convidado = convidado;
    n.pedestresAtivos = ContarPedestresAtivos();
    uint8_t ligado = 1; Rd(game::Base() + rva::AmbientSpawnEnable, ligado);
    n.pedestresLigados = ligado != 0;
    n.enviados = host ? s_ultEnviados : 0;
    n.separados = s_separados.load();
    n.distAmigo = s_distAmigo;
    n.lodForcados = static_cast<uint32_t>(s_lodForcadosN);
    n.roupasEnviadas = s_roupasEnviadas;
    n.roupasAplicadas = s_roupasAplicadas.load();
    n.roupasSemSet = s_roupasSemSet.load();
    n.esticadosHost = s_esticadosHost.load(); n.esticadosBoneco = s_esticadosBoneco.load();
    if (host) {
        for (int i = 0; i < s_hostCandN; ++i) {
            const Cand& k = s_hostCand[i];
            alignas(16) float m[16];
            if (!LerMatriz(k.obj, m)) continue;
            n.doHost.push_back({ k.uid, { m[12], m[13], m[14] }, k.envia, k.envia ? HashRoupa(k.obj) : 0u });
        }
    }
    if (convidado) {
        for (int i = 0; i < proto::kNpcMax; ++i) {
            Slot& sl = s_slots[i];
            teste::Boneco b{};
            b.slot = i;
            {
                std::lock_guard<std::mutex> lk(s_rxMtx);
                b.uid = sl.uid;
                if (sl.uid && sl.snapN) { memcpy(b.rx, sl.snaps[sl.snapN - 1].pos, sizeof(b.rx)); b.idadeMs = agora - sl.ultRx; }
            }
            if (!b.uid && sl.estado == Ef::Livre) continue;
            b.estado = static_cast<int>(sl.estado);
            alignas(16) float m[16] = {};
            b.temBoneco = sl.estado == Ef::Vivo && NomeE(sl.obj, sl.nome) && LerMatriz(sl.obj, m);
            if (b.temBoneco) { b.p[0] = m[12]; b.p[1] = m[13]; b.p[2] = m[14]; }
            b.comPose = sl.cr.load() != 0;
            b.roupa = b.temBoneco ? HashRoupa(sl.obj) : 0u;
            b.roupaAplicada = sl.roupaAplicada != 0;
            n.bonecos.push_back(b);
        }
    }
    teste::PublicarNpcs(std::move(n));
}

bool s_eraConvidado = false;
std::atomic<bool> s_refazer{false};
bool s_eraHost = false;

void AtualizarSeguro()
{
    const net::RemoteInfo r = net::Remote();
    const net::Mode modo = net::GetMode();
    const bool temJogador = game::LocalPlayer() != nullptr;
    const bool convidado = r.connected && modo == net::Mode::Client;
    const bool host = r.connected && modo == net::Mode::Host;

    const bool separados = temJogador && AtualizarSeparacao(host || convidado);

    // Separados: o convidado religa os pedestres dele (o host nem carrega aquela parte da cidade).
    if (temJogador) CuidarDosPedestres(convidado && !separados);

    if (host && temJogador) HostColetar(separados);
    else if (s_eraHost) {
        { std::lock_guard<std::mutex> lk(s_saidaMtx); s_saida.clear(); s_ultEnviados = 0; }
        s_lodForcadosN = 0;   // desconectou: os forcados ficam altos ate sumirem (nao da para saber se ainda existem)
    }
    s_eraHost = host;

    if (s_refazer.exchange(false)) ApagarTodos();
    if (convidado && temJogador && !separados) ConvidadoAtualizar();
    else if (s_eraConvidado || s_vivos.load()) ApagarTodos();
    s_eraConvidado = convidado;

    if ((host || convidado) && temJogador) Foto(host, convidado);
    if (temJogador) PublicarParaTeste(host, convidado);
}

} // namespace

namespace npc {

void Atualizar()
{
    if (!game::IsKnownBuild()) return;
    __try { AtualizarSeguro(); }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        static int n = 0;
        if (n++ < 5) Log("[npc] ERRO: excecao 0x%08X no update dos NPCs.", GetExceptionCode());
    }
}

void NaPose(uintptr_t cr)
{
    if (!s_vivos.load()) return;
    for (auto& sl : s_slots) {
        if (sl.cr.load() != cr) continue;
        int n = sl.poseN.load();
        if (!EscreverPose(cr, sl.pose[sl.poseIdx.load()], n)) {
            static int avisos = 0;
            if (avisos++ < 5) Log("[npc] pose: esqueleto do boneco diferente do NPC do host (%d ossos); fica sem animacao.", n);
            sl.cr = 0;
        }
        return;
    }
}

void PegarSaida(std::vector<std::vector<uint8_t>>& out)
{
    std::lock_guard<std::mutex> lk(s_saidaMtx);
    out.swap(s_saida);
    s_saida.clear();
}

void ReceberRoupa(const void* data, size_t len)
{
    if (len < sizeof(proto::PktNpcRoupa) || s_separados.load()) return;
    proto::PktNpcRoupa h;
    memcpy(&h, data, sizeof(h));
    if (!h.uid || h.nPartes == 0 || h.nPartes > 16 || len < sizeof(h) + h.nPartes * sizeof(proto::PecaRede)) return;
    proto::PecaRede p[16] = {};
    memcpy(p, static_cast<const uint8_t*>(data) + sizeof(h), h.nPartes * sizeof(proto::PecaRede));
    std::lock_guard<std::mutex> lk(s_rxMtx);
    for (auto& s : s_slots) {
        if (s.uid != h.uid) continue;
        if (s.roupaVer && memcmp(&s.roupaH, &h, sizeof(h)) == 0 && memcmp(s.roupaP, p, sizeof(p)) == 0) return;   // a mesma
        s.roupaH = h;
        memcpy(s.roupaP, p, sizeof(p));
        static uint32_t ver = 0;
        if (++ver == 0) ver = 1;
        s.roupaVer = ver;
        return;
    }
}

void Receber(const void* data, size_t len)
{
    if (len < sizeof(proto::PktNpc) || s_separados.load()) return;
    proto::PktNpc h;
    memcpy(&h, data, sizeof(h));
    int n = (h.flags & proto::ST_POSE) ? h.nOssos : 0;
    if (!h.uid || n > kMaxOssos || len < sizeof(h) + static_cast<size_t>(n) * sizeof(proto::OssoRede)) return;
    const proto::OssoRede* o = reinterpret_cast<const proto::OssoRede*>(static_cast<const uint8_t*>(data) + sizeof(h));
    DWORD agora = GetTickCount();

    std::lock_guard<std::mutex> lk(s_rxMtx);
    Slot* sl = nullptr;
    for (auto& s : s_slots) if (s.uid == h.uid) { sl = &s; break; }
    if (!sl) {
        for (auto& s : s_slots) if (!s.uid) { sl = &s; break; }
        if (!sl) return;  // cheio
        sl->uid = h.uid; sl->snapN = 0; sl->ultSeq = 0; sl->roupaVer = 0;
        static bool primeiro = true;
        if (primeiro) { primeiro = false; Log("[npc] recebendo NPCs do host (primeiro: %08X, %d ossos).", h.uid, n); }
    }
    if (sl->ultSeq && h.seq <= sl->ultSeq) return;
    sl->ultSeq = h.seq;
    sl->prop = h.prop; sl->prop2 = h.prop2;
    float amostra = static_cast<float>(agora) - static_cast<float>(h.timeMs);
    if (!s_temOffset || amostra < s_offset) { s_offset = amostra; s_temOffset = true; }
    else s_offset += (amostra - s_offset) * 0.01f;
    if (sl->snapN == kSnaps) { memmove(&sl->snaps[0], &sl->snaps[1], sizeof(Snap) * (kSnaps - 1)); --sl->snapN; }
    Snap& sn = sl->snaps[sl->snapN];
    sn.seq = h.seq; sn.t = h.timeMs; sn.flags = h.flags; sn.n = n;
    sn.pos[0] = h.x; sn.pos[1] = h.y; sn.pos[2] = h.z;
    proto::UnpackQuat(h.rot, sn.rot);
    for (int j = 0; j < n; ++j) {
        sn.osso[j][0] = o[j].t[0] / 1000.0f; sn.osso[j][1] = o[j].t[1] / 1000.0f; sn.osso[j][2] = o[j].t[2] / 1000.0f;
        proto::UnpackQuat(o[j].rot, sn.osso[j] + 3);
    }
    // Pacote sem animacao (NPC mais longe, a pose vem 1 a cada kNpcPoseLonge): repete a ultima pose recebida.
    // Sem isso o boneco perdia a pose a cada pacote e voltava a ficar parado.
    if (n == 0 && sl->snapN > 0) {
        const Snap& ant = sl->snaps[sl->snapN - 1];
        if ((ant.flags & proto::ST_POSE) && ant.n > 0 && h.timeMs - ant.t < 1500u) {
            sn.n = ant.n;
            sn.flags |= proto::ST_POSE;
            memcpy(sn.osso, ant.osso, sizeof(float) * 7 * ant.n);
        }
    }
    if (sl->snapN > 0 && sn.t < sl->snaps[sl->snapN - 1].t) { sl->snaps[0] = sn; sl->snapN = 0; }
    ++sl->snapN;
    sl->ultRx = agora;
}

void Status()
{
    uint8_t ligado = 0;
    Rd(game::Base() + rva::AmbientSpawnEnable, ligado);
    Log("[npc] pedestres deste jogo: %s%s. Host mandando: %d NPCs (%d com animacao). Bonecos vivos: %d.",
        ligado ? "ligados" : "desligados", s_desligamos ? " (pelo mod)" : "", s_ultEnviados, s_ultComPose, s_vivos.load());
    Log("[npc] jogadores %s (%.0f m; separa acima de %.0f m, junta abaixo de %.0f m%s). LOD forcado em %d agora (%u no total). "
        "Roupas: %u mandadas, %u vestidas (%u parecidas), %u sem conjunto aqui. Pedestres proprios apagados: %u.",
        s_separados.load() ? "SEPARADOS" : "juntos", s_distAmigo, s_separaM, s_juntaM, s_regiaoLigada ? "" : ", regiao desligada",
        s_lodForcadosN, s_lodTotal, s_roupasEnviadas, s_roupasAplicadas.load(), s_roupasParecidas.load(), s_roupasSemSet.load(), s_pedestresApagados);
    static const char* nomes[] = {"livre", "carregando", "vivo", "falhou"};
    std::lock_guard<std::mutex> lk(s_rxMtx);
    for (int i = 0; i < proto::kNpcMax; ++i) {
        const Slot& sl = s_slots[i];
        if (!sl.uid && sl.estado == Ef::Livre) continue;
        Log("[npc]   %2d: NPC %08X, %s, tipo %08X/%08X, %u ms sem pacote", i, sl.uid, nomes[static_cast<int>(sl.estado)],
            sl.prop, sl.prop2, sl.uid ? static_cast<unsigned>(GetTickCount() - sl.ultRx) : 0u);
    }
}

void RegiaoDist(float separa, float junta)
{
    if (separa <= 0 || junta <= 0 || junta >= separa) { separa = proto::kSeparaM; junta = proto::kJuntaM; }
    s_separaM = separa; s_juntaM = junta;
    Log("[npc] regiao: separa acima de %.1f m, junta abaixo de %.1f m.", separa, junta);
}

void Refazer() { s_refazer = true; Log("[npc] bonecos serao criados de novo."); }

void Regiao(bool ligar)
{
    s_regiaoLigada = ligar;
    Log("[npc] regiao: %s.", ligar ? "ligada (longe = cada jogo simula os proprios NPCs)" : "desligada (sempre juntos)");
}

bool Separados() { return s_separados.load(); }

void AnimacaoCheia(uintptr_t obj) { if (obj && !teste::Quebrado(teste::Q_LOD)) ForcarLod(obj, true); }

void FotoSync(bool ligar)
{
    s_fotoLigada = ligar;
    Log("[npc] foto do sync (sdcoop_sync_%d.csv): %s.", g_copia, ligar ? "ligada" : "desligada");
}

void Pedestres(bool ligar)
{
    s_forcarSemPedestres = !ligar;
    Log("[npc] pedestres deste jogo: %s (aplica no proximo quadro com o jogador no mapa).", ligar ? "liberados" : "desligar");
}

// ------------------------------------------------------------ combate (thread do jogo)
uint32_t UidDoBoneco(uintptr_t obj)
{
    if (!obj) return 0;
    for (auto& sl : s_slots) if (sl.estado == Ef::Vivo && sl.obj == obj) return sl.uidJogo;
    return 0;
}

uintptr_t BonecoDoUid(uint32_t uid)
{
    if (!uid) return 0;
    for (auto& sl : s_slots) if (sl.estado == Ef::Vivo && sl.uidJogo == uid) return sl.obj;
    return 0;
}

uintptr_t BonecoMaisPerto(float maxM)
{
    Vec3 eu{};
    if (!game::LocalPlayerPos(eu)) return 0;
    uintptr_t melhor = 0; float md = maxM * maxM;
    for (auto& sl : s_slots) {
        alignas(16) float m[16];
        if (sl.estado != Ef::Vivo || !sl.obj || !LerMatriz(sl.obj, m)) continue;
        float d = Dist2(m + 12, eu);
        if (d < md) { md = d; melhor = sl.obj; }
    }
    return melhor;
}

namespace {
template <typename F>
uintptr_t ProcurarPedestre(F aceita)
{
    uintptr_t mgr = 0;
    if (!Rd(game::Base() + rva::PedMgr_Instance, mgr) || !mgr) return 0;
    const uintptr_t fantoche = ObjFantoche();
    for (int i = 0; i < off::Mgr_NumAmbient; ++i) {
        uintptr_t info = mgr + off::Mgr_AmbientPed + i * off::Info_Size;
        uintptr_t obj = 0; int st = 0;
        if (!Rd(info + off::Info_SimObject, obj) || !obj || obj == fantoche) continue;
        if (!Rd(info + off::Info_ActiveStatus, st) || st != 1) continue;
        if (aceita(obj)) return obj;
    }
    return 0;
}
} // namespace

uintptr_t NpcDoHost(uint32_t uid)
{
    if (!uid) return 0;
    return ProcurarPedestre([uid](uintptr_t o) { return Uid(o) == uid; });
}

uintptr_t NpcMaisPerto(const float p[3], float maxM)
{
    Vec3 alvo{ p[0], p[1], p[2] };
    uintptr_t melhor = 0; float md = maxM * maxM;
    ProcurarPedestre([&](uintptr_t o) {
        alignas(16) float m[16];
        if (LerMatriz(o, m)) { float d = Dist2(m + 12, alvo); if (d < md) { md = d; melhor = o; } }
        return false;
    });
    return melhor;
}

} // namespace npc
