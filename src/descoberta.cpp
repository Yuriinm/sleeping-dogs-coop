// Descoberta de partidas: o host manda um anuncio UDP a cada 1 s, o convidado escuta e monta a lista.
// Pacote (62 bytes): "SDCOOP1" | u16 versao_proto | u16 porta_jogo | u8 estado | u8 jogadores | char nome[17]
//                    | char historia[32] (chave do titulo do save do host, ex. $SGTITLE_POPSTAR_START).
// O pacote antigo de 30 bytes (sem historia) continua aceito.
// Destinos: 255.255.255.255 (sai so por uma interface no Windows) e o broadcast de cada interface IPv4
// (endereco | ~mascara), assim o anuncio chega pela LAN e pelo Radmin (26.255.255.255).
// Socket proprio, fora do ENet; uma thread curta (100 ms) faz o envio e a escuta.
#include "common.h"
#include "descoberta.h"
#include "proto.h"
#include "teste.h"
#include <ws2tcpip.h>
#include <atomic>
#include <map>
#include <thread>
#include <algorithm>

namespace {

#pragma pack(push, 1)
struct Pacote {
    char     magia[7];
    uint16_t versao;
    uint16_t porta;
    uint8_t  estado;
    uint8_t  jogadores;
    char     nome[17];
    char     historia[32];
};
#pragma pack(pop)
static_assert(sizeof(Pacote) == 62, "pacote de anuncio com 62 bytes");
constexpr int kPacoteAntigo = 30;
std::string s_historia;   // s_mx
const char kMagia[7] = { 'S', 'D', 'C', 'O', 'O', 'P', '1' };
constexpr DWORD kValidade = 3000;

std::mutex s_mx;
std::map<std::string, descoberta::Partida> s_lista;   // chave: nome + "|" + porta
std::atomic<bool> s_anunciar{false}, s_procurar{false}, s_thread{false};
std::atomic<uint8_t> s_estado{1}, s_jogadores{1};

std::vector<uint32_t> Destinos()
{
    std::vector<uint32_t> d{ INADDR_BROADCAST };
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return d;
    INTERFACE_INFO info[32];
    DWORD bytes = 0;
    if (WSAIoctl(s, SIO_GET_INTERFACE_LIST, nullptr, 0, info, sizeof(info), &bytes, nullptr, nullptr) == 0) {
        for (DWORD i = 0; i < bytes / sizeof(INTERFACE_INFO); ++i) {
            if (!(info[i].iiFlags & IFF_UP) || (info[i].iiFlags & IFF_LOOPBACK)) continue;
            const uint32_t a = ntohl(info[i].iiAddress.AddressIn.sin_addr.s_addr);
            const uint32_t m = ntohl(info[i].iiNetmask.AddressIn.sin_addr.s_addr);
            const uint32_t b = htonl(a | ~m);
            if (std::find(d.begin(), d.end(), b) == d.end()) d.push_back(b);
        }
    }
    closesocket(s);
    return d;
}

void Enviar(SOCKET s, const std::vector<uint32_t>& destinos)
{
    if (teste::Quebrado(teste::Q_ANUNCIO)) return;
    Pacote p{};
    memcpy(p.magia, kMagia, sizeof(kMagia));
    p.versao = htons(proto::kProtocol);
    p.porta = htons(static_cast<uint16_t>(g_cfg.port));
    p.estado = s_estado;
    p.jogadores = s_jogadores;
    strncpy_s(p.nome, g_cfg.playerName, _TRUNCATE);
    {
        std::lock_guard<std::mutex> g(s_mx);
        strncpy_s(p.historia, s_historia.c_str(), _TRUNCATE);
    }
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_port = htons(static_cast<uint16_t>(g_cfg.portaAnuncio));
    for (uint32_t d : destinos) {
        to.sin_addr.s_addr = d;
        sendto(s, reinterpret_cast<const char*>(&p), sizeof(p), 0, reinterpret_cast<sockaddr*>(&to), sizeof(to));
    }
}

SOCKET AbrirEscuta()
{
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return s;
    BOOL sim = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&sim), sizeof(sim));   // 2 copias no mesmo PC
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_ANY);
    a.sin_port = htons(static_cast<uint16_t>(g_cfg.portaAnuncio));
    if (bind(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
        Log("[descoberta] nao consegui escutar a porta UDP %d (erro %d).", g_cfg.portaAnuncio, WSAGetLastError());
        closesocket(s);
        return INVALID_SOCKET;
    }
    Log("[descoberta] procurando partidas na porta UDP %d.", g_cfg.portaAnuncio);
    return s;
}

void Receber(const Pacote& p, const char* ip)
{
    char nome[18] = {}, historia[33] = {};
    memcpy(nome, p.nome, sizeof(p.nome));
    memcpy(historia, p.historia, sizeof(p.historia));
    const int porta = ntohs(p.porta);
    if (s_anunciar && porta == g_cfg.port && strcmp(nome, g_cfg.playerName) == 0) return;   // o meu proprio anuncio
    const std::string chave = std::string(nome) + "|" + std::to_string(porta);
    std::lock_guard<std::mutex> g(s_mx);
    auto it = s_lista.find(chave);
    const bool nova = it == s_lista.end();
    descoberta::Partida& x = s_lista[chave];
    if (nova) Log("[descoberta] partida de %s em %s:%d (versao %u).", nome, ip, porta, ntohs(p.versao));
    // Prefere o IP do Radmin (26.*): o mesmo host chega pela LAN e pelo Radmin.
    if (x.ip.empty() || strncmp(ip, "26.", 3) == 0 || x.ip.compare(0, 3, "26.") != 0) x.ip = ip;
    x.nome = nome;
    x.historia = historia;
    x.porta = porta;
    x.estado = p.estado;
    x.jogadores = p.jogadores;
    x.versaoOk = ntohs(p.versao) == proto::kProtocol;
    x.visto = GetTickCount();
}

void Laco()
{
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET env = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    BOOL sim = TRUE;
    if (env != INVALID_SOCKET) setsockopt(env, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&sim), sizeof(sim));
    SOCKET esc = INVALID_SOCKET;
    std::vector<uint32_t> destinos;
    ULONGLONG ultEnvio = 0, ultDestinos = 0;
    for (;;) {
        const ULONGLONG agora = GetTickCount64();
        if (s_anunciar && env != INVALID_SOCKET && agora - ultEnvio >= 1000) {
            if (destinos.empty() || agora - ultDestinos >= 5000) { destinos = Destinos(); ultDestinos = agora; }
            Enviar(env, destinos);
            ultEnvio = agora;
        }
        if (!s_anunciar) ultEnvio = 0;
        if (s_procurar && esc == INVALID_SOCKET) esc = AbrirEscuta();
        if (!s_procurar && esc != INVALID_SOCKET) { closesocket(esc); esc = INVALID_SOCKET; }
        if (esc == INVALID_SOCKET) { Sleep(100); continue; }
        fd_set fs;
        FD_ZERO(&fs);
        FD_SET(esc, &fs);
        timeval tv{ 0, 100 * 1000 };
        if (select(0, &fs, nullptr, nullptr, &tv) <= 0) continue;
        Pacote p{};
        sockaddr_in de{};
        int tam = sizeof(de);
        const int n = recvfrom(esc, reinterpret_cast<char*>(&p), sizeof(p), 0, reinterpret_cast<sockaddr*>(&de), &tam);
        if ((n != static_cast<int>(sizeof(p)) && n != kPacoteAntigo) || memcmp(p.magia, kMagia, sizeof(kMagia)) != 0) continue;
        if (n == kPacoteAntigo) memset(p.historia, 0, sizeof(p.historia));
        char ip[INET_ADDRSTRLEN] = {};
        inet_ntop(AF_INET, &de.sin_addr, ip, sizeof(ip));
        Receber(p, ip);
    }
}

void GarantirThread()
{
    if (s_thread.exchange(true)) return;
    std::thread(Laco).detach();   // vive ate o jogo fechar (dorme quando nao ha nada para fazer)
}

} // namespace

namespace descoberta {

void Anunciar(bool ligar, uint8_t estado, uint8_t jogadores)
{
    s_estado = estado;
    s_jogadores = jogadores;
    if (ligar != s_anunciar.exchange(ligar))
        Log(ligar ? "[descoberta] anunciando a partida (porta de anuncio %d)." : "[descoberta] anuncio desligado.", g_cfg.portaAnuncio);
    if (ligar) GarantirThread();
}

bool Anunciando() { return s_anunciar; }

void DefinirHistoria(const char* chave)
{
    std::lock_guard<std::mutex> g(s_mx);
    s_historia = chave ? chave : "";
}

void Procurar(bool ligar)
{
    s_procurar = ligar;
    if (ligar) GarantirThread();
    else { std::lock_guard<std::mutex> g(s_mx); s_lista.clear(); }
}

std::vector<Partida> Lista()
{
    std::vector<Partida> v;
    const DWORD agora = GetTickCount();
    std::lock_guard<std::mutex> g(s_mx);
    for (auto it = s_lista.begin(); it != s_lista.end();) {
        if (agora - it->second.visto > kValidade) it = s_lista.erase(it);
        else { v.push_back(it->second); ++it; }
    }
    return v;   // o map ja deixa em ordem de nome
}

std::string IpLocal()
{
    std::string melhor;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return melhor;
    INTERFACE_INFO info[32];
    DWORD bytes = 0;
    if (WSAIoctl(s, SIO_GET_INTERFACE_LIST, nullptr, 0, info, sizeof(info), &bytes, nullptr, nullptr) == 0) {
        for (DWORD i = 0; i < bytes / sizeof(INTERFACE_INFO); ++i) {
            if (!(info[i].iiFlags & IFF_UP) || (info[i].iiFlags & IFF_LOOPBACK)) continue;
            char t[INET_ADDRSTRLEN] = {};
            inet_ntop(AF_INET, &info[i].iiAddress.AddressIn.sin_addr, t, sizeof(t));
            if (!strncmp(t, "26.", 3)) return t;
            if (melhor.empty()) melhor = t;
        }
    }
    closesocket(s);
    return melhor;
}

} // namespace descoberta
