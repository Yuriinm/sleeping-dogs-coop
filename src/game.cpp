#include "game.h"
#include <bcrypt.h>
#include <cstdio>

// --------------------------------------------------------------------------
// Enderecos (RVA) confirmados no IDA para o build abaixo.
// Ver docs/MODLOG.md para a origem de cada um.
// --------------------------------------------------------------------------
static const char* kKnownHash = "2a33ec787ac6fd4c86fec2b6f778feea881a3f35ea56c680121f53571c0527da";

namespace rva {
    // UFG::GetLocalPlayer() -> SimObjectCharacter*  (mesmo RVA no SDK SDmodding)
    constexpr uintptr_t LocalPlayerPtr   = 0x235C488;
    // byte: janela ativa para o InputSystem (escrito no WM_ACTIVATE em sub_140A3BB40)
    constexpr uintptr_t InputWindowActive = 0x235FB80;
    // GameStatTracker (Instance 4AB7C0): ponteiro global, ou o objeto estatico quando o bit 1 do flag esta ligado.
    constexpr uintptr_t GameStatPtr      = 0x2405488;
    constexpr uintptr_t GameStatEstatico = 0x24084D0;
    constexpr uintptr_t GameStatIniciado = 0x2409D20;
}

// Offsets de estrutura (SDK SDmodding, conferidos no pseudo-C de physics.c).
namespace off {
    constexpr uintptr_t SimObject_Name      = 0x48; // qSymbol (u32)
    constexpr uintptr_t SimObject_Transform = 0x58; // TransformNodeComponent*
    constexpr uintptr_t Transform_WorldPos  = 0xB0; // mWorldTransform linha 3 (x,y,z)
}
// GameStatTracker::GetInt (4A6710): *(int*)(*(this+6160) + 716 + 4*indice). Money = secao 3, indice 62.
namespace gamestat {
    constexpr uintptr_t Bloco = 6160, Ints = 716;
    constexpr int Money = 62;
}
constexpr uint32_t kPlayerOneHavok = 0x90ECB5FF; // qSymbol("PlayerOne_Havok")

namespace game {

static uintptr_t s_base = 0;
static char      s_hash[65] = "?";
static bool      s_known = false;
static uintptr_t s_playerPtrAddr = 0; // endereco do ponteiro global do jogador

static bool Sha256File(const wchar_t* path, char out[65])
{
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE h = nullptr;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0 &&
        BCryptCreateHash(alg, &h, nullptr, 0, nullptr, 0, 0) == 0) {
        std::vector<unsigned char> buf(1 << 20);
        DWORD rd = 0;
        while (ReadFile(f, buf.data(), (DWORD)buf.size(), &rd, nullptr) && rd)
            BCryptHashData(h, buf.data(), rd, 0);
        unsigned char dig[32];
        if (BCryptFinishHash(h, dig, 32, 0) == 0) {
            for (int i = 0; i < 32; i++) sprintf_s(out + i * 2, 3, "%02x", dig[i]);
            ok = true;
        }
    }
    if (h) BCryptDestroyHash(h);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(f);
    return ok;
}

// Le memoria com protecao contra excecao (o ponteiro pode estar invalido).
template <typename T>
static bool SafeRead(uintptr_t addr, T& out)
{
    __try { out = *reinterpret_cast<T*>(addr); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

static bool LooksLikePlayer(uintptr_t obj)
{
    if (obj < 0x10000) return false;
    uint32_t name = 0;
    uintptr_t tr = 0;
    return SafeRead(obj + off::SimObject_Name, name) && name == kPlayerOneHavok &&
           SafeRead(obj + off::SimObject_Transform, tr) && tr > 0x10000;
}

// Build desconhecido: procura nas secoes graváveis do exe um ponteiro global
// para um objeto chamado "PlayerOne_Havok". So funciona com o jogador carregado.
static uintptr_t ScanForPlayerPtr()
{
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(s_base);
    auto nt  = reinterpret_cast<IMAGE_NT_HEADERS64*>(s_base + dos->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++, sec++) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        uintptr_t start = s_base + sec->VirtualAddress;
        uintptr_t end   = start + sec->Misc.VirtualSize;
        for (uintptr_t a = start; a + 8 <= end; a += 8) {
            uintptr_t v = 0;
            if (!SafeRead(a, v)) continue;
            if ((v & 7) || v < 0x10000 || v > 0x7FFFFFFF0000ull) continue;
            if (v >= s_base && v < s_base + nt->OptionalHeader.SizeOfImage) continue;
            if (LooksLikePlayer(v)) return a;
        }
    }
    return 0;
}

void Init()
{
    s_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (Sha256File(exe, s_hash))
        s_known = _stricmp(s_hash, kKnownHash) == 0;
    Log("Exe base 0x%llx, SHA-256 %s", (unsigned long long)s_base, s_hash);
    if (s_known) {
        s_playerPtrAddr = s_base + rva::LocalPlayerPtr;
        Log("Build conhecido: usando enderecos fixos.");
    } else {
        Log("Build DESCONHECIDO: enderecos fixos desligados; o jogador sera procurado na memoria.");
    }
}

bool IsKnownBuild() { return s_known; }
const char* BuildHash() { return s_hash; }
uintptr_t Base() { return s_base; }

void* LocalPlayer()
{
    if (!s_playerPtrAddr) {
        static DWORD lastScan = 0;
        DWORD now = GetTickCount();
        if (now - lastScan < 3000) return nullptr; // no maximo uma busca a cada 3 s
        lastScan = now;
        s_playerPtrAddr = ScanForPlayerPtr();
        if (s_playerPtrAddr)
            Log("Ponteiro do jogador achado por busca: RVA 0x%llx",
                (unsigned long long)(s_playerPtrAddr - s_base));
        else
            return nullptr;
    }
    uintptr_t p = 0;
    if (!SafeRead(s_playerPtrAddr, p) || !LooksLikePlayer(p)) return nullptr;
    return reinterpret_cast<void*>(p);
}

bool LocalPlayerPos(Vec3& out)
{
    auto p = reinterpret_cast<uintptr_t>(LocalPlayer());
    if (!p) return false;
    uintptr_t tr = 0;
    if (!SafeRead(p + off::SimObject_Transform, tr) || !tr) return false;
    return SafeRead(tr + off::Transform_WorldPos, out);
}

static uintptr_t EnderecoDinheiro()
{
    if (!s_known) return 0;
    uintptr_t gst = 0, bloco = 0;
    uint32_t ini = 0;
    if (!SafeRead(s_base + rva::GameStatPtr, gst)) return 0;
    if (!gst && SafeRead(s_base + rva::GameStatIniciado, ini) && (ini & 1)) gst = s_base + rva::GameStatEstatico;
    if (!gst || !SafeRead(gst + gamestat::Bloco, bloco) || bloco < 0x10000) return 0;
    return bloco + gamestat::Ints + 4 * gamestat::Money;
}

bool LerDinheiro(int32_t& out)
{
    const uintptr_t a = EnderecoDinheiro();
    return a && SafeRead(a, out);
}

bool GravarDinheiro(int32_t v)
{
    const uintptr_t a = EnderecoDinheiro();
    if (!a) return false;
    __try { *reinterpret_cast<volatile int32_t*>(a) = v; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void SetInputWindowActive(bool active)
{
    if (!s_known) return;
    *reinterpret_cast<volatile uint8_t*>(s_base + rva::InputWindowActive) = active ? 1 : 0;
}

} // namespace game
