// Chamadas ao Scaleform (GFx) das telas do jogo, pelas mesmas funcoes que o jogo usa. Ver docs/MODLOG.md.
// Tudo na thread do jogo.
#pragma once
#include <string>
#include <initializer_list>

namespace scaleform {

struct Valor {
    enum Tipo { Nada, Num, Texto, Bool } tipo = Nada;
    double n = 0;
    std::string s;
    bool b = false;
    static Valor N(double v) { Valor x; x.tipo = Num; x.n = v; return x; }
    static Valor T(const char* v) { Valor x; x.tipo = Texto; x.s = v ? v : ""; return x; }
    static Valor B(bool v) { Valor x; x.tipo = Bool; x.b = v; return x; }
};

void* MovieDaTela(void* tela);   // GFx::Movie da UIScreen (*(*(tela+96)+320)), ou nullptr
bool Invocar(void* movie, const char* funcao, std::initializer_list<Valor> args = {});
bool Definir(void* movie, const char* caminho, const Valor& v);
bool Ler(void* movie, const char* caminho, Valor* out);

} // namespace scaleform
