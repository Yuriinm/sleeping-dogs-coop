// Rede (ENet sobre UDP). Feito para IP direto, por exemplo pelo Radmin VPN.
#pragma once
#include "common.h"
#include "game.h"

namespace net {

enum class Mode { Off, Host, Client };

struct RemoteInfo {
    bool     connected = false;
    bool     recusado  = false; // a versao do mod do amigo nao bate (a conexao vai cair)
    char     name[32]  = "";
    bool     hasPos    = false;
    Vec3     pos{};
    uint32_t pingMs    = 0;
    DWORD    lastRecv  = 0; // GetTickCount do ultimo pacote
};

bool Init();
void Shutdown();

bool Host(int port);
bool Connect(const char* ip, int port);
void Disconnect();

// Chamar uma vez por frame (no thread de render).
void Tick();

Mode GetMode();
const RemoteInfo& Remote();
const char* StatusText();
uint32_t QuedasRemotas();   // quantas vezes a conexao caiu pelo outro lado (o Disconnect daqui nao conta)

} // namespace net
