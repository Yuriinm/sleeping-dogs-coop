// Nome do amigo na tela. Ver marcador.h e docs/MODLOG.md ("Nome do amigo").
//
// Camera do jogo (IDA, DE; nomes do SDK SDmodding camera/*.hh):
//  - UFG::Director* em 0x2173DF0 (o construtor 0xB9650 grava ali; 0xB9AE0 devolve);
//    Director + 0x50 = mCurrentCamera (BaseCameraComponent*; o construtor zera +80);
//  - BaseCameraComponent + 0x50 = UFG::Camera (ai.c soma 80 antes de ler a matriz);
//  - Camera: +0x40 mView, +0x80 mTransformation (linha 3 = olho), +0xC0 mProjection,
//    +0x100 bUseOverrideMatrices, +0x110 mOverrideView, +0x190 mOverrideProj (0xB9C10 escolhe
//    entre os dois pares pela flag e multiplica view * proj).
// Matrizes do UFG sao de vetor-linha (posicao na linha 3): clip = [x y z 1] * View * Proj.
#include "marcador.h"
#include "common.h"
#include "game.h"
#include "net.h"
#include "fantoche.h"
#include "teste.h"
#include "imgui.h"
#include <atomic>
#include <cmath>
#include <mutex>

namespace {

namespace rva { constexpr uintptr_t Director = 0x2173DF0; }
namespace off {
constexpr uintptr_t Dir_Camera   = 0x50;
constexpr uintptr_t Comp_Camera  = 0x50;
constexpr uintptr_t Cam_View     = 0x40;
constexpr uintptr_t Cam_Trans    = 0x80;
constexpr uintptr_t Cam_Proj     = 0xC0;
constexpr uintptr_t Cam_Override = 0x100;
constexpr uintptr_t Cam_OvView   = 0x110;
constexpr uintptr_t Cam_OvProj   = 0x190;
}
constexpr float kAcimaDaCabeca = 1.95f;   // metros acima da posicao do boneco (que fica nos pes)

struct Proj { bool ok = false; float x = 0, y = 0, w = 0; };
struct Pub {
    bool  temAmigo = false;   // ha amigo com posicao
    Proj  amigo;              // cabeca do amigo
    Proj  eu;                 // jogador local (para conferir a projecao nos testes)
    float dist = 0;           // metros do jogador local ate o amigo
    char  nome[32] = "";
};
std::mutex s_mtx;
Pub s_pub;
std::atomic<bool> s_diag{ false };

template <typename T>
bool Rd(uintptr_t a, T& out)
{
    __try { out = *reinterpret_cast<T*>(a); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool LerBloco(uintptr_t a, float* out, int n)
{
    __try { memcpy(out, reinterpret_cast<const void*>(a), n * sizeof(float)); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Camera atual: view e proj (16 floats cada) e o olho.
bool LerCamera(float v[16], float p[16], float olho[3], bool* override_ = nullptr)
{
    uintptr_t dir = 0, comp = 0;
    if (!Rd(game::Base() + rva::Director, dir) || !dir) return false;
    if (!Rd(dir + off::Dir_Camera, comp) || !comp) return false;
    uintptr_t cam = comp + off::Comp_Camera;
    uint8_t ov = 0;
    if (!Rd(cam + off::Cam_Override, ov)) return false;
    if (override_) *override_ = ov != 0;
    float t[16];
    if (!LerBloco(cam + (ov ? off::Cam_OvView : off::Cam_View), v, 16)) return false;
    if (!LerBloco(cam + (ov ? off::Cam_OvProj : off::Cam_Proj), p, 16)) return false;
    if (!LerBloco(cam + off::Cam_Trans, t, 16)) return false;
    olho[0] = t[12]; olho[1] = t[13]; olho[2] = t[14];
    for (int i = 0; i < 16; ++i) if (!std::isfinite(v[i]) || !std::isfinite(p[i])) return false;
    return true;
}

Proj Projetar(const float v[16], const float p[16], const float q[3])
{
    float a[4], c[4];
    for (int j = 0; j < 4; ++j) a[j] = q[0] * v[0 * 4 + j] + q[1] * v[1 * 4 + j] + q[2] * v[2 * 4 + j] + v[3 * 4 + j];
    for (int j = 0; j < 4; ++j) c[j] = a[0] * p[0 * 4 + j] + a[1] * p[1 * 4 + j] + a[2] * p[2 * 4 + j] + a[3] * p[3 * 4 + j];
    Proj r;
    r.w = c[3];
    if (fabsf(c[3]) < 1e-4f) return r;
    r.x = c[0] / c[3]; r.y = c[1] / c[3];
    r.ok = std::isfinite(r.x) && std::isfinite(r.y);
    return r;
}

bool PosAmigo(float q[3])
{
    uintptr_t obj = fantoche::util::ObjFantoche();
    float m[16];
    if (obj && fantoche::util::LerMatriz(obj, m)) { q[0] = m[12]; q[1] = m[13]; q[2] = m[14]; return true; }
    const auto& r = net::Remote();
    if (r.connected && r.hasPos) { q[0] = r.pos.x; q[1] = r.pos.y; q[2] = r.pos.z; return true; }
    return false;
}

} // namespace

namespace marcador {

void Atualizar()
{
    if (!game::IsKnownBuild()) return;
    Pub pub;
    float v[16], p[16], olho[3], amigo[3];
    bool ov = false;
    bool cam = LerCamera(v, p, olho, &ov);
    Vec3 eu{};
    bool temEu = game::LocalPlayerPos(eu);
    const auto& r = net::Remote();
    strncpy_s(pub.nome, r.name[0] ? r.name : "amigo", _TRUNCATE);
    if (cam && net::Remote().connected && !teste::Quebrado(teste::Q_MARCADOR) && PosAmigo(amigo)) {
        pub.temAmigo = true;
        float cab[3] = { amigo[0], amigo[1], amigo[2] + kAcimaDaCabeca };
        pub.amigo = Projetar(v, p, cab);
        if (temEu) {
            float dx = amigo[0] - eu.x, dy = amigo[1] - eu.y, dz = amigo[2] - eu.z;
            pub.dist = sqrtf(dx * dx + dy * dy + dz * dz);
        }
    }
    if (cam && temEu) { float q[3] = { eu.x, eu.y, eu.z + 1.0f }; pub.eu = Projetar(v, p, q); }
    if (s_diag.exchange(false)) {
        if (!cam) Log("[marcador] camera nao encontrada (Director/mCurrentCamera nulos?).");
        else {
            Log("[marcador] camera: olho %.1f %.1f %.1f, override %d.", olho[0], olho[1], olho[2], ov ? 1 : 0);
            if (temEu) Log("[marcador] jogador em %.1f %.1f %.1f -> tela %.2f %.2f (w %.2f).", eu.x, eu.y, eu.z, pub.eu.x, pub.eu.y, pub.eu.w);
            if (pub.temAmigo) Log("[marcador] amigo a %.1f m -> tela %.2f %.2f (w %.2f).", pub.dist, pub.amigo.x, pub.amigo.y, pub.amigo.w);
            else Log("[marcador] sem amigo com posicao.");
        }
    }
    if (teste::Ativo()) {
        teste::Marcador t;
        t.camera = cam; t.temAmigo = pub.temAmigo;
        t.amigo[0] = pub.amigo.x; t.amigo[1] = pub.amigo.y; t.amigo[2] = pub.amigo.w;
        t.eu[0] = pub.eu.x; t.eu[1] = pub.eu.y; t.eu[2] = pub.eu.w;
        t.dist = pub.dist;
        teste::PublicarMarcador(t);
    }
    std::lock_guard<std::mutex> lk(s_mtx);
    s_pub = pub;
}

void Desenhar(ImDrawList* dl, float w, float h)
{
    if (!g_cfg.marcadorAmigo || w <= 0 || h <= 0) return;
    Pub pub;
    { std::lock_guard<std::mutex> lk(s_mtx); pub = s_pub; }
    if (!pub.temAmigo || !pub.amigo.ok) return;
    float x = pub.amigo.x, y = pub.amigo.y;
    bool atras = pub.amigo.w <= 0.0f;
    if (atras) { x = -x; y = -1.0f; }                 // atras da camera: espelha e vai para a borda de baixo
    const float lim = 0.94f;
    bool borda = atras || fabsf(x) > lim || fabsf(y) > lim;
    if (borda) {
        float m = fmaxf(fabsf(x), fabsf(y));
        if (m > lim) { x = x / m * lim; y = y / m * lim; }
    }
    float sx = (x * 0.5f + 0.5f) * w, sy = (0.5f - y * 0.5f) * h;
    char buf[64];
    if (pub.dist >= 1.0f) snprintf(buf, sizeof(buf), "%s  %.0f m", pub.nome, pub.dist);
    else snprintf(buf, sizeof(buf), "%s", pub.nome);
    ImVec2 ts = ImGui::CalcTextSize(buf);
    float tx = sx - ts.x * 0.5f, ty = sy - ts.y - 6.0f;
    ImU32 cor = borda ? IM_COL32(120, 255, 140, 170) : IM_COL32(120, 255, 140, 255);
    dl->AddRectFilled(ImVec2(tx - 4, ty - 2), ImVec2(tx + ts.x + 4, ty + ts.y + 2), IM_COL32(0, 0, 0, 110), 4.0f);
    dl->AddText(ImVec2(tx + 1, ty + 1), IM_COL32(0, 0, 0, 220), buf);
    dl->AddText(ImVec2(tx, ty), cor, buf);
    // Setinha apontando para o amigo (para baixo quando ele esta na tela).
    dl->AddTriangleFilled(ImVec2(sx - 6, sy - 5), ImVec2(sx + 6, sy - 5), ImVec2(sx, sy + 3), cor);
}

void Diag() { s_diag = true; }

} // namespace marcador
