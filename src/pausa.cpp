// Menu sem pausa.
//
// Como o jogo pausa (ver docs/MODLOG.md):
//   UFG::UI::PauseGame(motivo)  (RVA 0x5F3AB0)
//     -> abre a tela do menu, esconde o cursor, desliga o input de gameplay
//     -> GameStateInGame::vf8(estado, 1, 1)  (RVA 0x40EB30) = congela o mundo
//        e liga o modo de imagem de pausa (byte_142136361).
// O mod deixa o PauseGame fazer tudo, menos a chamada que congela o mundo,
// e so quando o motivo e um menu (PauseMenu, WorldMap, Upgrades, SocialHub).
// Cutscenes (NISPause) e outros motivos continuam pausando normalmente.
#include "common.h"
#include "game.h"
#include "pausa.h"
#include "MinHook.h"
#include <cstring>
#include <cmath>
#include <atomic>
#include <tlhelp32.h>
#include <intrin.h>

namespace {

namespace rva {
constexpr uintptr_t UI_PauseGame     = 0x5F3AB0;  // char UFG::UI::PauseGame(const char* motivo)
constexpr uintptr_t InGame_SetPaused = 0x40EB30;  // char GameStateInGame::vf8(this, int mascara, char ligar)
constexpr uintptr_t qString_Set      = 0x17CA30;  // void UFG::qString::Set(qString*, const char*)
constexpr uintptr_t UI_UnpauseGame   = 0x613440;  // void UFG::UI::UnpauseGame()
constexpr uintptr_t Mouse_Update     = 0xA3D3E0;  // __int64 MouseDevice::Update(this, MouseState*)
constexpr uintptr_t MouseLookMode    = 0x235FB81; // byte: 1 = mouse controla a camera, 0 = cursor (menu)
constexpr uintptr_t DirectorPtr      = 0x2173DF0; // UFG::Director* (SDK); +80 = mCurrentCamera
constexpr uintptr_t UI_QueueLoadPush = 0x5C1AF0;  // double UIFlow::QueueLoadAndPush(this, const char* tela, ?)
constexpr uintptr_t SimTimeScale     = 0x203C958; // float: escala de tempo da simulacao
constexpr uintptr_t SimPaused        = 0x203C95C; // byte: simulacao parada
constexpr uintptr_t UI_SetState      = 0x5C20B0;  // void ScreenManager::SetState(this, int): +208 = estado das telas (2 jogo, 8 carregando, 0x10 pausado)
constexpr uintptr_t LoadScreen_Begin = 0x4102A0;  // inicio/fim do carregamento em tela (sub_1404102A0 e sub_1404104A0) ...
constexpr uintptr_t LoadScreen_End   = 0x410650;  // ... vao ate aqui. Trocam o estado para 8/2 quando o jogo nao esta pausado.
constexpr uintptr_t UI_LockInput     = 0x5F1E60;  // UFG::UI::LockGameplayInput(): desliga os mapas de acao do gameplay (camera, andar), deixa os da interface
constexpr uintptr_t UI_UnlockInput   = 0x613410;  // UFG::UI::UnlockGameplayInput(): contador; no zero restaura o modo anterior
constexpr uintptr_t Render_TreatFov  = 0x5D1F0;   // por quadro: aplica o FOV do efeito visual na camera (Frida: o efeito "pausa" traz -5 graus)
}

using PauseGame_t = char(__fastcall*)(const char*);
using SetPaused_t = char(__fastcall*)(void*, int, char);
using qStringSet_t = void(__fastcall*)(void*, const char*);
using Unpause_t = void(__fastcall*)();
using MouseUpdate_t = __int64(__fastcall*)(void*, void*);
using QueuePush_t = double(__fastcall*)(void*, const char*, __int64);
using TreatFov_t = __int64(__fastcall*)();
using SetState_t = void(__fastcall*)(void*, int);
using VoidFn_t = void(__fastcall*)();

PauseGame_t  oPauseGame = nullptr;
SetPaused_t  oSetPaused = nullptr;
qStringSet_t qStringSet = nullptr;
Unpause_t     oUnpause = nullptr;
MouseUpdate_t oMouseUpdate = nullptr;
TreatFov_t    oTreatFov = nullptr;
volatile DWORD s_closedTick = 0;   // quando o menu sem pausa fechou (o efeito ainda some aos poucos)
QueuePush_t   oQueuePush = nullptr;
SetState_t    oSetState = nullptr;
bool          s_inputLocked = false;     // o mod chamou LockGameplayInput ao abrir o menu sem pausa

void LockInput(bool on)
{
    if (on == s_inputLocked) return;
    s_inputLocked = on;
    reinterpret_cast<VoidFn_t>(game::Base() + (on ? rva::UI_LockInput : rva::UI_UnlockInput))();
    Log("[menu] comandos do gameplay (camera, andar) %s.", on ? "travados" : "liberados");
}

// true entre um menu aberto sem pausa e o UnpauseGame.
volatile bool s_menuOpen = false;

thread_local const char* t_menuReason = nullptr;  // != null durante um PauseGame de menu

const char* SafeStr(const char* a)
{
    static thread_local char buf[64];
    if (!a) return "(nulo)";
    __try { strncpy_s(buf, a, _TRUNCATE); } __except (EXCEPTION_EXECUTE_HANDLER) { return "(?)"; }
    return buf;
}

const char* MenuReason(const char* r)
{
    static const char* const kMenus[] = { "PauseMenu", "WorldMap", "Upgrades", "SocialHub" };
    if (!r) return nullptr;
    __try {
        for (const char* m : kMenus)
            if (!strcmp(r, m)) return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return nullptr;
}

char __fastcall hkPauseGame(const char* reason)
{
    t_menuReason = g_cfg.menuNoPause ? MenuReason(reason) : nullptr;
    // Telas abertas de dentro do menu (Upgrades, Desbloqueaveis) chamam PauseGame(nulo).
    if (g_cfg.menuNoPause && !reason && s_menuOpen) t_menuReason = "submenu";
    Log("[menu] PauseGame(%s)%s", SafeStr(reason), t_menuReason ? " -> sem pausa" : "");
    char r = oPauseGame(reason);
    t_menuReason = nullptr;
    return r;
}

char __fastcall hkSetPaused(void* self, int mask, char on)
{
    if (t_menuReason && mask == 1 && on) {
        // Nao congela. Limpa o motivo que o PauseGame gravou em +56 (o vf8 original
        // faria isso), para nao sobrar "PauseMenu" numa pausa futura de outra origem.
        qStringSet(static_cast<char*>(self) + 56, "");
        s_menuOpen = true;
        LockInput(true);
        Log("Menu aberto sem pausar o jogo (%s).", t_menuReason);
        return 0;
    }
    return oSetPaused(self, mask, on);
}

double __fastcall hkQueuePush(void* self, const char* screen, __int64 a3)
{
    Log("[menu] abrir tela: %s", SafeStr(screen));
    return oQueuePush(self, screen, a3);
}

// O mapa carrega as texturas com o carregamento em tela. Com o jogo pausado de verdade ele
// mantem o estado 0x10; sem a pausa troca para 8 (tela do dragao). A tela WorldMap so entra
// no estado 0x10, entao nunca abria, e o carregamento so termina com input do mapa: travava.
// Com um menu sem pausa aberto, ignora as trocas de estado feitas pelo carregamento em tela.
void __fastcall hkSetState(void* self, int state)
{
    if (g_cfg.menuNoPause && s_menuOpen) {
        uintptr_t from = reinterpret_cast<uintptr_t>(_ReturnAddress()) - game::Base();
        if (from >= rva::LoadScreen_Begin && from < rva::LoadScreen_End) {
            Log("[menu] carregamento em tela quis trocar o estado para %d: ignorado (menu sem pausa).", state);
            return;
        }
    }
    oSetState(self, state);
}

void __fastcall hkUnpause()
{
    Log("[menu] UnpauseGame%s", s_menuOpen ? " (menu sem pausa fechado)" : "");
    if (s_menuOpen) s_closedTick = GetTickCount();
    s_menuOpen = false;
    LockInput(false);
    oUnpause();
}

// Com o jogo pausado de verdade, a camera nao atualiza e o mouse do menu nao a mexe.
// Sem a pausa, o modo cursor (byte 0x235FB81 = 0, PauseMenu) gera deltas de olhar a partir do
// cursor: zera. No modo olhar (1) o WorldMap usa esses deltas para o proprio cursor, entao ali
// eles passam; a camera fica parada porque os comandos do gameplay estao travados (LockInput).
__int64 __fastcall hkMouseUpdate(void* self, void* state)
{
    __int64 r = oMouseUpdate(self, state);
    if (s_menuOpen && !*reinterpret_cast<volatile uint8_t*>(game::Base() + rva::MouseLookMode)) {
        float* f = reinterpret_cast<float*>(static_cast<char*>(state) + 32);
        for (int i = 0; i < 8; ++i) f[i] = 0.0f;   // +32/+36 atual, +40..+60 historico
    }
    return r;
}

// O efeito visual da pausa (FrontEndPauseEffect) traz um zoom de -5 graus no FOV da camera.
// Depois de o jogo aplicar o FOV do efeito, volta o zoom para 0 com o menu aberto e logo depois de fechar.
__int64 __fastcall hkTreatFov()
{
    __int64 r = oTreatFov();
    if (g_cfg.menuNoPause && (s_menuOpen || GetTickCount() - s_closedTick < 1500)) {
        __try {
            uintptr_t dir = *reinterpret_cast<uintptr_t*>(game::Base() + rva::DirectorPtr);
            uintptr_t cam = dir ? *reinterpret_cast<uintptr_t*>(dir + 80) : 0;
            if (cam) *reinterpret_cast<float*>(cam + 80) = 0.0f;
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return r;
}

template <class T> bool Rd(uintptr_t a, T& out)
{
    __try { out = *reinterpret_cast<T*>(a); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// ---------------- vigia de escrita (debug register) no mFOVOffset ----------------
// Registra quem escreve no zoom da camera enquanto o menu esta aberto.
std::atomic<uintptr_t> s_wpAddr{0};
std::atomic<uint32_t>  s_wpHits[16];
std::atomic<int>       s_wpCount{0};
std::atomic<int>       s_wpReported{0};
PVOID                  s_veh = nullptr;

LONG CALLBACK WatchVeh(EXCEPTION_POINTERS* e)
{
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !(e->ContextRecord->Dr6 & 1))
        return EXCEPTION_CONTINUE_SEARCH;
    uint32_t rva = static_cast<uint32_t>(e->ContextRecord->Rip - game::Base());
    int n = s_wpCount.load();
    bool seen = false;
    for (int i = 0; i < n && i < 16; ++i) if (s_wpHits[i].load() == rva) { seen = true; break; }
    if (!seen && n < 16) { int k = s_wpCount.fetch_add(1); if (k < 16) s_wpHits[k] = rva; }
    e->ContextRecord->Dr6 = 0;
    return EXCEPTION_CONTINUE_EXECUTION;
}

DWORD WINAPI SetWatchThread(LPVOID p)
{
    uintptr_t addr = reinterpret_cast<uintptr_t>(p);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te{ sizeof(te) };
    DWORD me = GetCurrentThreadId(), pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &te); ok; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == me) continue;
        HANDLE t = OpenThread(THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID);
        if (!t) continue;
        if (SuspendThread(t) != (DWORD)-1) {
            CONTEXT c{}; c.ContextFlags = CONTEXT_DEBUG_REGISTERS;
            if (GetThreadContext(t, &c)) {
                c.Dr7 &= ~(((uint64_t)0xF << 16) | 3);
                if (addr) { c.Dr0 = addr; c.Dr7 |= 1 | ((uint64_t)1 << 16) | ((uint64_t)3 << 18); }  // L0, escrita, 4 bytes
                else c.Dr0 = 0;
                SetThreadContext(t, &c);
            }
            ResumeThread(t);
        }
        CloseHandle(t);
    }
    CloseHandle(snap);
    return 0;
}

void SetWatch(uintptr_t addr)
{
    if (!s_veh) s_veh = AddVectoredExceptionHandler(1, WatchVeh);
    s_wpAddr = addr;
    HANDLE t = CreateThread(nullptr, 0, SetWatchThread, reinterpret_cast<LPVOID>(addr), 0, nullptr);
    if (t) CloseHandle(t);
}

} // namespace

namespace pausa {

bool MenuOpen() { return s_menuOpen; }

// Diagnostico do zoom do menu: registra no log quando a camera atual troca
// e quando o mFOVOffset (Camera+0, Camera = componente+80) muda.
void Tick()
{
    if (!game::IsKnownBuild()) return;
    static uintptr_t lastCam = 0;
    static float lastFov = 0.0f;
    uintptr_t b = game::Base(), dir = 0, cam = 0, vt = 0;
    if (!Rd(b + rva::DirectorPtr, dir) || !dir || !Rd(dir + 80, cam)) return;
    if (cam != lastCam) {
        lastCam = cam;
        if (cam && Rd(cam, vt))
            Log("[cam] camera atual: %p, vtable RVA 0x%llX%s", (void*)cam,
                (unsigned long long)(vt - b), s_menuOpen ? " (menu aberto)" : "");
    }
    float fov = 0.0f;
    if (cam && Rd(cam + 80, fov) && fabsf(fov - lastFov) > 0.01f) {
        Log("[cam] FOVOffset %.3f -> %.3f%s", lastFov, fov, s_menuOpen ? " (menu aberto)" : "");
        lastFov = fov;
    }

    // Vigia: liga com o menu aberto, desliga 3 s depois de fechar.
    static DWORD closedAt = 0;
    if (s_menuOpen && cam && !s_wpAddr.load() && s_wpCount.load() < 16) {
        SetWatch(cam + 80);
        Log("[cam] vigia de escrita ligada em %p", (void*)(cam + 80));
    }
    if (!s_menuOpen && s_wpAddr.load()) {
        if (!closedAt) closedAt = GetTickCount();
        else if (GetTickCount() - closedAt > 3000) { SetWatch(0); closedAt = 0; Log("[cam] vigia desligada."); }
    } else closedAt = 0;
    while (s_wpReported.load() < s_wpCount.load() && s_wpReported.load() < 16) {
        int i = s_wpReported.fetch_add(1);
        Log("[cam] escrita no FOVOffset vinda de RVA 0x%X", s_wpHits[i].load());
    }

    // Escala de tempo e simulacao parada (para achar a "camera lenta").
    static float lastScale = 1.0f; static uint8_t lastPaused = 0;
    float sc; uint8_t ps;
    if (Rd(b + rva::SimTimeScale, sc) && fabsf(sc - lastScale) > 0.001f) {
        Log("[tempo] escala %.3f -> %.3f%s", lastScale, sc, s_menuOpen ? " (menu aberto)" : "");
        lastScale = sc;
    }
    if (Rd(b + rva::SimPaused, ps) && ps != lastPaused) {
        Log("[tempo] simulacao %s", ps ? "parada" : "rodando");
        lastPaused = ps;
    }
}


bool Install()
{
    if (!game::IsKnownBuild()) {
        Log("Menu sem pausa: desligado (exe desconhecido).");
        return false;
    }
    MH_STATUS st = MH_Initialize();  // o overlay normalmente ja iniciou
    if (st != MH_OK && st != MH_ERROR_ALREADY_INITIALIZED) {
        Log("Menu sem pausa: MinHook nao iniciou.");
        return false;
    }
    uintptr_t b = game::Base();
    qStringSet = reinterpret_cast<qStringSet_t>(b + rva::qString_Set);
    void* pg = reinterpret_cast<void*>(b + rva::UI_PauseGame);
    void* sp = reinterpret_cast<void*>(b + rva::InGame_SetPaused);
    void* up = reinterpret_cast<void*>(b + rva::UI_UnpauseGame);
    void* mu = reinterpret_cast<void*>(b + rva::Mouse_Update);
    void* qp = reinterpret_cast<void*>(b + rva::UI_QueueLoadPush);
    void* tf = reinterpret_cast<void*>(b + rva::Render_TreatFov);
    void* ss = reinterpret_cast<void*>(b + rva::UI_SetState);
    if (MH_CreateHook(pg, &hkPauseGame, reinterpret_cast<void**>(&oPauseGame)) != MH_OK ||
        MH_CreateHook(sp, &hkSetPaused, reinterpret_cast<void**>(&oSetPaused)) != MH_OK ||
        MH_CreateHook(up, &hkUnpause, reinterpret_cast<void**>(&oUnpause)) != MH_OK ||
        MH_CreateHook(mu, &hkMouseUpdate, reinterpret_cast<void**>(&oMouseUpdate)) != MH_OK ||
        MH_CreateHook(qp, &hkQueuePush, reinterpret_cast<void**>(&oQueuePush)) != MH_OK ||
        MH_EnableHook(qp) != MH_OK ||
        MH_CreateHook(tf, &hkTreatFov, reinterpret_cast<void**>(&oTreatFov)) != MH_OK ||
        MH_EnableHook(tf) != MH_OK ||
        MH_CreateHook(ss, &hkSetState, reinterpret_cast<void**>(&oSetState)) != MH_OK ||
        MH_EnableHook(ss) != MH_OK ||
        MH_EnableHook(pg) != MH_OK || MH_EnableHook(sp) != MH_OK ||
        MH_EnableHook(up) != MH_OK || MH_EnableHook(mu) != MH_OK) {
        Log("Menu sem pausa: falha ao instalar os hooks.");
        return false;
    }
    Log("Menu sem pausa: hooks instalados (%s).", g_cfg.menuNoPause ? "ligado" : "desligado");
    return true;
}

} // namespace pausa
