// netprobe: finge ser o "amigo" para testar a rede do mod sem um segundo PC.
// Uso:
//   netprobe.exe [ip] [porta] [segundos] [modo] [atraso_ms] [perda_%]
//     segundos: 0 = ate fechar a janela (Ctrl+C)
//     modo:
//       (nada)  manda posicoes falsas em linha reta e mostra o que o jogo manda
//       seguir  anda em circulo (raio 3 m) em volta do jogador, sem animacao
//       eco     devolve o seu proprio estado (posicao, direcao e pose): o fantoche repete voce,
//               vindo pela rede, 1,5 m ao lado. atraso_ms e perda_% simulam internet ruim.
//       versao  se apresenta com outra versao do protocolo: o jogo tem que RECUSAR (sai com 0 se recusou)
//   netprobe.exe teste   confere a compactacao dos ossos (sem jogo)
#include <enet/enet.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <deque>
#include <vector>
#include <random>
#include "../src/proto.h"

using namespace proto;

static int AutoTeste()
{
    std::mt19937 rng(1234);
    std::uniform_real_distribution<float> u(-1.0f, 1.0f);
    float pior = 0;
    for (int i = 0; i < 200000; ++i) {
        float q[4] = {u(rng), u(rng), u(rng), u(rng)};
        float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
        if (n < 1e-3f) continue;
        for (float& c : q) c /= n;
        float r[4];
        UnpackQuat(PackQuat(q), r);
        float d = fabsf(q[0] * r[0] + q[1] * r[1] + q[2] * r[2] + q[3] * r[3]);
        if (d > 1) d = 1;
        float graus = 2.0f * acosf(d) * 57.29578f;
        if (graus > pior) pior = graus;
    }
    float mm = 0;
    for (float v = -3.0f; v <= 3.0f; v += 0.0007f) mm = fmaxf(mm, fabsf(PackMm(v) / 1000.0f - v) * 1000.0f);
    printf("pior erro de rotacao: %.3f graus | pior erro de posicao: %.2f mm | pacote com 116 ossos: %zu bytes\n",
           pior, mm, sizeof(PktState) + 116 * sizeof(OssoRede));
    bool ok = pior < 0.5f && mm <= 0.5f;
    printf(ok ? "OK\n" : "FALHOU\n");
    return ok ? 0 : 1;
}

struct Atrasado { unsigned quando; std::vector<uint8_t> dados; };

int main(int argc, char** argv)
{
    if (argc > 1 && !strcmp(argv[1], "teste")) return AutoTeste();
    const char* ip = argc > 1 ? argv[1] : "127.0.0.1";
    int port = argc > 2 ? atoi(argv[2]) : 7777;
    int secs = argc > 3 ? atoi(argv[3]) : 6;
    const char* modo = argc > 4 ? argv[4] : "";
    bool seguir = !strcmp(modo, "seguir");
    bool eco = !strcmp(modo, "eco");
    bool versao = !strcmp(modo, "versao");
    int atraso = argc > 5 ? atoi(argv[5]) : 0;
    int perda = argc > 6 ? atoi(argv[6]) : 0;
    bool temCentro = false;
    float cx = 0, cy = 0, cz = 0;
    std::mt19937 rng(42);
    std::uniform_int_distribution<int> pct(0, 99);

    if (enet_initialize() != 0) { printf("ERRO enet_initialize\n"); return 1; }
    ENetHost* h = enet_host_create(nullptr, 1, 2, 0, 0);
    ENetAddress a{};
    enet_address_set_host(&a, ip);
    a.port = (enet_uint16)port;
    ENetPeer* peer = enet_host_connect(h, &a, 2, 0);

    ENetEvent ev;
    if (enet_host_service(h, &ev, 3000) <= 0 || ev.type != ENET_EVENT_TYPE_CONNECT) {
        printf("FALHA: nao conectou em %s:%d (digitou 'host' no console do jogo?)\n", ip, port);
        return 2;
    }
    printf("OK: conectado em %s:%d\n", ip, port);
    if (eco) printf("Modo eco: devolvendo o seu estado com %d ms de atraso e %d%% de perda. Ctrl+C para sair.\n", atraso, perda);

    PktHello hello{};
    hello.type = PKT_HELLO; hello.magic = kMagic; hello.protocol = versao ? static_cast<uint16_t>(kProtocol + 100) : kProtocol;
    strcpy_s(hello.name, eco ? "eco" : "netprobe");
    strcpy_s(hello.exeHash, "0000000000000000");
    enet_peer_send(peer, 0, enet_packet_create(&hello, sizeof(hello), ENET_PACKET_FLAG_RELIABLE));

    int gotHello = 0, gotState = 0, withPos = 0, withPose = 0, ecoados = 0, perdidos = 0;
    uint32_t seq = 0;
    std::deque<Atrasado> fila;
    unsigned inicio = enet_time_get();
    for (int t = 0; secs <= 0 || t < secs * 20; t++) {
        if (!eco) {
            PktState st{};
            st.type = PKT_STATE; st.seq = ++seq; st.timeMs = enet_time_get(); st.flags = ST_POS;
            if (seguir && temCentro) {
                float an = t * 0.05f;   // uma volta a cada ~6 s
                st.x = cx + 3.0f * cosf(an); st.y = cy + 3.0f * sinf(an); st.z = cz;
            } else {
                st.x = 100.0f + t * 0.1f; st.y = 200.0f; st.z = 10.0f;
            }
            enet_peer_send(peer, 1, enet_packet_create(&st, sizeof(st), 0));
        }
        // Espera 50 ms atendendo a rede (em passos de 5 ms para o atraso do eco ficar preciso).
        for (int passo = 0; passo < 10; ++passo) {
            while (enet_host_service(h, &ev, 5) > 0) {
                if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
                    const uint8_t* d = ev.packet->data;
                    size_t len = ev.packet->dataLength;
                    if (d[0] == PKT_HELLO && len >= sizeof(PktHello)) {
                        PktHello r; memcpy(&r, d, sizeof(r)); r.name[31] = 0; r.exeHash[16] = 0;
                        printf("HELLO do jogo: nome='%s' protocolo=%u exe=%s\n", r.name, r.protocol, r.exeHash);
                        if (r.protocol != kProtocol) printf("AVISO: protocolo diferente (jogo %u, netprobe %u). Recompile os dois.\n", r.protocol, kProtocol);
                        gotHello++;
                    } else if (d[0] == PKT_STATE && len >= sizeof(PktState)) {
                        PktState r; memcpy(&r, d, sizeof(r));
                        if (r.flags & ST_POSE) withPose++;
                        if (gotState++ % 60 == 0)
                            printf("STATE seq=%u pos=(%.2f, %.2f, %.2f) ossos=%u bytes=%zu\n", r.seq, r.x, r.y, r.z,
                                   (r.flags & ST_POSE) ? r.nOssos : 0, len);
                        if (r.flags & ST_POS) { withPos++; if (!temCentro) { cx = r.x; cy = r.y; cz = r.z; temCentro = true; } }
                        if (eco) {
                            if (pct(rng) < perda) perdidos++;
                            else fila.push_back({enet_time_get() + (unsigned)atraso, std::vector<uint8_t>(d, d + len)});
                        }
                    }
                    enet_packet_destroy(ev.packet);
                } else if (ev.type == ENET_EVENT_TYPE_DISCONNECT) {
                    if (versao) {
                        bool recusou = (ev.data & 0xFFFF0000u) == 0x56440000u;
                        printf(recusou ? "RECUSADO pelo jogo (versao dele %u): OK\n" : "FALHA: desconectou sem o motivo de versao (%u)\n",
                               static_cast<unsigned>(ev.data & 0xFFFF));
                        enet_host_destroy(h); enet_deinitialize();
                        return recusou ? 0 : 3;
                    }
                    printf("O jogo desconectou.\n");
                    secs = 1; t = 1 << 30;
                    break;
                }
            }
            unsigned agora = enet_time_get();
            while (!fila.empty() && (int)(agora - fila.front().quando) >= 0) {
                auto& f = fila.front();
                enet_peer_send(peer, 1, enet_packet_create(f.dados.data(), f.dados.size(), 0));
                ecoados++;
                fila.pop_front();
            }
            enet_host_flush(h);
        }
        if (eco && (t % 100) == 99)
            printf("[%us] recebidos=%d com pose=%d devolvidos=%d perdidos=%d ping=%u ms\n",
                   (enet_time_get() - inicio) / 1000, gotState, withPose, ecoados, perdidos, peer->roundTripTime);
    }
    printf("RESUMO: hello=%d state=%d (com jogador=%d, com pose=%d) devolvidos=%d ping=%u ms\n",
           gotHello, gotState, withPos, withPose, ecoados, peer->roundTripTime);
    enet_peer_disconnect_now(peer, 0);
    enet_host_destroy(h);
    enet_deinitialize();
    if (versao) { printf("FALHA: o jogo aceitou uma versao diferente.\n"); return 4; }
    return (gotHello && gotState) ? 0 : 3;
}
