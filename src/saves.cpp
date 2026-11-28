// Saves do jogo. Ver saves.h.
#include "common.h"
#include "saves.h"
#include "menu.h"
#include "teste.h"
#include <cstring>
#include <algorithm>

namespace saves {

namespace {
constexpr size_t kCab = 0x34;   // cabecalho: TC01, versao, FILETIME, titulo[32], tamanho
const uint8_t kT[32] = { 0x37, 0x0c, 0x43, 0xb9, 0x91, 0xc9, 0x8c, 0x6c, 0xe5, 0x6f, 0x9d, 0x69, 0xb4, 0xc7, 0x20, 0xd0,
                         0x81, 0xae, 0x0d, 0x93, 0xe9, 0xb5, 0x65, 0x6e, 0xb2, 0xf2, 0x11, 0x7c, 0x74, 0xe8, 0x36, 0xd8 };   // rdata 179AF80

std::wstring Pasta() { return g_modDir + L"\\data\\"; }
std::wstring NomeSlot(int n) { return L"HK GameSlot " + std::to_wstring(n); }

bool CabecalhoOk(const uint8_t* c, size_t n)
{
    if (n < kCab || memcmp(c, "TC01", 4) != 0) return false;
    uint32_t v;
    memcpy(&v, c + 4, 4);
    return (v >> 16) == 6;
}

// Le so o cabecalho; devolve o FILETIME (0 = nao e save).
uint64_t Quando(const std::wstring& path)
{
    FILE* f = nullptr;
    if (_wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return 0;
    uint8_t c[kCab] = {};
    const size_t n = fread(c, 1, sizeof(c), f);
    fclose(f);
    if (!CabecalhoOk(c, n)) return 0;
    uint64_t t;
    memcpy(&t, c + 8, 8);
    return t ? t : 1;
}

std::vector<std::wstring> Nomes()
{
    std::vector<std::wstring> v = { L"HK Autosave Slot" };
    for (int i = 1; i <= kSlots; ++i) v.push_back(NomeSlot(i));
    return v;
}
} // namespace

uint32_t Crc(const uint8_t* p, size_t n)
{
    static uint32_t t[256];
    static bool pronto = false;
    if (!pronto) {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i << 24;
            for (int k = 0; k < 8; ++k) c = (c & 0x80000000u) ? (c << 1) ^ 0x04C11DB7u : c << 1;
            t[i] = c;
        }
        pronto = true;
    }
    uint32_t v = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) v = (v << 8) ^ t[((v >> 24) ^ p[i]) & 0xFF];
    return v;
}

std::vector<Info> Listar()
{
    std::vector<Info> v;
    for (int s = 1; s <= kSlots + 1; ++s) {
        Info i;
        i.slot = s;
        i.caminho = Pasta() + (s <= kSlots ? NomeSlot(s) : std::wstring(L"HK Autosave Slot"));
        FILE* f = nullptr;
        if (_wfopen_s(&f, i.caminho.c_str(), L"rb") != 0 || !f) continue;
        uint8_t c[kCab] = {};
        const size_t n = fread(c, 1, sizeof(c), f);
        fclose(f);
        if (!CabecalhoOk(c, n)) continue;
        memcpy(&i.data, c + 8, 8);
        char t[33] = {};
        memcpy(t, c + 0x10, 32);
        i.chaveHistoria = t;
        v.push_back(i);
    }
    std::stable_sort(v.begin(), v.end(), [](const Info& a, const Info& b) { return a.data > b.data; });
    return v;
}

bool TemSave()
{
    for (const auto& n : Nomes()) if (Quando(Pasta() + n)) return true;
    return false;
}

std::wstring MaisRecente()
{
    std::wstring melhor;
    uint64_t quando = 0;
    for (const auto& n : Nomes()) {
        const uint64_t t = Quando(Pasta() + n);
        if (t && t >= quando) { quando = t; melhor = Pasta() + n; }
    }
    return melhor;
}

int SlotVazio()
{
    for (int i = 1; i <= kSlots; ++i)
        if (GetFileAttributesW((Pasta() + NomeSlot(i)).c_str()) == INVALID_FILE_ATTRIBUTES) return i;
    return 0;
}

bool Ler(const std::wstring& path, std::vector<uint8_t>& out)
{
    out.clear();
    FILE* f = nullptr;
    if (path.empty() || _wfopen_s(&f, path.c_str(), L"rb") != 0 || !f) return false;
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.insert(out.end(), buf, buf + n);
    fclose(f);
    return !out.empty() && out.size() < 4 * 1024 * 1024;
}

bool Valido(const std::vector<uint8_t>& b)
{
    if (b.size() < kCab + 4 || !CabecalhoOk(b.data(), b.size())) return false;
    uint32_t tam, crc;
    memcpy(&tam, b.data() + 0x30, 4);
    memcpy(&crc, b.data() + b.size() - 4, 4);
    if (tam != b.size()) return false;
    // Decifra o corpo (+0x34 .. len-4): chave = popcount(FILETIME) e a soma corrente dos bytes JA decifrados.
    uint64_t ft;
    memcpy(&ft, b.data() + 8, 8);
    uint8_t n = 0;
    for (uint64_t x = ft; x; x &= x - 1) ++n;
    std::vector<uint8_t> claro(b.begin() + kCab, b.end() - 4);
    uint8_t soma = 0;
    for (size_t k = 0; k < claro.size(); ++k) {
        claro[k] ^= static_cast<uint8_t>(k + kT[soma & 31] + kT[(n + k) & 31]);
        soma = static_cast<uint8_t>(soma + claro[k]);
    }
    return Crc(claro.data(), claro.size()) == crc;
}

bool Gravar(int slot, const std::vector<uint8_t>& b)
{
    if (slot < 1 || slot > kSlots || b.empty()) return false;
    const std::wstring alvo = Pasta() + NomeSlot(slot), tmp = alvo + L".tmp";
    const bool existe = GetFileAttributesW(alvo.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (existe && !teste::Quebrado(teste::Q_SAVE_PORCIMA)) { Log("[saves] slot %d ja tem arquivo: nao grava por cima.", slot); return false; }
    FILE* f = nullptr;
    if (_wfopen_s(&f, tmp.c_str(), L"wb") != 0 || !f) { Log("[saves] nao abriu %ls.", tmp.c_str()); return false; }
    const bool ok = fwrite(b.data(), 1, b.size(), f) == b.size();
    fclose(f);
    if (!ok || !MoveFileExW(tmp.c_str(), alvo.c_str(), existe ? MOVEFILE_REPLACE_EXISTING : 0)) {
        DeleteFileW(tmp.c_str());
        Log("[saves] falhou ao gravar o slot %d (erro %lu).", slot, GetLastError());
        return false;
    }
    Log("[saves] save do host gravado em HK GameSlot %d (%zu bytes)%s.", slot, b.size(), existe ? " (quebra saveporcima: POR CIMA)" : "");
    return true;
}

void Recarregar() { menu::RecarregarSaves(); }

uint64_t UltimaGravacao()
{
    uint64_t maior = 0;
    for (const auto& n : Nomes()) {
        WIN32_FILE_ATTRIBUTE_DATA at{};
        if (!GetFileAttributesExW((Pasta() + n).c_str(), GetFileExInfoStandard, &at)) continue;
        const uint64_t t = (static_cast<uint64_t>(at.ftLastWriteTime.dwHighDateTime) << 32) | at.ftLastWriteTime.dwLowDateTime;
        if (t > maior) maior = t;
    }
    return maior;
}

} // namespace saves
