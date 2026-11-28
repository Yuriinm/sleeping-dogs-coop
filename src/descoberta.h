// Descoberta de partidas na rede (Radmin ou LAN) por broadcast UDP. Ver docs/MODLOG.md "Menu COOP: descoberta".
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace descoberta {

struct Partida {
    std::string nome, ip;
    std::string historia;     // chave do momento da historia do host ("$SGTITLE_...")
    int porta = 0;
    uint8_t estado = 0;       // 1 sala, 2 em andamento
    uint8_t jogadores = 0;
    unsigned long visto = 0;  // GetTickCount do ultimo anuncio
    bool versaoOk = true;     // mesma versao do protocolo (senao nao da para entrar)
};

// Host: manda o anuncio a cada 1 s (255.255.255.255 e o broadcast de cada interface) na porta_anuncio.
void Anunciar(bool ligar, uint8_t estado /*1 sala, 2 andamento*/, uint8_t jogadores);
bool Anunciando();
void DefinirHistoria(const char* chave);   // vai no anuncio (titulo do save mais recente do host)
// Convidado: escuta a porta_anuncio. Desligar limpa a lista.
void Procurar(bool ligar);
// Partidas vistas nos ultimos 3 s, uma por nome + porta (prefere o IP 26.* do Radmin), em ordem de nome.
std::vector<Partida> Lista();
// IPv4 deste PC para passar ao amigo (INVITE FRIENDS): o 26.* do Radmin se tiver, senao o 1o da LAN; "" sem rede.
std::string IpLocal();

} // namespace descoberta
