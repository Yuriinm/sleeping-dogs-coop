// Fase 1: o fantoche do amigo. Um NPC com a cara do Wei Shen ("object-physical-character-npcPlayer"),
// sem IA (controle por script, como as missoes fazem), movido pela posicao recebida pela rede.
#pragma once
#include <cstddef>
#include <cstdint>

namespace fantoche {

// Instala o hook do update do jogo (so no build conhecido). Chamar depois do MH_Initialize.
bool Install();

// Pedidos do console (qualquer thread). O trabalho acontece no update do jogo.
void Criar();
void Apagar();
// Apaga e cria de novo (o jogo deixou de aceitar o fantoche, p.ex. depois de "missao falhou").
void Refazer();
// Copia de novo as roupas do jogador local (use depois de trocar de roupa).
void Vestir();
// Escreve no log os modelos de roupa do jogador e do fantoche.
void Diag();
// Teste sem segundo PC: o fantoche copia o jogador local, 1,5 m ao lado.
void Espelhar(bool ligar);

const char* Status();
// Testes: teleporta o jogador local (deslocamento em metros), no proximo quadro do jogo.
void MoverJogador(float dx, float dy, float dz);

// Rede (chamadas pelo net.cpp no thread de render).
// Monta o estado do jogador local (PktState + ossos) em buf; devolve o tamanho (0 = nada a mandar).
size_t MontarEstado(void* buf, size_t cap);
// Recebe o estado do amigo; o fantoche anda e anima por ele, com interpolacao.
void ReceberEstado(const void* data, size_t len);
// HELLO recebido. Nome "eco" (netprobe eco) = teste solo: o fantoche fica 1,5 m ao lado.
void AmigoConectou(const char* nome);


// Ferramentas do motor usadas tambem pelo npc.cpp (chamar no thread do jogo, salvo indicado).
namespace util {
// GetTickCount64 do ultimo QueueDestroy (fantoche ou boneco). O jogo destroi depois, num quadro seguinte:
// voltar ao menu antes disso derruba o jogo (ver docs/MODLOG.md "Queda ao voltar ao menu").
uint64_t  UltimaDestruicao();
uint32_t  Hash32(const char* s);
bool      LerMatriz(uintptr_t obj, float m[16]);
bool      Teleportar(uintptr_t obj, const float m[16]);
uintptr_t CreatureDe(uintptr_t obj);
uint32_t  Uid(uintptr_t obj);
bool      NomeE(uintptr_t obj, uint32_t nomeSym);
void*     PropSet(uint32_t sym);                 // nullptr se o jogo nao conhece
void      PreCarregar(void* propSet);
bool      Carregado(void* propSet);
void      Soltar(void* propSet);
// Cria o objeto e tira a IA (controle por script). Devolve o SimObject* ou 0.
uintptr_t Criar(uint32_t* nomeSym, void* propSet, const float m[16]);
void      Destruir(uintptr_t obj);
// Pose em espaco de modelo (48 bytes por osso). Ler: devolve o numero de ossos (0 = nada).
int       LerPose(uintptr_t creature, float* out, int max);
// Escreve posicao e rotacao de cada osso (a escala fica a do boneco). So dentro do hook da pose.
bool      EscreverPose(uintptr_t creature, const float* src, int n);
uintptr_t ObjFantoche();                         // SimObject* do fantoche do amigo (0 = nenhum)
} // namespace util

} // namespace fantoche
