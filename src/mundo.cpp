// Hora do dia e clima iguais nos dois jogos. Ver mundo.h e docs/MODLOG.md ("Hora e clima").
//
// Como o jogo guarda isso (IDA, DE; nomes do SDK SDmodding render/timeofday.hh):
//  - UFG::TimeOfDayManager e um objeto estatico em 0x2163510; Instance() (0x6AD80) inicializa na
//    primeira chamada e devolve o endereco;
//  - +0x20 m_GameSecondsPerRealSecond (velocidade do relogio), +0x24 m_SecondsSinceMidnight,
//    +0x34 m_WeatherState (0..2), +0x38 m_WeatherTarget, +0x3C m_NextWeatherTarget;
//    conferidos no decompilado sem tipos: o update do relogio le +0x20/+0x24 e o sorteio do
//    clima escreve +0x38/+0x3C;
//  - SetTime (0x6BDF0) faz fmod 86400 e acerta a hora "quantizada"; SetWeather (0x6BF10) poe estado,
//    alvo e proximo alvo no mesmo valor (limitado a 0..2); SetWeatherTarget (0x4BDE90) so o alvo.
// O convidado continua rodando o proprio relogio; so corrige quando se afasta do host.
#include "mundo.h"
#include "common.h"
#include "game.h"
#include "net.h"
#include "proto.h"
#include "teste.h"
#include <atomic>
#include <cmath>
#include <mutex>

using namespace proto;

namespace {

namespace rva {
constexpr uintptr_t TodInstance   = 0x6AD80;   // TimeOfDayManager::Instance()
constexpr uintptr_t TodSetTime    = 0x6BDF0;   // SetTime(this, f32 segundos, bool regular)
constexpr uintptr_t TodSetWeather = 0x6BF10;   // SetWeather(this, f32)
constexpr uintptr_t TodSetTarget  = 0x4BDE90;  // SetWeatherTarget(this, f32)
}
namespace off {
constexpr uintptr_t Velocidade = 0x20;
constexpr uintptr_t Segundos   = 0x24;
constexpr uintptr_t Clima      = 0x34;
constexpr uintptr_t ClimaAlvo  = 0x38;
}

constexpr float kDia          = 86400.0f;
constexpr float kToleranciaS  = 20.0f;   // segundos de jogo (o relogio anda ~30 s de jogo por segundo real)
constexpr float kToleranciaCl = 0.05f;

using Instance_t  = void*(__fastcall*)();
using SetTime_t   = void(__fastcall*)(void*, float, bool);
using SetFloat_t  = void(__fastcall*)(void*, float);

template <typename F>
F Fn(uintptr_t r) { return reinterpret_cast<F>(game::Base() + r); }

struct Estado { float seg, vel, clima, alvo; };

std::mutex s_mtx;
std::vector<uint8_t> s_saida;     // host: so o pacote mais novo
bool      s_temNovo = false;      // convidado: chegou pacote ainda nao aplicado
PktMundo  s_ult{};
uint32_t  s_seq = 0;
DWORD     s_ultEnvio = 0;
uint32_t  s_enviados = 0, s_recebidos = 0, s_corrHora = 0, s_corrClima = 0, s_corrVel = 0;
std::atomic<bool>  s_pedeStatus{ false };
std::atomic<float> s_pedeHora{ -1.0f };    // < 0 = nada pedido
std::atomic<float> s_pedeClima{ -1.0f };

void* Tod()
{
    __try { return Fn<Instance_t>(rva::TodInstance)(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

bool Ler(Estado& e)
{
    uintptr_t t = reinterpret_cast<uintptr_t>(Tod());
    if (!t) return false;
    __try {
        e.seg   = *reinterpret_cast<float*>(t + off::Segundos);
        e.vel   = *reinterpret_cast<float*>(t + off::Velocidade);
        e.clima = *reinterpret_cast<float*>(t + off::Clima);
        e.alvo  = *reinterpret_cast<float*>(t + off::ClimaAlvo);
        return std::isfinite(e.seg) && std::isfinite(e.clima);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// Diferenca host - local em segundos, pelo caminho mais curto no relogio de 24 h.
float DiferencaHora(float host, float local)
{
    float d = fmodf(host - local, kDia);
    if (d > kDia / 2) d -= kDia;
    if (d < -kDia / 2) d += kDia;
    return d;
}

void FmtHora(float s, char* buf, size_t n)
{
    int t = static_cast<int>(s) % 86400; if (t < 0) t += 86400;
    snprintf(buf, n, "%02d:%02d", t / 3600, (t / 60) % 60);
}

void SetTime(float seg)
{
    void* t = Tod(); if (!t) return;
    __try { Fn<SetTime_t>(rva::TodSetTime)(t, seg, false); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[mundo] ERRO ao mudar a hora."); }
}

void SetClima(float clima, float alvo)
{
    void* t = Tod(); if (!t) return;
    __try {
        Fn<SetFloat_t>(rva::TodSetWeather)(t, clima);
        Fn<SetFloat_t>(rva::TodSetTarget)(t, alvo);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) { Log("[mundo] ERRO ao mudar o clima."); }
}

void SetAlvo(float alvo)
{
    void* t = Tod(); if (!t) return;
    __try { Fn<SetFloat_t>(rva::TodSetTarget)(t, alvo); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
}

bool SetVel(float v)
{
    uintptr_t t = reinterpret_cast<uintptr_t>(Tod());
    if (!t) return false;
    __try { *reinterpret_cast<float*>(t + off::Velocidade) = v; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void HostPasso(DWORD agora)
{
    if (agora - s_ultEnvio < 1000) return;
    s_ultEnvio = agora;
    if (teste::Quebrado(teste::Q_MUNDO)) return;   // gemeo mutante: o teste do mundo tem que falhar
    Estado e{};
    if (!Ler(e)) return;
    PktMundo p{};
    p.type = PKT_MUNDO; p.seq = ++s_seq;
    p.segundos = e.seg; p.velocidade = e.vel; p.clima = e.clima; p.climaAlvo = e.alvo;
    std::lock_guard<std::mutex> lk(s_mtx);
    s_saida.assign(reinterpret_cast<uint8_t*>(&p), reinterpret_cast<uint8_t*>(&p) + sizeof(p));
    ++s_enviados;
}

void ConvidadoPasso()
{
    PktMundo h{};
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        if (!s_temNovo) return;
        h = s_ult; s_temNovo = false;
    }
    Estado e{};
    if (!Ler(e)) return;
    char a[8], b[8];
    float d = DiferencaHora(h.segundos, e.seg);
    if (fabsf(d) > kToleranciaS) {
        SetTime(h.segundos);
        ++s_corrHora;
        if (s_corrHora <= 3 || fabsf(d) > 600.0f) {
            FmtHora(e.seg, a, sizeof(a)); FmtHora(h.segundos, b, sizeof(b));
            Log("[mundo] hora acertada pelo host: %s -> %s.", a, b);
        }
    }
    // Velocidade do relogio (missoes e cutscenes param ou aceleram o relogio).
    if (std::isfinite(h.velocidade) && fabsf(h.velocidade - e.vel) > 0.01f && SetVel(h.velocidade)) ++s_corrVel;
    if (fabsf(h.clima - e.clima) > kToleranciaCl) {
        SetClima(h.clima, h.climaAlvo);
        ++s_corrClima;
        if (s_corrClima <= 3 || fabsf(h.clima - e.clima) > 0.5f)
            Log("[mundo] clima acertado pelo host: %.2f -> %.2f (alvo %.2f).", e.clima, h.clima, h.climaAlvo);
    } else if (fabsf(h.climaAlvo - e.alvo) > 0.01f) {
        SetAlvo(h.climaAlvo);   // o sorteio de clima do convidado nao vale: o host decide
    }
}

void StatusAgora()
{
    Estado e{};
    char a[8] = "?";
    bool ok = Ler(e);
    if (ok) FmtHora(e.seg, a, sizeof(a));
    const char* modo = net::GetMode() == net::Mode::Host ? "host (manda)" : net::GetMode() == net::Mode::Client ? "convidado (copia)" : "sem rede";
    if (ok) Log("[mundo] hora %s (%.0f s, relogio x%.1f), clima %.2f (alvo %.2f); %s.", a, e.seg, e.vel, e.clima, e.alvo, modo);
    else    Log("[mundo] hora/clima ainda nao disponiveis; %s.", modo);
    Log("[mundo] enviados %u, recebidos %u, correcoes: hora %u, clima %u, velocidade %u.",
        s_enviados, s_recebidos, s_corrHora, s_corrClima, s_corrVel);
}

void PublicarParaTeste(DWORD agora)
{
    static DWORD ult = 0;
    if (!teste::Ativo() || agora - ult < 250) return;
    ult = agora;
    teste::Mundo m;
    Estado e{};
    m.tem = Ler(e);
    if (m.tem) { m.segundos = e.seg; m.velocidade = e.vel; m.clima = e.clima; m.climaAlvo = e.alvo; }
    m.enviados = s_enviados; m.recebidos = s_recebidos; m.corrHora = s_corrHora; m.corrClima = s_corrClima;
    teste::PublicarMundo(m);
}

} // namespace

namespace mundo {

void Atualizar()
{
    if (!game::IsKnownBuild()) return;
    DWORD agora = GetTickCount();
    // Cada pedido tem a sua vaga: "hora" e "clima" seguidos no mesmo quadro nao se apagam.
    if (s_pedeStatus.exchange(false)) StatusAgora();
    float h = s_pedeHora.exchange(-1.0f);
    if (h >= 0.0f) {
        SetTime(h * 3600.0f);
        char a[8]; FmtHora(h * 3600.0f, a, sizeof(a));
        Log("[mundo] hora mudada para %s%s.", a, net::GetMode() == net::Mode::Client ? " (voce e o convidado: o host vai corrigir)" : "");
    }
    float v = s_pedeClima.exchange(-1.0f);
    if (v >= 0.0f) {
        SetClima(v, v);
        Log("[mundo] clima mudado para %.2f%s.", v, net::GetMode() == net::Mode::Client ? " (voce e o convidado: o host vai corrigir)" : "");
    }
    if (net::Remote().connected) {
        if (net::GetMode() == net::Mode::Host) HostPasso(agora);
        else if (net::GetMode() == net::Mode::Client) ConvidadoPasso();
    }
    PublicarParaTeste(agora);
}

void PegarSaida(std::vector<std::vector<uint8_t>>& out)
{
    std::lock_guard<std::mutex> lk(s_mtx);
    if (s_saida.empty()) return;
    out.push_back(std::move(s_saida));
    s_saida.clear();
}

void Receber(const void* data, size_t len)
{
    if (len < sizeof(PktMundo)) return;
    PktMundo p;
    memcpy(&p, data, sizeof(p));
    if (!std::isfinite(p.segundos) || !std::isfinite(p.clima) || !std::isfinite(p.climaAlvo)) return;
    std::lock_guard<std::mutex> lk(s_mtx);
    if (s_temNovo && static_cast<int32_t>(p.seq - s_ult.seq) <= 0) return;   // fora de ordem
    s_ult = p; s_temNovo = true;
    ++s_recebidos;
}

void Status() { s_pedeStatus = true; }
void MudarHora(float horas)
{
    if (!(horas >= 0.0f && horas <= 24.0f)) { Log("Uso: hora <0-24> (ex.: hora 13.5 = 13:30)"); return; }
    s_pedeHora = horas;
}
void MudarClima(float clima)
{
    if (!(clima >= 0.0f && clima <= 2.0f)) { Log("Uso: clima <0-2> (0 sem chuva, 2 o maximo)"); return; }
    s_pedeClima = clima;
}

} // namespace mundo
