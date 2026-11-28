// Sala coop no menu principal: START GAME do host leva os dois ao jogo, e o convidado sem save baixa o do host.
// Ver docs/MODLOG.md "Menu COOP: sala e START GAME" e "Save do host".
// A sala em si (quem esta, ping, momento da historia) vem da rede (net::Remote) e do anuncio.
#pragma once
#include <cstdint>
#include <cstddef>
#include <vector>
#include <string>

namespace sala {

// Host: manda SALA_COMECAR ao convidado e carrega o jogo. Recusa enquanto o convidado baixa o save.
void Comecar();
// PKT_SALA / PKT_SAVE chegou (thread de render, dentro do net::Tick).
void Receber(const uint8_t* data, size_t len);
// Pacotes a mandar (confiaveis, canal 0); o net::Tick tira daqui.
void PegarSaida(std::vector<std::vector<uint8_t>>& out);
// Thread de render, antes do net::Tick: pede o save, manda os pedacos (taxa limitada), percebe o host saindo.
void Tick();

// READY e save escolhido (tela CO-OP MODE)
void DefinirPronto(bool pronto);    // convidado: READY / NOT READY (manda SALA_PRONTO)
bool ProntoLocal();                 // convidado: este jogo esta READY
bool ProntoRemoto();                // host: o convidado esta READY
bool TodosProntos();                // host: sem convidado, ou convidado READY (START GAME liberado)
void Escolher(int slot);            // host: 1..4 GameSlot, 5 autosave, 0 NEW CAMPAIGN; zera o READY e manda SALA_ESCOLHA
int  Escolhido();                   // host: a escolha (padrao: o save mais recente; 0 sem save); convidado: a do host; -1 fora de sala
std::string HistoriaEscolhida();    // chave do titulo do save escolhido, ou "NEW CAMPAIGN"

float Progresso();          // download do save na sala: 0..1, ou -1 sem download (host ve o do amigo)
bool  Baixando();           // alguem da sala esta baixando o save (START GAME cinza)
int   Falhas();             // convidado: downloads recusados (CRC errado) nesta sessao
int   SlotGravado();        // convidado: slot onde o ultimo save baixado foi gravado (0 = nenhum)
void  DefinirTaxa(int kbps);        // host: KB/s do envio (padrao 32; teste usa menos)
void  CorromperProximo(bool sim);   // host, teste: o proximo envio sai com 1 byte trocado

} // namespace sala
