#include "net.h"
#include "proto.h"
#include "fantoche.h"
#include "npc.h"
#include "obj.h"
#include "combate.h"
#include "mundo.h"
#include "veiculo.h"
#include "sala.h"
#include "placar.h"
#include "teste.h"
#include <vector>
#include <cstring>
#include <cstdio>

namespace net {

using namespace proto;

// ------------------------------------------------------------ estado
static bool       s_init   = false;
static Mode       s_mode   = Mode::Off;
static ENetHost*  s_enet   = nullptr;
static ENetPeer*  s_peer   = nullptr; // o outro jogador (so 2 jogadores por enquanto)
static RemoteInfo s_remote;
static uint32_t   s_seq    = 0;
static DWORD      s_lastSend = 0;
static char       s_status[128] = "Desligado";
static bool       s_helloOk = false;
static uint32_t   s_quedasRemotas = 0;   // DISCONNECT do peer (o outro saiu ou a conexao caiu)  // so aceita os outros pacotes depois do HELLO com a mesma versao

// Motivo mandado no disconnect quando a versao nao bate: 0x56440000 | versao de quem recusou.
constexpr enet_uint32 kRecusaVersao = 0x56440000;
constexpr enet_uint32 kTempoLimiteMin = 15000;   // ms sem resposta antes de poder cair
constexpr enet_uint32 kTempoLimiteMax = 30000;   // ms sem resposta: cai com certeza

bool Init()
{
    if (s_init) return true;
    if (enet_initialize() != 0) { Log("ENet: falha ao iniciar."); return false; }
    s_init = true;
    return true;
}

void Shutdown()
{
    Disconnect();
    if (s_init) enet_deinitialize();
    s_init = false;
}

static void ResetRemote() { s_remote = RemoteInfo{}; s_helloOk = false; veiculo::Desconectou(); placar::Desconectou(); }

static void SendHello()
{
    if (!s_peer) return;
    PktHello h{};
    h.type = PKT_HELLO;
    h.magic = kMagic;
    h.protocol = kProtocol;
    strncpy_s(h.name, g_cfg.playerName, _TRUNCATE);
    strncpy_s(h.exeHash, game::BuildHash(), 16);
    ENetPacket* p = enet_packet_create(&h, sizeof(h), ENET_PACKET_FLAG_RELIABLE);
    enet_peer_send(s_peer, 0, p);
}

bool Host(int port)
{
    if (!Init()) return false;
    Disconnect();
    ENetAddress addr{};
    addr.host = ENET_HOST_ANY;
    addr.port = (enet_uint16)port;
    s_enet = enet_host_create(&addr, 1 /*1 convidado*/, kCanais, 0, 0);
    if (!s_enet) {
        Log("Nao consegui abrir a porta UDP %d (ja esta em uso?).", port);
        snprintf(s_status, sizeof(s_status), "Erro ao abrir a porta %d", port);
        return false;
    }
    s_mode = Mode::Host;
    snprintf(s_status, sizeof(s_status), "Host na porta %d, esperando o amigo", port);
    Log("Hospedando na porta UDP %d. Passe o seu IP do Radmin (26.x.x.x) para o amigo.", port);
    return true;
}

bool Connect(const char* ip, int port)
{
    if (!Init()) return false;
    Disconnect();
    s_enet = enet_host_create(nullptr, 1, kCanais, 0, 0);
    if (!s_enet) { Log("ENet: falha ao criar o cliente."); return false; }
    ENetAddress addr{};
    if (enet_address_set_host(&addr, ip) != 0) {
        Log("Endereco invalido: %s", ip);
        enet_host_destroy(s_enet); s_enet = nullptr;
        return false;
    }
    addr.port = (enet_uint16)port;
    s_peer = enet_host_connect(s_enet, &addr, kCanais, 0);
    if (!s_peer) {
        Log("ENet: falha ao conectar.");
        enet_host_destroy(s_enet); s_enet = nullptr;
        return false;
    }
    s_mode = Mode::Client;
    snprintf(s_status, sizeof(s_status), "Conectando em %s:%d...", ip, port);
    Log("Conectando em %s:%d ...", ip, port);
    strncpy_s(g_cfg.lastIp, ip, _TRUNCATE);
    ConfigSave();
    return true;
}

void Disconnect()
{
    if (s_peer) {
        enet_peer_disconnect_now(s_peer, 0);
        s_peer = nullptr;
    }
    if (s_enet) {
        enet_host_flush(s_enet);
        enet_host_destroy(s_enet);
        s_enet = nullptr;
    }
    if (s_mode != Mode::Off) Log("Rede desligada.");
    s_mode = Mode::Off;
    ResetRemote();
    snprintf(s_status, sizeof(s_status), "Desligado");
}

static void OnReceive(const uint8_t* data, size_t len)
{
    if (len < 1) return;
    s_remote.lastRecv = GetTickCount();
    switch (data[0]) {
    case PKT_HELLO: {
        if (len < sizeof(PktHello)) return;
        PktHello h;
        memcpy(&h, data, sizeof(h));
        if (h.magic != kMagic) { Log("Pacote HELLO invalido."); return; }
        h.name[31] = 0; h.exeHash[16] = 0;
        strncpy_s(s_remote.name, h.name, _TRUNCATE);
        Log("Amigo identificado: '%s' (protocolo %u).", h.name, h.protocol);
        if (h.protocol != kProtocol && !teste::Quebrado(teste::Q_VERSAO)) {
            // Pacotes de outra versao tem outro formato: misturar da bugs estranhos ou crash. Recusa.
            Log("RECUSADO: o mod do amigo e de outra versao (dele %u, seu %u). Os dois precisam da mesma versao do sdcoop.",
                h.protocol, kProtocol);
            snprintf(s_status, sizeof(s_status), "Recusado: versao do mod diferente (amigo %u, voce %u)", h.protocol, kProtocol);
            if (s_peer) enet_peer_disconnect_later(s_peer, kRecusaVersao | kProtocol);
            s_remote.connected = false;
            s_remote.recusado = true;
            return;
        }
        s_helloOk = true;
        fantoche::AmigoConectou(h.name);
        if (_strnicmp(h.exeHash, game::BuildHash(), 16) != 0)
            Log("AVISO: o exe do jogo do amigo e diferente do seu (%s...).", h.exeHash);
        break;
    }
    default:
        if (!s_helloOk) return;   // nada antes do HELLO com a mesma versao
        break;
    }
    switch (data[0]) {
    case PKT_STATE: {
        if (len < sizeof(PktState)) return;
        PktState s;
        memcpy(&s, data, sizeof(s));
        s_remote.hasPos = (s.flags & ST_POS) != 0;
        if (s_remote.hasPos) s_remote.pos = { s.x, s.y, s.z };
        fantoche::ReceberEstado(data, len);
        break;
    }
    case PKT_NPC:
        if (s_mode == Mode::Client) npc::Receber(data, len);
        break;
    case PKT_NPC_ROUPA:
        if (s_mode == Mode::Client) npc::ReceberRoupa(data, len);
        break;
    case PKT_GOLPE:
        combate::Receber(data, len);
        break;
    case PKT_MUNDO:
        if (s_mode == Mode::Client) mundo::Receber(data, len);
        break;
    case PKT_OBJ:
        obj::Receber(data, len);
        break;
    case PKT_VEIC:
        veiculo::Receber(data, len);
        break;
    case PKT_VEIC_EVT:
        veiculo::ReceberEvento(data, len);
        break;
    case PKT_SALA:
    case PKT_SAVE:
        sala::Receber(data, len);
        break;
    case PKT_INFO:
        placar::Receber(data, len);
        break;
    default: break;
    }
}

void Tick()
{
    if (!s_enet) return;

    // Tempo limite: o padrao do ENet derruba a conexao depois de ~5 s sem resposta (wifi que engasga,
    // Radmin que troca de rota). Com 15 s minimo / 30 s maximo, uma queda curta so atrasa os pacotes.
    // Conferido a cada quadro para a quebra "queda" (volta ao padrao) valer com a conexao ja aberta.
    if (s_peer && s_remote.connected) {
        const enet_uint32 minimo = teste::Quebrado(teste::Q_QUEDA) ? ENET_PEER_TIMEOUT_MINIMUM : kTempoLimiteMin;
        if (s_peer->timeoutMinimum != minimo) enet_peer_timeout(s_peer, 0, minimo, kTempoLimiteMax);
    }

    ENetEvent ev;
    while (enet_host_service(s_enet, &ev, 0) > 0) {
        switch (ev.type) {
        case ENET_EVENT_TYPE_CONNECT: {
            char ip[64] = "?";
            enet_address_get_host_ip(&ev.peer->address, ip, sizeof(ip));
            if (s_mode == Mode::Host && s_peer && s_peer != ev.peer) {
                // Ja tem alguem: recusa o segundo.
                enet_peer_disconnect_now(ev.peer, 0);
                break;
            }
            s_peer = ev.peer;
            s_remote.connected = true;
            s_remote.lastRecv = GetTickCount();
            Log("Conectado com %s.", ip);
            snprintf(s_status, sizeof(s_status), "%s conectado com %s",
                     s_mode == Mode::Host ? "Host" : "Cliente", ip);
            SendHello();
            break;
        }
        case ENET_EVENT_TYPE_RECEIVE:
            OnReceive(ev.packet->data, ev.packet->dataLength);
            enet_packet_destroy(ev.packet);
            break;
        case ENET_EVENT_TYPE_DISCONNECT:
            if (ev.peer == s_peer) {
                ++s_quedasRemotas;
                bool recusa = (ev.data & 0xFFFF0000u) == kRecusaVersao;
                bool euRecusei = s_remote.recusado;
                if (recusa)
                    Log("RECUSADO pelo amigo: o mod dele e de outra versao (dele %u, seu %u). Os dois precisam da mesma versao do sdcoop.",
                        static_cast<unsigned>(ev.data & 0xFFFF), kProtocol);
                else if (!euRecusei)
                    Log("O amigo desconectou (ou a conexao caiu).");
                s_peer = nullptr;
                ResetRemote();
                if (recusa)
                    snprintf(s_status, sizeof(s_status), "Recusado: versao do mod diferente (amigo %u, voce %u)",
                             static_cast<unsigned>(ev.data & 0xFFFF), kProtocol);
                else if (euRecusei) {}   // mantem a mensagem da recusa
                else if (s_mode == Mode::Host)
                    snprintf(s_status, sizeof(s_status), "Host, esperando o amigo");
                else {
                    snprintf(s_status, sizeof(s_status), "Sem conexao");
                }
            }
            break;
        default: break;
        }
    }

    if (s_peer && s_remote.connected && s_helloOk) {
        s_remote.pingMs = s_peer->roundTripTime;
        DWORD now = GetTickCount();
        if (now - s_lastSend >= 1000 / kSendHz) {
            s_lastSend = now;
            // Posicao, direcao e pose do jogador local (montadas no thread do jogo).
            uint8_t buf[kMaxState];
            size_t n = fantoche::MontarEstado(buf, sizeof(buf));
            if (n >= sizeof(PktState)) {
                PktState* st = reinterpret_cast<PktState*>(buf);
                st->type = PKT_STATE;
                st->seq = ++s_seq;
                ENetPacket* pk = enet_packet_create(buf, n, 0 /*nao confiavel, sequenciado*/);
                enet_peer_send(s_peer, 1, pk);
            }
        }
        // Objetos (portas): eventos confiaveis no canal 0, nos dois sentidos.
        {
            static std::vector<std::vector<uint8_t>> objs;
            objs.clear();
            obj::PegarSaida(objs);
            for (auto& b : objs) enet_peer_send(s_peer, 0, enet_packet_create(b.data(), b.size(), ENET_PACKET_FLAG_RELIABLE));
            std::vector<std::vector<uint8_t>> golpes;
            combate::PegarSaida(golpes);
            for (auto& b : golpes) enet_peer_send(s_peer, 0, enet_packet_create(b.data(), b.size(), ENET_PACKET_FLAG_RELIABLE));
            std::vector<std::vector<uint8_t>> salas;
            sala::PegarSaida(salas);
            for (auto& b : salas) enet_peer_send(s_peer, 0, enet_packet_create(b.data(), b.size(), ENET_PACKET_FLAG_RELIABLE));
            if (!salas.empty()) enet_host_flush(s_enet);   // o host vai carregar o jogo logo depois: sai ja
            // Placar do TAB: nome, dinheiro e ping, 1 por segundo, nao confiavel.
            std::vector<std::vector<uint8_t>> info;
            placar::PegarSaida(info);
            for (auto& b : info) enet_peer_send(s_peer, 1, enet_packet_create(b.data(), b.size(), 0));
        }
        // Veiculos: estado do dono (canal 3, nao confiavel) e eventos (canal 0, confiavel), nos dois sentidos.
        {
            static std::vector<std::vector<uint8_t>> est, evt;
            est.clear(); evt.clear();
            veiculo::PegarSaida(est, evt);
            for (auto& b : evt) enet_peer_send(s_peer, 0, enet_packet_create(b.data(), b.size(), ENET_PACKET_FLAG_RELIABLE));
            if (s_peer->channelCount > 3)
                for (auto& b : est) enet_peer_send(s_peer, 3, enet_packet_create(b.data(), b.size(), 0));
        }
        // Host: hora e clima (1 por segundo, nao confiavel; o proximo corrige se um se perder).
        if (s_mode == Mode::Host) {
            std::vector<std::vector<uint8_t>> mund;
            mundo::PegarSaida(mund);
            for (auto& b : mund) enet_peer_send(s_peer, 1, enet_packet_create(b.data(), b.size(), 0));
        }
        // Host: NPCs perto dos dois jogadores (montados no thread do jogo a kNpcHz).
        if (s_mode == Mode::Host && s_peer->channelCount > 2) {
            static std::vector<std::vector<uint8_t>> npcs;
            npcs.clear();
            npc::PegarSaida(npcs);
            for (auto& b : npcs) enet_peer_send(s_peer, 2, enet_packet_create(b.data(), b.size(), 0));
        }
    }
}

Mode GetMode() { return s_mode; }
const RemoteInfo& Remote() { return s_remote; }
const char* StatusText() { return s_status; }
uint32_t QuedasRemotas() { return s_quedasRemotas; }

} // namespace net
