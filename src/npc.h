// Fase 2: NPCs iguais nos dois jogos. O host manda os pedestres comuns perto dos dois jogadores;
// o convidado desliga os pedestres dele e mostra bonecos (sem IA) que andam e animam pelos dados do host.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace npc {

// Thread do jogo (chamados pelo fantoche.cpp).
void Atualizar();                 // todo quadro, no update do jogo
void NaPose(uintptr_t creature);  // hook da pose: escreve a pose de um boneco de NPC

// Rede (thread de render, chamados pelo net.cpp).
void PegarSaida(std::vector<std::vector<uint8_t>>& out);  // host: pacotes prontos para mandar
void Receber(const void* data, size_t len);               // convidado: um PktNpc
void ReceberRoupa(const void* data, size_t len);          // convidado: um PktNpcRoupa

// Console.
void Status();
void Pedestres(bool ligar);       // teste: liga/desliga os pedestres deste jogo
void FotoSync(bool ligar);        // grava sdcoop_sync_N.csv a cada 500 ms (padrao: ligada)
void Regiao(bool ligar);
void RegiaoDist(float separa, float junta);   // testes; 0 0 = padrao
void Refazer();                   // convidado: apaga os bonecos (sao criados de novo pelos pacotes)          // 0 = sempre juntos (comportamento antigo: o host manda tudo)
bool Separados();                 // os jogadores estao longe (cada jogo simula os NPCs em volta do proprio jogador)

// O jogo anima cada personagem a cada N quadros conforme a distancia ate a camera (LOD). Liga mForceHighLOD.
void AnimacaoCheia(uintptr_t obj);

// Combate (thread do jogo).
uint32_t  UidDoBoneco(uintptr_t obj);              // convidado: uid do NPC do host desse boneco (0 = nao e boneco)
uintptr_t BonecoDoUid(uint32_t uid);               // convidado: o boneco desse NPC do host (0 = nenhum)
uintptr_t BonecoMaisPerto(float maxM);             // convidado: o boneco vivo mais perto do jogador
uintptr_t NpcDoHost(uint32_t uid);                 // host: o pedestre com esse uid (0 = nao carregado)
uintptr_t NpcMaisPerto(const float p[3], float maxM); // host: o pedestre ativo mais perto desse ponto

} // namespace npc
