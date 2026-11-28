// Ponto de entrada. A DLL se passa pela dinput8.dll do Windows: o jogo a importa,
// entao ela carrega junto com o exe. Repassamos DirectInput8Create para a original.
#include "common.h"
#include "game.h"
#include "net.h"
#include "overlay.h"
#include "pausa.h"
#include "pausamenu.h"
#include "telacoop.h"
#include "fantoche.h"
#include "obj.h"
#include "combate.h"
#include "veiculo.h"
#include "menu.h"
#include "ponte.h"
#include "crash.h"
#include <unknwn.h>

std::wstring g_modDir;
HMODULE      g_self = nullptr;
int          g_copia = 1;

// ------------------------------------------------------------------ varias copias do jogo
// O WinMain cria o mutex "UFG_GameMutex_SD2" e fecha se ele ja existir (so uma copia aberta).
// Para testar o coop num PC so, trocamos o CreateMutexA na tabela de imports do exe: esse mutex
// passa a ser criado sem nome. Desliga com varias_copias=0 no sdcoop.ini.
typedef HANDLE(WINAPI* CreateMutexA_t)(LPSECURITY_ATTRIBUTES, BOOL, LPCSTR);
static CreateMutexA_t s_realCreateMutexA = nullptr;

static HANDLE WINAPI Hook_CreateMutexA(LPSECURITY_ATTRIBUTES sa, BOOL owner, LPCSTR name)
{
    if (name && !strcmp(name, "UFG_GameMutex_SD2")) name = nullptr;
    return s_realCreateMutexA(sa, owner, name);
}

static bool TrocarImport(const char* dll, const char* func, void* novo, void** antigo)
{
    auto base = reinterpret_cast<uint8_t*>(GetModuleHandleW(nullptr));
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (auto imp = reinterpret_cast<IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp(reinterpret_cast<char*>(base + imp->Name), dll)) continue;
        auto nomes = reinterpret_cast<IMAGE_THUNK_DATA*>(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        auto iat = reinterpret_cast<IMAGE_THUNK_DATA*>(base + imp->FirstThunk);
        for (; nomes->u1.AddressOfData; ++nomes, ++iat) {
            if (IMAGE_SNAP_BY_ORDINAL(nomes->u1.Ordinal)) continue;
            auto ibn = reinterpret_cast<IMAGE_IMPORT_BY_NAME*>(base + nomes->u1.AddressOfData);
            if (strcmp(reinterpret_cast<char*>(ibn->Name), func)) continue;
            DWORD old;
            if (!VirtualProtect(&iat->u1.Function, sizeof(void*), PAGE_READWRITE, &old)) return false;
            *antigo = reinterpret_cast<void*>(iat->u1.Function);
            iat->u1.Function = reinterpret_cast<ULONG_PTR>(novo);
            VirtualProtect(&iat->u1.Function, sizeof(void*), old, &old);
            return true;
        }
    }
    return false;
}

bool TrocarImportPublico(const char* dll, const char* func, void* novo, void** antigo)
{
    return TrocarImport(dll, func, novo, antigo);
}

// Qual copia do jogo e esta (1 = primeira). A segunda grava sdcoop_2.log.
static int DescobrirCopia()
{
    for (int i = 1; i <= 4; ++i) {
        wchar_t nome[64];
        swprintf_s(nome, L"Local\\sdcoop_copia_%d", i);
        HANDLE h = CreateMutexW(nullptr, FALSE, nome);
        if (h && GetLastError() != ERROR_ALREADY_EXISTS) return i;   // fica aberto ate o jogo fechar
        if (h) CloseHandle(h);
    }
    return 5;
}

// ------------------------------------------------------------------ proxy dinput8
typedef HRESULT(WINAPI* DirectInput8Create_t)(HINSTANCE, DWORD, REFIID, LPVOID*, IUnknown*);
static HMODULE s_realDinput = nullptr;

extern "C" HRESULT WINAPI Proxy_DirectInput8Create(HINSTANCE hinst, DWORD ver, REFIID riid, LPVOID* out, IUnknown* outer)
{
    if (!s_realDinput) {
        wchar_t path[MAX_PATH];
        GetSystemDirectoryW(path, MAX_PATH);
        wcscat_s(path, L"\\dinput8.dll");
        s_realDinput = LoadLibraryW(path);
    }
    auto fn = s_realDinput ? (DirectInput8Create_t)GetProcAddress(s_realDinput, "DirectInput8Create") : nullptr;
    return fn ? fn(hinst, ver, riid, out, outer) : E_FAIL;
}

// ------------------------------------------------------------------ inicio
static DWORD WINAPI MainThread(LPVOID)
{
    g_copia = DescobrirCopia();
    LogInit(g_modDir);
    Log("sdcoop %s (%s) iniciando.", SDCOOP_VERSION, SDCOOP_PHASE);
    crash::Iniciar();
    if (g_copia > 1)
        Log("Esta e a copia %d do jogo aberta neste PC (log: sdcoop_%d.log). Nao salve o jogo nesta copia.", g_copia, g_copia);
    ConfigLoad(g_modDir + L"\\sdcoop.ini");
    if (s_realCreateMutexA) Log("Varias copias do jogo: liberado (varias_copias=1 no sdcoop.ini).");
    else if (g_cfg.variasCopias) Log("AVISO: nao achei o CreateMutexA nos imports; so uma copia do jogo pode abrir.");
    game::Init();
    ponte::Iniciar();   // so com ponte=1 (copias de teste)
    net::Init();
    overlay::Install();
    pausa::Install();
    fantoche::Install();
    obj::Install();
    combate::Install();
    veiculo::Install();
    menu::Install();
    pausamenu::Install();
    telacoop::Install();
    return 0;
}

static bool IsGameProcess()
{
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const wchar_t* name = wcsrchr(exe, L'\\');
    name = name ? name + 1 : exe;
    return _wcsicmp(name, L"sdhdship.exe") == 0;
}

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        g_self = mod;
        DisableThreadLibraryCalls(mod);
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(mod, path, MAX_PATH);
        wchar_t* slash = wcsrchr(path, L'\\');
        if (slash) *slash = 0;
        g_modDir = path;
        // So ativa o mod dentro do jogo (outros exes da pasta so usam o proxy).
        if (IsGameProcess()) {
            crash::Instalar();   // antes de tudo: pega crash ate durante o carregamento
            // Antes do WinMain rodar: libera abrir uma segunda copia do jogo.
            std::wstring ini = g_modDir + L"\\sdcoop.ini";
            if (GetPrivateProfileIntW(L"sdcoop", L"varias_copias", 1, ini.c_str()) != 0)
                TrocarImport("kernel32.dll", "CreateMutexA", reinterpret_cast<void*>(&Hook_CreateMutexA),
                             reinterpret_cast<void**>(&s_realCreateMutexA));
            HANDLE t = CreateThread(nullptr, 0, MainThread, nullptr, 0, nullptr);
            if (t) CloseHandle(t);
        }
    } else if (reason == DLL_PROCESS_DETACH && IsGameProcess()) {
        crash::AoSair();
    }
    return TRUE;
}
