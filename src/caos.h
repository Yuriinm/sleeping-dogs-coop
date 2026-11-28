#pragma once
// "Rede ruim" dentro do mod: atraso, variacao, perda, perda em rajada, troca de ordem, duplicados e limite de banda
// nos pacotes do ENet deste PC (envio e recebimento). Modelo e perfis do coop-anything (tools/chaos/cpp/impair.h).
// Liga e desliga no F8 (secao "Rede ruim") ou com o comando "caos". Ligue em UM PC so: nos dois, o efeito dobra.
#include <cstdint>
#include <string>
#include <vector>

namespace caos {

struct Contadores {
    uint32_t envVistos = 0, envPerdidos = 0, envDuplicados = 0;
    uint32_t recVistos = 0, recPerdidos = 0, recDuplicados = 0;
    uint32_t naFila = 0;
};

const std::vector<std::string>& Perfis();   // lan, good_wifi, bad_wifi, mobile_tether, transatlantic, hell
bool Ligar(const char* perfil);             // false = perfil desconhecido
void Desligar();                            // o que estava na fila e entregue na hora, em ordem
void Queda(float segundos);                 // nada passa nos dois sentidos por esse tempo (liga "lan" se estava desligado)
bool Ativo();
bool EmQueda();
std::string Perfil();
std::string Descricao(const std::string& perfil);   // "35 ms +/- 25, perda 2%..." para o menu
Contadores Ler();
void Comando(int n, const char* a1, const char* a2); // console: caos [perfil|0|queda <s>]

} // namespace caos
