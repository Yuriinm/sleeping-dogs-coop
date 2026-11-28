// Scaleform: Invoke, SetVariable e GetVariable com as funcoes do proprio jogo.
//   Invoke      0x8E6750 (movie, funcao, GFxValue* resultado, GFxValue* args, n)
//   SetVariable 0x90EB90 (movie, caminho, GFxValue*, 1)   (UIHKScreenSaveLoad::vf1 troca "mc_header.tf_header.text" assim)
//   GetVariable 0x8E0EB0 (movie, GFxValue* saida, caminho) (o menu le "gSelectedItem" assim)
// GFxValue do jogo: 0x30 bytes; +16 ObjectInterface*, +24 tipo (2 bool, 5 numero, 6 texto; bit 0x40 = gerenciado),
// +32 valor (texto gerenciado: ponteiro para o char*).
#include "common.h"
#include "game.h"
#include "scaleform.h"
#include <cstring>
#include <vector>

namespace {

constexpr uintptr_t kInvoke = 0x8E6750, kSetVar = 0x90EB90, kGetVar = 0x8E0EB0;

struct GVal {
    void* a = nullptr; void* b = nullptr; void* iface = nullptr;
    uint32_t tipo = 0; uint32_t pad = 0;
    union { double n; const char* s; bool b8; void* p; } v{};
    void* aux = nullptr;
};
static_assert(sizeof(GVal) == 0x30, "GFxValue do jogo tem 0x30 bytes");

using Invoke_t = char(__fastcall*)(void*, const char*, GVal*, GVal*, unsigned);
using SetVar_t = char(__fastcall*)(void*, const char*, GVal*, int);
using GetVar_t = char(__fastcall*)(void*, GVal*, const char*);
using Release_t = void(__fastcall*)(void*, GVal*, void*);

void Encher(GVal& g, const scaleform::Valor& v)
{
    switch (v.tipo) {
    case scaleform::Valor::Num:   g.tipo = 5; g.v.n = v.n; break;
    case scaleform::Valor::Texto: g.tipo = 6; g.v.s = v.s.c_str(); break;
    case scaleform::Valor::Bool:  g.tipo = 2; g.v.b8 = v.b; break;
    default: g.tipo = 0; break;
    }
}

void Soltar(GVal& g)
{
    if ((g.tipo & 0x40) && g.iface) {
        reinterpret_cast<Release_t>((*reinterpret_cast<void***>(g.iface))[2])(g.iface, &g, g.v.p);
        g.iface = nullptr;
    }
    g.tipo = 0;
}

char InvokeSeguro(void* movie, const char* f, GVal* args, unsigned n)
{
    __try { return reinterpret_cast<Invoke_t>(game::Base() + kInvoke)(movie, f, nullptr, args, n); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[scaleform] ERRO 0x%08X no Invoke %s.", GetExceptionCode(), f); return 0; }
}

char SetSeguro(void* movie, const char* c, GVal* g)
{
    __try { return reinterpret_cast<SetVar_t>(game::Base() + kSetVar)(movie, c, g, 1); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[scaleform] ERRO 0x%08X no SetVariable %s.", GetExceptionCode(), c); return 0; }
}

char GetSeguro(void* movie, const char* c, GVal* g)
{
    __try { return reinterpret_cast<GetVar_t>(game::Base() + kGetVar)(movie, g, c); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[scaleform] ERRO 0x%08X no GetVariable %s.", GetExceptionCode(), c); return 0; }
}

void* LerPtr(void* p, int off)
{
    __try { return p ? *reinterpret_cast<void**>(reinterpret_cast<uint8_t*>(p) + off) : nullptr; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

} // namespace

namespace scaleform {

void* MovieDaTela(void* tela) { return LerPtr(LerPtr(tela, 96), 320); }

bool Invocar(void* movie, const char* funcao, std::initializer_list<Valor> args)
{
    if (!movie) return false;
    std::vector<GVal> g(args.size());
    size_t i = 0;
    for (const auto& a : args) Encher(g[i++], a);
    InvokeSeguro(movie, funcao, g.empty() ? nullptr : g.data(), static_cast<unsigned>(g.size()));
    return true;
}

bool Definir(void* movie, const char* caminho, const Valor& v)
{
    if (!movie) return false;
    GVal g; Encher(g, v);
    return SetSeguro(movie, caminho, &g) != 0;
}

bool Ler(void* movie, const char* caminho, Valor* out)
{
    *out = Valor();
    if (!movie) return false;
    GVal g;
    if (!GetSeguro(movie, caminho, &g)) return false;
    switch (g.tipo & 0x8F) {
    case 5: case 3: case 4: out->tipo = Valor::Num; out->n = (g.tipo & 0x8F) == 5 ? g.v.n : static_cast<double>(*reinterpret_cast<int32_t*>(&g.v)); break;
    case 2: out->tipo = Valor::Bool; out->b = g.v.b8; break;
    case 6: {
        const char* s = (g.tipo & 0x40) ? *reinterpret_cast<const char* const*>(g.v.p) : g.v.s;
        out->tipo = Valor::Texto; out->s = s ? s : "";
        break;
    }
    default: break;
    }
    Soltar(g);
    return out->tipo != Valor::Nada;
}

} // namespace scaleform
