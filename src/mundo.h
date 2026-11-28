// Hora do dia e clima iguais nos dois jogos: o host manda uma vez por segundo, o convidado copia.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mundo {

void Atualizar();                 // thread do jogo, todo quadro

// Rede (thread de render, chamados pelo net.cpp).
void PegarSaida(std::vector<std::vector<uint8_t>>& out);   // host: o pacote mais novo
void Receber(const void* data, size_t len);                // convidado

// Console.
void Status();
void MudarHora(float horas);      // 0..24 (no convidado o host corrige de volta)
void MudarClima(float clima);     // 0..2

} // namespace mundo
