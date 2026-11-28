// Acesso a dados do jogo (sdhdship.exe, Definitive Edition).
#pragma once
#include "common.h"

struct Vec3 { float x, y, z; };

namespace game {

// Chama uma vez no inicio: acha a base do exe e calcula o SHA-256.
void Init();

// true se o exe e o build que analisamos (enderecos fixos valem).
bool IsKnownBuild();
const char* BuildHash();     // SHA-256 em hex
uintptr_t Base();

// Jogador local (SimObjectCharacter*). nullptr no menu ou carregando.
void* LocalPlayer();
// Posicao do jogador local. false se nao houver jogador.
bool  LocalPlayerPos(Vec3& out);

// Dinheiro do jogador (GameStatTracker, stat Money). false no menu ou sem o build conhecido.
bool LerDinheiro(int32_t& out);
bool GravarDinheiro(int32_t v);   // so para os testes (console "teste dinheiro <n>")

// Flag "janela ativa" do sistema de input do jogo (byte_14235FB80).
// So escreve se o build for conhecido.
void SetInputWindowActive(bool active);

} // namespace game
