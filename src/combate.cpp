#include "common.h"
#include "game.h"
#include "net.h"
#include "proto.h"
#include "fantoche.h"
#include "npc.h"
#include "veiculo.h"
#include "teste.h"
#include "combate.h"
#include "MinHook.h"
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <mutex>

using namespace fantoche::util;

namespace {

namespace rva {
constexpr uintptr_t HandleHit    = 0x534680;  // HitReactionComponent::HandleHitReaction(this, const HitRecord&) (SDK 0x534420 + 0x260)
constexpr uintptr_t RecCtor      = 0x517D90;  // HitRecord::HitRecord(this)
constexpr uintptr_t RecDtor      = 0x15D950;  // HitRecord::~HitRecord(this)
constexpr uintptr_t GetComp      = 0x190A60;  // SimObject::GetComponentOfType(this, u32)
constexpr uintptr_t GetCompHK    = 0x52BE30;  // SimObjectGame::GetComponentOfTypeHK(this, u32)
constexpr uintptr_t TypeHealth   = 0x20870B8; // u32: type uid do HealthComponent (preenchido no inicio)
constexpr uintptr_t TypeHitReact = 0x2087150; // u32: type uid do HitReactionComponent
// Estimulos (percepcao da IA). Quando um golpe de corpo a corpo acerta, o jogo (sub_14030D220, logo depois do
// HandleHitReaction) emite MELEE_ATTACK no alvo, MELEE_ATTACK_NEAR_YOU em volta e MELEE_FIGHT_VS_INNOCENT/COMBATANT.
// E isso que faz a vitima revidar ou fugir e os outros pedestres correrem. O golpe do convidado chega no host sem
// a animacao de ataque, entao sem estes estimulos o NPC apanhava e nao reagia.
constexpr uintptr_t EstimuloAlvo = 0x349A20;  // StimulusManager: emitir com alvo (mgr, tipo, StimulusParameters*, produtor, alvo)
constexpr uintptr_t EstimuloArea = 0x349B10;  // StimulusManager: emitir em volta (mgr, tipo, params*, produtor, slot de alvo 0)
constexpr uintptr_t StimMgr      = 0x23B9EE0; // StimulusManager* (qword_1423B9EE0)
constexpr uintptr_t VecZero      = 0x235B290; // qVector3 que o jogo copia para m_StimulusProducerOffset
constexpr uintptr_t Faccao       = 0x35F2C0;  // FactionInterface::GetFaction(this nao usado, SimObject*) -> eFactionClassEnum
constexpr uintptr_t SetFaccao    = 0x54CBC0;  // SimObjectCharacterPropertiesComponent::SetFactionClass(this, eFactionClassEnum)
}
namespace est {
constexpr uint32_t MeleeAttack = 5, MeleeNearYou = 6, FightVsCombatant = 9, FightVsInnocent = 10;  // eSTIMULUS_*
constexpr int FaccaoInocente = 17;   // FACTION_INNOCENT
}
namespace off {
constexpr uintptr_t Comp_SimObject = 0x28;
constexpr uintptr_t Obj_Flags      = 0x4C;
constexpr uintptr_t Obj_Comps      = 0x68;
constexpr uintptr_t Comps_Health   = 0x60;   // personagem (flag 0x4000/0x8000): HealthComponent* direto na tabela
constexpr uintptr_t Comps_HitReact = 0xF0;   // HitReactionComponent*
constexpr uintptr_t Hp_Vida        = 0x54;   // m_fHealth
constexpr uintptr_t Hp_MultNaoJog  = 0x64;   // m_NonPlayerDamageMultiplier (dano de quem nao e o jogador)
constexpr uintptr_t Comps_Targeting = 0x140; // personagem: TargetingSystemBaseComponent* (HandleHitReaction le em +320)
constexpr uintptr_t Ts_Mapa        = 0x60;   // m_pTargetingMap (qArray de u8 em +8: tipo de alvo -> indice)
constexpr uintptr_t Ts_Alvos       = 0x58;   // m_pTargets (56 bytes cada; o SimObject* em +40)
constexpr uintptr_t Comps_Props    = 0x30;   // personagem: SimObjectCharacterPropertiesComponent* (sub_140513F30)
constexpr uintptr_t Props_Tipo     = 0xC0;   // m_eCharacterType
constexpr uintptr_t Props_Faccao   = 0xC8;   // m_eFactionClass (lido por GetFaction em +200)
// HitRecord (0x128, layout do SDK conferido em sub_14030DE10, que preenche o golpe de corpo a corpo)
constexpr uintptr_t R_Tipo = 0x04, R_Dano = 0x08, R_AtkNo = 0x10, R_AtkPtr = 0x20, R_Tempo = 0x28;
constexpr uintptr_t R_Lat = 0x30, R_Alt = 0x34, R_Costas = 0x38, R_Mat = 0x3C, R_Audio = 0x40, R_Intens = 0x44;
constexpr uintptr_t R_Pos = 0x48, R_Dir = 0x54, R_Normal = 0x60, R_Osso = 0xF8, R_Offset = 0xFC;
constexpr size_t    R_Tam = 0x128;
}

using Handle_t  = char(__fastcall*)(void* hrc, void* rec);
using Rec_t     = void*(__fastcall*)(void* rec);
using GetComp_t = void*(__fastcall*)(void* obj, uint32_t type);

Handle_t oHandle = nullptr;

template <typename T>
bool Rd(uintptr_t a, T& out)
{
    __try { out = *reinterpret_cast<T*>(a); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
template <typename F>
F Fn(uintptr_t r) { return reinterpret_cast<F>(game::Base() + r); }

std::mutex s_mtx;
std::vector<std::vector<uint8_t>> s_saida;
std::deque<proto::PktGolpe> s_entrada;

std::atomic<uint32_t> s_golpesEnv{0}, s_golpesRx{0}, s_golpesApl{0}, s_danosEnv{0}, s_danosRx{0}, s_danosApl{0}, s_semAlvo{0}, s_danosIgn{0};
uint32_t s_alvoUid = 0;
float    s_alvoVidaAntes = -1, s_vidaAntesDano = -1;
std::atomic<int> s_testeGolpe{0}, s_testeApanhar{0}, s_testeReacao{0}, s_testeBatida{0};

// Componente de um SimObject pelo mesmo caminho do jogo (personagem: direto na tabela).
uintptr_t Comp(uintptr_t obj, uintptr_t offPersonagem, uintptr_t tipoVar)
{
    uint16_t fl = 0;
    if (!obj || !Rd(obj + off::Obj_Flags, fl)) return 0;
    if (fl & 0xC000) { uintptr_t t = 0, c = 0; if (Rd(obj + off::Obj_Comps, t) && t) Rd(t + offPersonagem, c); return c; }
    uint32_t ty = 0;
    if (!Rd(game::Base() + tipoVar, ty)) return 0;
    bool hk = (fl & 0x3000) != 0;
    return reinterpret_cast<uintptr_t>((hk ? Fn<GetComp_t>(rva::GetCompHK) : Fn<GetComp_t>(rva::GetComp))(reinterpret_cast<void*>(obj), ty));
}
uintptr_t HitReact(uintptr_t obj) { return Comp(obj, off::Comps_HitReact, rva::TypeHitReact); }

// ------------------------------------------------------------ reacao da IA ao convidado (host)
struct ParamsEstimulo { float offset[3]; int32_t emissao; float maxDuracao; float ateVelocidade; };   // StimulusParameters
using EstAlvo_t = void*(__fastcall*)(uintptr_t mgr, uint32_t tipo, ParamsEstimulo* p, uintptr_t produtor, uintptr_t alvo);
using EstArea_t = void*(__fastcall*)(uintptr_t mgr, uint32_t tipo, ParamsEstimulo* p, uintptr_t produtor, uint32_t slot);
using Faccao_t  = int(__fastcall*)(void* nada, uintptr_t obj);
using SetFac_t  = void(__fastcall*)(uintptr_t props, int faccao);
std::atomic<uint32_t> s_estimulos{0};

// O mesmo que o jogo faz quando um golpe acerta (sub_14030D220), com o fantoche do convidado como agressor.
void Estimular(uintptr_t agressor, uintptr_t vitima)
{
    uintptr_t mgr = 0;
    if (!agressor || !vitima || !Rd(game::Base() + rva::StimMgr, mgr) || !mgr) return;
    ParamsEstimulo p{};
    Rd(game::Base() + rva::VecZero, p.offset[0]); Rd(game::Base() + rva::VecZero + 4, p.offset[1]); Rd(game::Base() + rva::VecZero + 8, p.offset[2]);
    p.emissao = 0;            // eSTIMULUS_EMISSION_ONE_OFF
    p.maxDuracao = -1.0f;
    p.ateVelocidade = -1.0f;
    Fn<EstAlvo_t>(rva::EstimuloAlvo)(mgr, est::MeleeAttack, &p, agressor, vitima);
    Fn<EstArea_t>(rva::EstimuloArea)(mgr, est::MeleeNearYou, &p, agressor, 0);
    const int fac = Fn<Faccao_t>(rva::Faccao)(nullptr, vitima);
    Fn<EstArea_t>(rva::EstimuloArea)(mgr, fac == est::FaccaoInocente ? est::FightVsInnocent : est::FightVsCombatant, &p, agressor, 0);
    ++s_estimulos;
}

// Alvo da IA de um personagem (eTargetTypeEnum: 2 ATTACKER, 33 STIMULUS_PRODUCER, 36 LAST_THREAT).
uintptr_t AlvoIa(uintptr_t obj, int tipo)
{
    uint16_t fl = 0;
    uintptr_t t = 0, ts = 0, mapa = 0, alvos = 0, o = 0;
    uint8_t idx = 0;
    if (!obj || !Rd(obj + off::Obj_Flags, fl) || !(fl & 0xC000) || !Rd(obj + off::Obj_Comps, t) || !t) return 0;
    if (!Rd(t + off::Comps_Targeting, ts) || !ts || !Rd(ts + off::Ts_Mapa, mapa) || !mapa) return 0;
    if (!Rd(mapa + 8 + tipo, idx) || !idx || !Rd(ts + off::Ts_Alvos, alvos) || !alvos) return 0;
    Rd(alvos + 56ull * idx + 40, o);
    return o;
}

uintptr_t Props(uintptr_t obj)
{
    uint16_t fl = 0;
    uintptr_t t = 0, c = 0;
    if (!obj || !Rd(obj + off::Obj_Flags, fl) || !(fl & 0xC000) || !Rd(obj + off::Obj_Comps, t) || !t) return 0;
    Rd(t + off::Comps_Props, c);
    return c;
}

// O fantoche nasce de um archetype de NPC (outra faccao). Para os NPCs tratarem o amigo como tratam o jogador
// (quem fica com raiva de quem, quem foge), o fantoche fica com a faccao do jogador local.
int s_faccaoFantocheAntes = -1, s_faccaoJogador = -1;
uintptr_t s_fantocheAlinhado = 0;
void AlinharFaccao()
{
    uintptr_t f = ObjFantoche(), eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
    if (!f || !eu) { s_fantocheAlinhado = 0; return; }
    uintptr_t pf = Props(f), pe = Props(eu);
    int ff = -1, fe = -1;
    if (!pf || !pe || !Rd(pf + off::Props_Faccao, ff) || !Rd(pe + off::Props_Faccao, fe) || fe <= 0) return;
    if (teste::Quebrado(teste::Q_REACAO) || ff == fe) { if (f != s_fantocheAlinhado && ff == fe) s_fantocheAlinhado = f; return; }
    int tf = -1, te = -1;
    Rd(pf + off::Props_Tipo, tf); Rd(pe + off::Props_Tipo, te);
    Fn<SetFac_t>(rva::SetFaccao)(pf, fe);
    if (f != s_fantocheAlinhado) {
        s_fantocheAlinhado = f;
        s_faccaoFantocheAntes = ff; s_faccaoJogador = fe;
        Log("[combate] fantoche com a faccao do jogador (%d -> %d; tipo de personagem fantoche %d, jogador %d).", ff, fe, tf, te);
    }
}
uintptr_t Health(uintptr_t obj)   { return Comp(obj, off::Comps_Health, rva::TypeHealth); }
float Vida(uintptr_t obj) { float v = -1; uintptr_t h = Health(obj); if (h) Rd(h + off::Hp_Vida, v); return v; }

template <typename T> void W(uint8_t* rec, uintptr_t o, const T& v) { memcpy(rec + o, &v, sizeof(T)); }
template <typename T> T    L(const uint8_t* rec, uintptr_t o) { T v; memcpy(&v, rec + o, sizeof(T)); return v; }

// mAttacker e um qSafePointer: liga o no na lista do objeto (obj+8), igual a sub_14030DE10.
void SetAtacante(uint8_t* rec, uintptr_t obj)
{
    uintptr_t no = reinterpret_cast<uintptr_t>(rec + off::R_AtkNo);
    if (L<uintptr_t>(rec, off::R_AtkPtr)) {
        uintptr_t prev = *reinterpret_cast<uintptr_t*>(no), next = *reinterpret_cast<uintptr_t*>(no + 8);
        *reinterpret_cast<uintptr_t*>(prev + 8) = next;
        *reinterpret_cast<uintptr_t*>(next) = prev;
        *reinterpret_cast<uintptr_t*>(no) = no;
        *reinterpret_cast<uintptr_t*>(no + 8) = no;
    }
    W<uintptr_t>(rec, off::R_AtkPtr, obj);
    if (obj) {
        uintptr_t cab = obj + 8, ult = *reinterpret_cast<uintptr_t*>(cab);
        *reinterpret_cast<uintptr_t*>(ult + 8) = no;
        *reinterpret_cast<uintptr_t*>(no) = ult;
        *reinterpret_cast<uintptr_t*>(no + 8) = cab;
        *reinterpret_cast<uintptr_t*>(cab) = no;
    }
}

void Enfileirar(uint8_t kind, uint32_t uid, const uint8_t* rec)
{
    proto::PktGolpe g{};
    g.type = proto::PKT_GOLPE; g.kind = kind; g.uid = uid;
    g.tipo = L<int32_t>(rec, off::R_Tipo); g.dano = L<int32_t>(rec, off::R_Dano);
    g.lateral = L<int32_t>(rec, off::R_Lat); g.altura = L<int32_t>(rec, off::R_Alt); g.costas = rec[off::R_Costas];
    g.material = L<uint32_t>(rec, off::R_Mat); g.audio = L<uint32_t>(rec, off::R_Audio); g.intensidade = L<uint32_t>(rec, off::R_Intens);
    memcpy(g.pos, rec + off::R_Pos, 12); memcpy(g.dir, rec + off::R_Dir, 12); memcpy(g.normal, rec + off::R_Normal, 12);
    g.osso = L<int32_t>(rec, off::R_Osso); memcpy(g.offset, rec + off::R_Offset, 12);
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&g);
    std::lock_guard<std::mutex> lk(s_mtx);
    s_saida.emplace_back(b, b + sizeof(g));
}

// Monta um HitRecord do jogo a partir do pacote (construtor do jogo + campos + atacante).
void MontarRec(uint8_t* rec, const proto::PktGolpe& g, int dano, uintptr_t atacante)
{
    memset(rec, 0, off::R_Tam);
    Fn<Rec_t>(rva::RecCtor)(rec);
    rec[0] = rec[1] = rec[2] = rec[3] = 0;
    W<int32_t>(rec, off::R_Tipo, g.tipo); W<int32_t>(rec, off::R_Dano, dano);
    W<uint64_t>(rec, off::R_Tempo, 0);
    W<int32_t>(rec, off::R_Lat, g.lateral); W<int32_t>(rec, off::R_Alt, g.altura); rec[off::R_Costas] = g.costas;
    W<uint32_t>(rec, off::R_Mat, g.material); W<uint32_t>(rec, off::R_Audio, g.audio); W<uint32_t>(rec, off::R_Intens, g.intensidade);
    memcpy(rec + off::R_Pos, g.pos, 12); memcpy(rec + off::R_Dir, g.dir, 12); memcpy(rec + off::R_Normal, g.normal, 12);
    W<int32_t>(rec, off::R_Osso, g.osso); memcpy(rec + off::R_Offset, g.offset, 12);
    SetAtacante(rec, atacante);
}

bool Conectado() { return net::GetMode() != net::Mode::Off && net::Remote().connected; }

// ------------------------------------------------------------ hook
char __fastcall hkHandle(void* hrcP, void* recP)
{
    if (Conectado()) {
        __try {
            uintptr_t hrc = reinterpret_cast<uintptr_t>(hrcP);
            const uint8_t* rec = static_cast<const uint8_t*>(recP);
            uintptr_t vitima = 0;
            Rd(hrc + off::Comp_SimObject, vitima);
            uintptr_t atacante = L<uintptr_t>(rec, off::R_AtkPtr);
            uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
            if (net::GetMode() == net::Mode::Client) {
                if (uint32_t uid = npc::UidDoBoneco(vitima)) {
                    // Boneco: so mostra o que o host manda. O golpe do jogador vai para o NPC de verdade.
                    if (atacante == eu && eu && !teste::Quebrado(teste::Q_GOLPE)) {
                        Enfileirar(proto::GOLPE_NO_NPC, uid, rec);
                        uint32_t n = ++s_golpesEnv;
                        if (n <= 5 || n % 50 == 0) Log("[combate] golpe no boneco do NPC %08X (tipo %d, dano %d) mandado ao host.",
                                                        uid, L<int32_t>(rec, off::R_Tipo), L<int32_t>(rec, off::R_Dano));
                    }
                    return 0;
                }
            } else if (net::GetMode() == net::Mode::Host) {
                uintptr_t f = ObjFantoche();
                if (f && vitima == f) {
                    // Fantoche: quem apanha e o convidado. Golpe do proprio host nao vale (sem fogo amigo).
                    // So golpe de personagem (NPC) vai. Batida de veiculo, queda e cenario o jogo do convidado
                    // ja decide sozinho; mandar isso matava o convidado (a moto parada batia no fantoche
                    // todo quadro depois de descer: tipo 21, dano 100).
                    uint16_t flA = 0;
                    bool personagem = atacante && Rd(atacante + off::Obj_Flags, flA) && (flA & 0xC000);
                    if (!personagem && atacante != eu && !teste::Quebrado(teste::Q_DANO_VEIC)) {
                        uint32_t n = ++s_danosIgn;
                        if (n <= 3 || n % 200 == 0) Log("[combate] fantoche: dano sem personagem ignorado (atacante %08X flags %04X, tipo %d, dano %d).",
                                                         atacante ? Uid(atacante) : 0, flA, L<int32_t>(rec, off::R_Tipo), L<int32_t>(rec, off::R_Dano));
                    } else if (atacante != eu && !teste::Quebrado(teste::Q_DANO)) {
                        uint32_t uid = atacante ? Uid(atacante) : 0;
                        Enfileirar(proto::GOLPE_NO_CONVIDADO, uid, rec);
                        uint32_t n = ++s_danosEnv;
                        if (n <= 5 || n % 50 == 0) Log("[combate] NPC %08X (flags %04X) bateu no fantoche (tipo %d, dano %d): mandado ao convidado.",
                                                        uid, flA, L<int32_t>(rec, off::R_Tipo), L<int32_t>(rec, off::R_Dano));
                    }
                    return 0;
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            static int n = 0;
            if (n++ < 3) Log("[combate] ERRO: excecao 0x%08X no golpe.", GetExceptionCode());
        }
    }
    return oHandle(hrcP, recP);
}

// ------------------------------------------------------------ aplicar (thread do jogo)
void Aplicar(const proto::PktGolpe& g)
{
    alignas(16) uint8_t rec[off::R_Tam + 16];
    if (g.kind == proto::GOLPE_NO_NPC) {
        if (net::GetMode() != net::Mode::Host) return;
        uintptr_t alvo = npc::NpcDoHost(g.uid);
        uintptr_t hrc = HitReact(alvo), hp = Health(alvo);
        if (!alvo || !hrc) { ++s_semAlvo; return; }
        // O fantoche nao e "o jogador": o jogo multiplicaria o dano por m_NonPlayerDamageMultiplier. Compensa.
        int dano = g.dano;
        float mult = 1.0f;
        if (hp && Rd(hp + off::Hp_MultNaoJog, mult) && mult > 0.05f && mult < 0.999f) dano = static_cast<int>(lroundf(g.dano / mult));
        s_alvoUid = g.uid;
        s_alvoVidaAntes = Vida(alvo);
        MontarRec(rec, g, dano, ObjFantoche());
        oHandle(reinterpret_cast<void*>(hrc), rec);
        Fn<Rec_t>(rva::RecDtor)(rec);
        if (!teste::Quebrado(teste::Q_REACAO)) Estimular(ObjFantoche(), alvo);
        uint32_t n = ++s_golpesApl;
        if (n <= 5 || n % 50 == 0) Log("[combate] golpe do convidado aplicado no NPC %08X (tipo %d, dano %d -> %d, vida %.0f).",
                                        g.uid, g.tipo, g.dano, dano, s_alvoVidaAntes);
    } else if (g.kind == proto::GOLPE_NO_CONVIDADO) {
        if (net::GetMode() != net::Mode::Client) return;
        uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
        uintptr_t hrc = HitReact(eu);
        if (!eu || !hrc) { ++s_semAlvo; return; }
        uintptr_t atacante = npc::BonecoDoUid(g.uid);   // o boneco desse NPC (0 se nao tiver)
        s_vidaAntesDano = Vida(eu);
        MontarRec(rec, g, g.dano, atacante);
        oHandle(reinterpret_cast<void*>(hrc), rec);
        Fn<Rec_t>(rva::RecDtor)(rec);
        uint32_t n = ++s_danosApl;
        if (n <= 5 || n % 50 == 0) Log("[combate] NPC %08X bateu em voce (tipo %d, dano %d, vida %.0f, atacante %s).",
                                        g.uid, g.tipo, g.dano, s_vidaAntesDano, atacante ? "boneco" : "nenhum");
    }
}

// Golpe falso pelo endereco do jogo (passa pelo hook, como um golpe de verdade).
void GolpeFalso(uintptr_t vitima, uintptr_t atacante, int dano, const char* rot)
{
    uintptr_t hrc = HitReact(vitima);
    if (!hrc) { Log("[teste] %s: a vitima nao tem HitReactionComponent.", rot); return; }
    proto::PktGolpe g{};
    g.tipo = 11;   // Heavy (indice em AttackType)
    alignas(16) float m[16];
    if (LerMatriz(vitima, m)) { g.pos[0] = m[12]; g.pos[1] = m[13]; g.pos[2] = m[14] + 1.2f; }
    g.dir[0] = 1;
    g.osso = -1;
    alignas(16) uint8_t rec[off::R_Tam + 16];
    MontarRec(rec, g, dano, atacante);
    Fn<Handle_t>(rva::HandleHit)(reinterpret_cast<void*>(hrc), rec);
    Fn<Rec_t>(rva::RecDtor)(rec);
    Log("[teste] %s: golpe falso (Heavy, dano %d) em %08X.", rot, dano, Uid(vitima));
}

void Testes()
{
    if (int d = s_testeGolpe.exchange(0)) {
        uintptr_t b = npc::BonecoMaisPerto(40.0f);
        uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
        if (!b || !eu) Log("[teste] golpe: nenhum boneco de NPC a menos de 40 m.");
        else GolpeFalso(b, eu, d, "golpe");
    }
    if (int quem = s_testeReacao.exchange(0)) {
        // Comparacao para o teste de reacao: o mesmo golpe + estimulos, com o jogador do host (1) ou o fantoche (2)
        // como agressor, num NPC perto do host que ainda nao apanhou.
        uintptr_t eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
        uintptr_t atk = quem == 1 ? eu : ObjFantoche();
        alignas(16) float m[16];
        uintptr_t alvo = 0;
        if (eu && LerMatriz(eu, m)) {
            const uint32_t evitar = s_alvoUid;
            float md = 30.0f * 30.0f;
            for (int k = 0; k < 8; ++k) {   // o mais perto que nao seja o ultimo alvo
                uintptr_t c = npc::NpcMaisPerto(m + 12, sqrtf(md));
                if (!c) break;
                alignas(16) float mc[16];
                if (Uid(c) != evitar) { alvo = c; break; }
                if (!LerMatriz(c, mc)) break;
                float dx = mc[12] - m[12], dy = mc[13] - m[13], dz = mc[14] - m[14];
                md = dx * dx + dy * dy + dz * dz - 0.01f;
                if (md <= 0) break;
            }
        }
        if (!atk || !alvo) Log("[teste] reacao: sem agressor ou sem NPC perto do host.");
        else {
            s_alvoUid = Uid(alvo);
            s_alvoVidaAntes = Vida(alvo);
            GolpeFalso(alvo, atk, 5, quem == 1 ? "reacao (jogador do host)" : "reacao (fantoche)");
            Estimular(atk, alvo);
        }
    }
    if (int d = s_testeApanhar.exchange(0)) {
        uintptr_t f = ObjFantoche();
        alignas(16) float m[16];
        uintptr_t atk = (f && LerMatriz(f, m)) ? npc::NpcMaisPerto(m + 12, 40.0f) : 0;
        if (!atk) Log("[teste] apanhar: sem fantoche ou sem NPC a menos de 40 m dele.");
        else GolpeFalso(f, atk, d, "apanhar");
    }
    if (int d = s_testeBatida.exchange(0)) {
        // Batida de veiculo no fantoche (o que a moto fazia depois da garupa descer): o convidado nao pode perder vida.
        uintptr_t f = ObjFantoche();
        alignas(16) float m[16];
        uintptr_t atk = (f && LerMatriz(f, m)) ? veiculo::MaisPerto(m + 12, 40.0f) : 0;
        if (!atk) Log("[teste] batida: sem fantoche ou sem veiculo a menos de 40 m dele.");
        else GolpeFalso(f, atk, d, "batida de veiculo");
    }
}

void Publicar()
{
    static DWORD ult = 0;
    DWORD agora = GetTickCount();
    if (!teste::Ativo() || agora - ult < 250) return;
    ult = agora;
    teste::Combate c;
    c.golpesEnviados = s_golpesEnv; c.golpesRecebidos = s_golpesRx; c.golpesAplicados = s_golpesApl;
    c.danosEnviados = s_danosEnv; c.danosRecebidos = s_danosRx; c.danosAplicados = s_danosApl; c.semAlvo = s_semAlvo; c.danosIgnorados = s_danosIgn;
    float v = Vida(reinterpret_cast<uintptr_t>(game::LocalPlayer()));
    c.temVida = v >= 0; c.vida = v;
    c.alvoUid = s_alvoUid; c.alvoVidaAntes = s_alvoVidaAntes;
    c.alvoVida = s_alvoUid ? Vida(npc::NpcDoHost(s_alvoUid)) : -1;
    c.vidaAntesDano = s_vidaAntesDano;
    c.estimulos = s_estimulos;
    c.faccaoFantoche = -1; c.faccaoJogador = -1;
    {
        int v1 = -1, v2 = -1;
        uintptr_t pf = Props(ObjFantoche()), pe = Props(reinterpret_cast<uintptr_t>(game::LocalPlayer()));
        if (pf) Rd(pf + off::Props_Faccao, v1);
        if (pe) Rd(pe + off::Props_Faccao, v2);
        c.faccaoFantoche = v1; c.faccaoJogador = v2;
    }
    if (s_alvoUid) {
        alignas(16) float m[16];
        uintptr_t a = npc::NpcDoHost(s_alvoUid);
        const uintptr_t fan = ObjFantoche(), eu = reinterpret_cast<uintptr_t>(game::LocalPlayer());
        auto quem = [&](uintptr_t o) { return !o ? 0 : (o == fan ? 1 : (o == eu ? 2 : 3)); };
        c.iaAtacante = quem(AlvoIa(a, 2)); c.iaProdutor = quem(AlvoIa(a, 33)); c.iaAmeaca = quem(AlvoIa(a, 36));
        c.temAlvoPos = a && LerMatriz(a, m);
        if (c.temAlvoPos) { c.alvoPos[0] = m[12]; c.alvoPos[1] = m[13]; c.alvoPos[2] = m[14]; }
    }
    teste::PublicarCombate(c);
}

} // namespace

namespace combate {

bool Install()
{
    if (!game::IsKnownBuild()) return false;
    void* a = reinterpret_cast<void*>(game::Base() + rva::HandleHit);
    bool ok = MH_CreateHook(a, &hkHandle, reinterpret_cast<void**>(&oHandle)) == MH_OK && MH_EnableHook(a) == MH_OK;
    Log(ok ? "[combate] golpes nos dois lados: pronto (o host decide)." : "[combate] falha ao instalar o hook dos golpes.");
    return ok;
}

static void AtualizarSeguro(const proto::PktGolpe* g, size_t n)
{
    __try {
        AlinharFaccao();
        for (size_t i = 0; i < n; ++i) Aplicar(g[i]);
        Testes();
        Publicar();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        static int k = 0;
        if (k++ < 5) Log("[combate] ERRO: excecao 0x%08X ao aplicar golpe.", GetExceptionCode());
    }
}

void Atualizar()
{
    if (!oHandle) return;
    std::vector<proto::PktGolpe> fila;
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        fila.assign(s_entrada.begin(), s_entrada.end());
        s_entrada.clear();
    }
    AtualizarSeguro(fila.data(), fila.size());
}

void PegarSaida(std::vector<std::vector<uint8_t>>& out)
{
    std::lock_guard<std::mutex> lk(s_mtx);
    out.swap(s_saida);
    s_saida.clear();
}

void Receber(const void* data, size_t len)
{
    if (len < sizeof(proto::PktGolpe)) return;
    proto::PktGolpe g;
    memcpy(&g, data, sizeof(g));
    if (g.kind == proto::GOLPE_NO_NPC) ++s_golpesRx; else if (g.kind == proto::GOLPE_NO_CONVIDADO) ++s_danosRx; else return;
    std::lock_guard<std::mutex> lk(s_mtx);
    if (s_entrada.size() < 64) s_entrada.push_back(g);
}

void Status()
{
    Log("[combate] convidado->NPC: %u mandados, %u recebidos, %u aplicados. NPC->convidado: %u mandados, %u recebidos, %u aplicados. Sem alvo: %u.",
        s_golpesEnv.load(), s_golpesRx.load(), s_golpesApl.load(), s_danosEnv.load(), s_danosRx.load(), s_danosApl.load(), s_semAlvo.load());
}

void TesteGolpe(int dano)   { s_testeGolpe = dano > 0 ? dano : 30; }
void TesteApanhar(int dano) { s_testeApanhar = dano > 0 ? dano : 20; }
void TesteBatida(int dano)  { s_testeBatida = dano > 0 ? dano : 100; }
void TesteReacao(int quem) { s_testeReacao = quem == 2 ? 2 : 1; }

} // namespace combate
