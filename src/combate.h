// Fase 2/3: combate nos dois lados. O host decide.
// - Convidado bate num boneco de NPC: o golpe nao vale no boneco; vai para o host, que aplica no NPC de verdade
//   (com o fantoche do convidado como atacante). A reacao volta pelo sync de NPCs.
// - NPC do host bate no fantoche: o golpe nao vale no fantoche; vai para o convidado, que aplica no proprio jogador.
// Ponto de captura e de aplicacao: HitReactionComponent::HandleHitReaction (0x534680), por onde passam golpes,
// explosoes e atropelamentos.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace combate {

bool Install();                   // hook (depois do MH_Initialize)
void Atualizar();                 // thread do jogo, todo quadro: aplica o que chegou e publica para os testes

// Rede (thread de render, chamados pelo net.cpp).
void PegarSaida(std::vector<std::vector<uint8_t>>& out);
void Receber(const void* data, size_t len);

// Console.
void Status();
// Testes (sem ninguem jogando): passam pelo mesmo HandleHitReaction que o jogo usa.
void TesteGolpe(int dano);        // convidado: o jogador "bate" no boneco mais perto
void TesteReacao(int quem);       // host: 1 = o jogador do host, 2 = o fantoche bate (+ estimulos) num NPC perto
void TesteBatida(int dano);       // host: o veiculo mais perto do fantoche "bate" nele (nao pode ir ao convidado)
void TesteApanhar(int dano);      // host: o NPC mais perto do fantoche "bate" no fantoche

} // namespace combate
