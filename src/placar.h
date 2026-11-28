// Placar do TAB: nome, dinheiro, ping e status dos 2 jogadores, num quadro pequeno no alto da tela.
// Ver docs/superpowers/specs/2026-11-27-tab-placar-design.md.
// Threads: tudo na de render (net::Tick, ponte, overlay), com mutex por garantia.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct ImDrawList;
struct ID3D11Device;

namespace placar {

enum Status { Conectado, Lento, Caiu, Sozinho };
const char* TextoStatus(Status s);   // CONNECTED / LAGGING / DISCONNECTED / SOLO (fora de sessao)

struct Linha {
    int         pos = 0;          // 1 = host, 2 = convidado
    std::string nome;
    bool        local = false;    // a linha deste jogo
    bool        temDinheiro = false;
    int32_t     dinheiro = 0;
    uint16_t    ping = 0;         // RTT medido pelo dono da linha
    Status      status = Caiu;
};
// 2 linhas em sessao (host primeiro); fora de sessao, so este jogador (SOLO, sem ping).
std::vector<Linha> Linhas();

// Rede (net::Tick): PKT_INFO recebido; e o PKT_INFO deste jogo, 1 por segundo.
void Receber(const uint8_t* data, size_t len);
void PegarSaida(std::vector<std::vector<uint8_t>>& out);
void Desconectou();   // a conexao caiu ou fechou: esquece o amigo

// Quadro (TAB segurado). Abrir/Fechar de qualquer thread; o resto na de render.
void Abrir();
void Fechar();
bool Aberto();
void IniciarGrafico(ID3D11Device* dev);
// Thread de render: carrega um .dds DXT5 (ID3D11ShaderResourceView*), ou nullptr. w/h opcionais.
void* CarregarDdsDxt5(const std::wstring& caminho, float* w = nullptr, float* h = nullptr);
void* Avatar(bool eu);   // thread de render: ICON_SOCIALHUB_AVATARPLAYER (eu) / AVATARFRIEND (ID3D11ShaderResourceView*), ou nullptr
void Desenhar(ImDrawList* dl, float w, float h);
void ContarTecla();   // overlay: tecla que foi para o jogo com o quadro aberto (teste)
void ContarMapaM();   // overlay: M apertado em sessao, mandado ao jogo como TAB (abre o mapa)

// Dinheiro do jogador sempre na tela, logo abaixo do minimapa (icone do jogo + "HK $1,606").
// Some no menu principal e com menu aberto. Na thread de render.
void DesenharDinheiro(ImDrawList* dl, float w, float h);

struct Foto {
    bool aberto = false;
    uint64_t quadros = 0;                 // quadros desenhados (sobe so com o quadro aberto)
    int texturas = 0;                     // de 7
    std::string titulo;
    std::vector<std::string> linhasNaTela; // "NOME | $1,234 | 38 ms | CONNECTED", como desenhadas
    float retangulo[4] = {};              // moldura em fracao da tela: x0 y0 x1 y1
    uint64_t teclasPassadas = 0;
    std::vector<float> tamanhosLetra;     // tamanho de cada texto do quadro (unidades de 720): tem que ser um so
    int fotos = 0;                        // espacos de foto (1 por jogador; retrato do personagem no futuro)
    uint64_t mParaMapa = 0;               // vezes que o M foi mandado ao jogo como TAB
    float animInicio = -1;                // progresso da animacao de abrir no 1o quadro (perto de 0)
    float anim = 0;                       // progresso da ultima linha (1 = animacao terminou)
    bool dinVisivel = false;              // dinheiro abaixo do minimapa desenhado no ultimo quadro
    std::string dinTexto;                 // como ficou escrito ("HK $1,606")
    float dinRet[4] = {};                 // onde, em fracao da tela: x0 y0 x1 y1
};
Foto Ler();

} // namespace placar
