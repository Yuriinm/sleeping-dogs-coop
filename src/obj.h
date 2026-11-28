// Fase 3 (comeco): objetos do mundo iguais nos dois jogos. Primeiro as portas: quando uma porta abre
// ou fecha num jogo, a mesma porta (achada pelo nome do SimObject) toca a mesma animacao no outro.
// Tambem registra no log as animacoes tocadas em outros objetos (geladeira etc.) para a proxima etapa.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace obj {

bool Install();                   // hooks (chamar depois do MH_Initialize)
void Atualizar();                 // thread do jogo, todo quadro: aplica o que chegou da rede

// Rede (thread de render, chamados pelo net.cpp). Vale nos dois sentidos (host e convidado).
void PegarSaida(std::vector<std::vector<uint8_t>>& out);
void Receber(const void* data, size_t len);

// Console.
void Status();
void TestarPorta(int qual);       // 0 abre pela esquerda, 1 pela direita, 2 fecha (porta mais perto)
void ListarPortas();              // todas as portas carregadas -> log e sdcoop_portas_N.csv
void TestarTodas(bool ligar);     // abre uma por uma (e manda para o amigo); false para
void Diag(bool ligar);            // log de toda animacao tocada em objeto que nao e personagem
// Testes: abre (qual 0 esq, 1 dir, -1 o lado que a porta tiver) ou fecha (2) a porta com esse nome,
// aqui e no amigo, como se o jogador tivesse usado.
void MexerPorta(uint32_t nome, int qual);

} // namespace obj
