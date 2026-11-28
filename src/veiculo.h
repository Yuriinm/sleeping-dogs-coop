// Veiculos coop (Fase 4): taxi, moto da garagem e qualquer carro que um jogador usa.
//
// Os dois jogos tem o veiculo de verdade (fisica Havok completa, colisao real). Quem dirige e o "dono":
// manda posicao, rotacao, velocidades e o input (direcao, acelerador). O outro jogo guia o seu veiculo
// para esse estado mexendo na velocidade do corpo rigido (correcao suave; teleporte so se a diferenca
// for grande) e usa o input recebido para as rodas e o motor. Assim colisao, subir em cima e
// atropelamento passam pela fisica do proprio jogo. Ver docs/MODLOG.md ("Veiculos").
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace veiculo {

bool Install();                   // hook da atualizacao dos veiculos (depois do MH_Initialize)
void Atualizar();                 // thread do jogo, todo quadro (chamado pelo fantoche.cpp)

// Rede (thread de render, chamados pelo net.cpp).
void PegarSaida(std::vector<std::vector<uint8_t>>& estados, std::vector<std::vector<uint8_t>>& eventos);
void Receber(const void* data, size_t len);        // PKT_VEIC
void ReceberEvento(const void* data, size_t len);  // PKT_VEIC_EVT
void Desconectou();

// O fantoche do amigo esta sentado num veiculo (o fantoche.cpp nao teleporta ele).
bool FantocheSentado();

// Tecla F: entra de carona no veiculo do amigo se ele estiver perto (devolve true se usou a tecla).
bool TeclaCarona();

// Testes: o veiculo vivo mais perto de pos (0 se nenhum a menos de raio metros). Thread do jogo.
uintptr_t MaisPerto(const float* pos, float raio);

// Console: "veic ...".
void Comando(const char* linha);

// Testes (ponte): fotografia do estado, montada no thread do jogo.
struct InfoVeic {
    uint32_t id, arq, epoca;
    bool souDono, replica, amigoMotorista, amigoPassageiro, fantocheDentro, euDentro;
    float pos[3], vel[3], erro, erroAng;
    float alvo[3];
    float lado[3], frente[3];     // eixos do veiculo (linha 0 e 1 da matriz)
    int   tipo;                   // 1 moto, 6 scooter, outros carro
};
struct Foto {
    bool noVeiculo;               // jogador local dentro de um veiculo
    int  papel;                   // 4 motorista, 5 passageiro
    uint32_t idLocal, arqLocal;
    float posLocal[3], velLocal[3];
    bool caronaDisp;              // veiculo do amigo perto: a tecla F entra de carona
    bool caido;                   // jogador local em ragdoll / derrubado
    float ragPeso; int ragEstado; bool ragTem;   // diagnostico: RagdollComponent (+0x80 peso, +136 estado), existe?
    int  vidaLocal;
    int  motosFeitas, motosBoas;  // "veic motos": criadas e quantas sao moto/scooter (tipo 1/6)
    bool motosCriando;
    uint32_t enviados, recebidos, criados, teleportes, trocasDono, atropelamentos;
    std::vector<InfoVeic> lista;
};
Foto LerParaTeste();

} // namespace veiculo
