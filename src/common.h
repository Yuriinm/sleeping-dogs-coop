// sdcoop - Sleeping Dogs DE co-op mod
// Cabecalho comum: versao, log, estado global.
#pragma once

// ENet precisa vir antes do windows.h (winsock2).
#include <enet/enet.h>
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>
#include <mutex>

#define SDCOOP_VERSION "0.6.0"
#define SDCOOP_PHASE   "Veiculos coop"

// ---------------------------------------------------------------- log
void LogInit(const std::wstring& dir);
void Log(const char* fmt, ...);
// Linhas recentes do log, para o console dentro do jogo.
std::vector<std::string> LogSnapshot();
void LogClearScreen();
// Para os testes: numero da ultima linha e o texto escrito depois de um numero (sem a hora).
uint64_t    LogSeq();
std::string LogDesde(uint64_t seq);
// Chamado a cada linha (qualquer thread, fora do lock do log). A ponte usa para os eventos.
typedef void (*LogHook)(const char* linha);
void LogSetHook(LogHook hook);

// ---------------------------------------------------------------- config
struct Config {
    int  toggleKey   = VK_F8;   // abre/fecha o console
    bool noPause     = true;    // nao pausar quando a janela perde o foco
    bool menuNoPause = true;    // menu (Esc), mapa, upgrades e social nao congelam o mundo
    int  port        = 7777;    // porta UDP padrao
    int  portaAnuncio = 7778;   // porta UDP do anuncio das partidas (lista ENTRAR NA PARTIDA)
    bool autoHost    = false;   // ja abre como host quando o jogo inicia
    bool variasCopias = true;   // deixa abrir duas copias do jogo no mesmo PC (teste do coop)
    bool avisoCrash  = true;    // mostra uma janela com o que aconteceu quando o jogo cai
    bool marcadorAmigo = true;  // nome do amigo flutuando em cima dele
    char playerName[32] = "Jogador";
    char lastIp[64]  = "";
    char personagem[32] = "WEI SHEN";   // CHARACTER na tela CO-OP MODE (convidado; sem efeito no jogo por enquanto)
    // Testes automaticos: ponte de controle (TCP so em 127.0.0.1). Desligada por padrao; o lancador
    // dos testes liga nas copias de teste. Nunca ligar numa instalacao de jogar.
    bool ponte       = false;
    int  pontePorta  = 0;       // 0 = 27990 + numero da copia
};
extern Config g_cfg;
void ConfigLoad(const std::wstring& path);
void ConfigSave();

// ---------------------------------------------------------------- caminhos
extern std::wstring g_modDir;   // pasta onde a dinput8.dll esta (pasta do jogo)
extern HMODULE      g_self;
extern int          g_copia;    // 1 = primeira copia do jogo neste PC, 2 = segunda (teste com duas copias)
