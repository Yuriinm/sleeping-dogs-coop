// Rede ruim dentro do mod. Ver caos.h e docs/MODLOG.md ("Rede ruim").
//
// Como funciona: o win32.c do ENet e compilado com enet_socket_send/enet_socket_receive renomeadas para
// *_real (src/enet_win32_caos.c). As funcoes abaixo tomam o lugar delas para o protocol.c do ENet:
//  - envio: cada datagrama passa pelo modelo; perdido = finge que mandou; senao vai para a fila com a hora de sair;
//  - recebimento: le tudo o que chegou no socket, passa pelo modelo, poe na fila; devolve ao ENet so o que ja venceu.
// O ENet chama o recebimento a cada enet_host_service (net::Tick, uma vez por quadro), entao a fila anda por quadro.
// Desligado e com a fila vazia, as funcoes so repassam para as _real (custo zero na partida normal).
#include "caos.h"
#include "common.h"
#include <enet/enet.h>
#include "coopchaos/impair.h"
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <mutex>

extern "C" int enet_socket_send_real(ENetSocket, const ENetAddress*, const ENetBuffer*, size_t);
extern "C" int enet_socket_receive_real(ENetSocket, ENetAddress*, ENetBuffer*, size_t);

namespace {

struct Item {
    double quando = 0;
    uint64_t ordem = 0;
    ENetSocket sock{};
    ENetAddress addr{};
    bool temAddr = false;
    std::vector<uint8_t> dados;
};
// Heap de minimo por (quando, ordem): sai primeiro o que vence primeiro; empate na ordem de chegada.
struct DepoisDe {
    bool operator()(const Item& a, const Item& b) const { return a.quando != b.quando ? a.quando > b.quando : a.ordem > b.ordem; }
};

std::mutex s_mtx;
bool s_ativo = false;
std::string s_perfil;
std::unique_ptr<coopchaos::Impairment> s_env, s_rec;
std::vector<Item> s_filaEnv, s_filaRec;
uint64_t s_ordem = 0;
double s_quedaAte = -1;
caos::Contadores s_c;

double Agora()
{
    static const double kFreq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return static_cast<double>(f.QuadPart); }();
    LARGE_INTEGER t; QueryPerformanceCounter(&t);
    return static_cast<double>(t.QuadPart) * 1000.0 / kFreq;
}

void Por(std::vector<Item>& fila, double quando, ENetSocket sock, const ENetAddress* addr, const std::vector<uint8_t>& d)
{
    Item it;
    it.quando = quando; it.ordem = ++s_ordem; it.sock = sock; it.dados = d;
    if (addr) { it.addr = *addr; it.temAddr = true; }
    fila.push_back(std::move(it));
    std::push_heap(fila.begin(), fila.end(), DepoisDe{});
}

Item Tirar(std::vector<Item>& fila)
{
    std::pop_heap(fila.begin(), fila.end(), DepoisDe{});
    Item it = std::move(fila.back());
    fila.pop_back();
    return it;
}

// Manda o que ja venceu na fila de envio (desligado: manda tudo). Fora do lock na hora de chamar o socket.
void BombearEnvio()
{
    std::vector<Item> sair;
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        double agora = Agora();
        while (!s_filaEnv.empty() && (!s_ativo || s_filaEnv.front().quando <= agora)) sair.push_back(Tirar(s_filaEnv));
    }
    for (auto& it : sair) {
        ENetBuffer b;
        b.data = it.dados.data(); b.dataLength = it.dados.size();
        enet_socket_send_real(it.sock, it.temAddr ? &it.addr : nullptr, &b, 1);
    }
}

void Contar(coopchaos::Verdict& v, uint32_t& vistos, uint32_t& perdidos, uint32_t& dup)
{
    ++vistos;
    if (v.dropped()) ++perdidos;
    else if (v.delaysMs.size() > 1) ++dup;
}

} // namespace

// ---- As duas funcoes que o ENet chama (no lugar das do win32.c) ------------------------------------------------
extern "C" int enet_socket_send(ENetSocket sock, const ENetAddress* addr, const ENetBuffer* bufs, size_t n)
{
    {
        std::unique_lock<std::mutex> lk(s_mtx);
        if (s_ativo) {
            size_t total = 0;
            for (size_t i = 0; i < n; ++i) total += bufs[i].dataLength;
            std::vector<uint8_t> d;
            d.reserve(total);
            for (size_t i = 0; i < n; ++i) {
                const uint8_t* p = static_cast<const uint8_t*>(bufs[i].data);
                d.insert(d.end(), p, p + bufs[i].dataLength);
            }
            double agora = Agora();
            coopchaos::Verdict v = s_env->decide(agora, static_cast<uint32_t>(total));
            Contar(v, s_c.envVistos, s_c.envPerdidos, s_c.envDuplicados);
            if (!v.dropped()) {
                if (v.corrupt) s_env->flipBit(d);
                for (double atraso : v.delaysMs) Por(s_filaEnv, agora + atraso, sock, addr, d);
            }
            lk.unlock();
            BombearEnvio();
            return static_cast<int>(total);   // perdido tambem "foi enviado": o ENet nao pode saber
        }
        if (s_filaEnv.empty()) { lk.unlock(); return enet_socket_send_real(sock, addr, bufs, n); }
    }
    BombearEnvio();   // acabou de desligar: esvazia a fila antes, para nao trocar a ordem
    return enet_socket_send_real(sock, addr, bufs, n);
}

extern "C" int enet_socket_receive(ENetSocket sock, ENetAddress* addr, ENetBuffer* bufs, size_t n)
{
    bool normal;
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        normal = !s_ativo && s_filaRec.empty();
    }
    BombearEnvio();
    if (normal) return enet_socket_receive_real(sock, addr, bufs, n);   // caos desligado
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        if (s_ativo) {
            // Tira tudo o que chegou no socket e passa pelo modelo.
            static uint8_t tmp[ENET_PROTOCOL_MAXIMUM_MTU];
            for (int k = 0; k < 256; ++k) {
                ENetAddress a{};
                ENetBuffer b;
                b.data = tmp; b.dataLength = sizeof(tmp);
                int r = enet_socket_receive_real(sock, &a, &b, 1);
                if (r == -2) continue;   // datagrama grande demais: o ENet tambem ignora
                if (r < 0) return -1;
                if (r == 0) break;
                std::vector<uint8_t> d(tmp, tmp + r);
                double agora = Agora();
                coopchaos::Verdict v = s_rec->decide(agora, static_cast<uint32_t>(r));
                Contar(v, s_c.recVistos, s_c.recPerdidos, s_c.recDuplicados);
                if (v.dropped()) continue;
                if (v.corrupt) s_rec->flipBit(d);
                for (double atraso : v.delaysMs) Por(s_filaRec, agora + atraso, sock, &a, d);
            }
        }
        double agora = Agora();
        while (!s_filaRec.empty() && (!s_ativo || s_filaRec.front().quando <= agora)) {
            Item it = Tirar(s_filaRec);
            if (it.sock != sock) continue;   // de um host antigo (desconectou e abriu outro)
            size_t len = std::min(it.dados.size(), n ? bufs[0].dataLength : 0);
            if (len) memcpy(bufs[0].data, it.dados.data(), len);
            if (addr) *addr = it.addr;
            return static_cast<int>(len);
        }
    }
    if (!caos::Ativo()) return enet_socket_receive_real(sock, addr, bufs, n);   // fila acabou depois de desligar
    return 0;
}

// ---- API -------------------------------------------------------------------------------------------------------
namespace caos {

const std::vector<std::string>& Perfis()
{
    static const std::vector<std::string> v = [] {
        std::vector<std::string> r;
        for (const auto& kv : coopchaos::allProfiles()) r.push_back(kv.first);
        return r;
    }();
    return v;
}

bool Ligar(const char* perfil)
{
    coopchaos::Params p;
    bool achou = false;
    for (const auto& kv : coopchaos::allProfiles()) if (kv.first == perfil) { p = kv.second; achou = true; }
    if (!achou) { Log("[caos] perfil desconhecido: %s", perfil); return false; }
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        s_env = std::make_unique<coopchaos::Impairment>(p, "envio");
        s_rec = std::make_unique<coopchaos::Impairment>(p, "recebimento");
        s_perfil = perfil;
        s_ativo = true;
        s_quedaAte = -1;
        s_c = Contadores{};
    }
    Log("[caos] rede ruim LIGADA: %s (%s). Ligue em um PC so.", perfil, Descricao(perfil).c_str());
    return true;
}

void Desligar()
{
    bool estava;
    {
        std::lock_guard<std::mutex> lk(s_mtx);
        estava = s_ativo;
        s_ativo = false;
        s_quedaAte = -1;
    }
    if (estava) Log("[caos] rede ruim desligada (perdidos: envio %u de %u, recebimento %u de %u).",
                    s_c.envPerdidos, s_c.envVistos, s_c.recPerdidos, s_c.recVistos);
}

void Queda(float segundos)
{
    if (!(segundos > 0 && segundos <= 120)) { Log("Uso: caos queda <1-120 segundos>"); return; }
    if (!Ativo()) Ligar("lan");
    std::lock_guard<std::mutex> lk(s_mtx);
    s_quedaAte = Agora() + segundos * 1000.0;
    if (s_env) s_env->disconnectUntil(s_quedaAte);
    if (s_rec) s_rec->disconnectUntil(s_quedaAte);
    Log("[caos] QUEDA: nada passa por %.0f s.", segundos);
}

bool Ativo() { std::lock_guard<std::mutex> lk(s_mtx); return s_ativo; }
bool EmQueda() { std::lock_guard<std::mutex> lk(s_mtx); return s_ativo && Agora() < s_quedaAte; }
std::string Perfil() { std::lock_guard<std::mutex> lk(s_mtx); return s_ativo ? s_perfil : std::string(); }

std::string Descricao(const std::string& perfil)
{
    for (const auto& kv : coopchaos::allProfiles()) {
        if (kv.first != perfil) continue;
        const auto& p = kv.second;
        char b[160];
        int k = snprintf(b, sizeof(b), "%.0f ms +/- %.0f cada lado, perda %.1f%%", p.latencyMs, p.jitterMs, p.expectedLoss() * 100.0);
        if (p.reorder > 0) k += snprintf(b + k, sizeof(b) - k, ", fora de ordem %.0f%%", p.reorder * 100.0);
        if (p.duplicate > 0) k += snprintf(b + k, sizeof(b) - k, ", duplicados %.1f%%", p.duplicate * 100.0);
        if (p.bandwidthBps > 0) snprintf(b + k, sizeof(b) - k, ", banda %.0f kbit/s", p.bandwidthBps / 1000.0);
        return b;
    }
    return "?";
}

Contadores Ler()
{
    std::lock_guard<std::mutex> lk(s_mtx);
    Contadores c = s_c;
    c.naFila = static_cast<uint32_t>(s_filaEnv.size() + s_filaRec.size());
    return c;
}

void Comando(int n, const char* a1, const char* a2)
{
    if (n < 2) {
        if (!Ativo()) { Log("[caos] desligado. Perfis: lan, good_wifi, bad_wifi, mobile_tether, transatlantic, hell. Uso: caos <perfil> | caos 0 | caos queda <s>"); return; }
        Contadores c = Ler();
        Log("[caos] %s%s: envio %u (perdidos %u, duplicados %u), recebimento %u (perdidos %u, duplicados %u), na fila %u.",
            Perfil().c_str(), EmQueda() ? " EM QUEDA" : "", c.envVistos, c.envPerdidos, c.envDuplicados,
            c.recVistos, c.recPerdidos, c.recDuplicados, c.naFila);
        return;
    }
    if (!_stricmp(a1, "0") || !_stricmp(a1, "desligar") || !_stricmp(a1, "off")) { Desligar(); return; }
    if (!_stricmp(a1, "queda")) { Queda(n >= 3 ? static_cast<float>(atof(a2)) : 8.0f); return; }
    Ligar(a1);
}

} // namespace caos
