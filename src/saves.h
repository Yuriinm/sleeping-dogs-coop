// Saves do jogo (DE\data\HK GameSlot 1..4 e HK Autosave Slot): achar o mais recente, conferir e gravar
// o save baixado do host num slot VAZIO. Formato: notas de pesquisa do autor (fora do repositorio).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace saves {

constexpr int kSlots = 4;   // HK GameSlot 1..4 (GAMESLOT_1..4; o autosave e o indice 4)

bool TemSave();                     // algum arquivo de save com cabecalho valido (TC01, versao 6)
struct Info {
    int slot = 0;               // 1..4 = HK GameSlot N, 5 = HK Autosave Slot
    std::wstring caminho;
    std::string chaveHistoria;  // titulo do cabecalho (+0x10), ex. "$SGTITLE_..."
    uint64_t data = 0;          // FILETIME do cabecalho (+0x08)
};
std::vector<Info> Listar();         // saves com cabecalho valido, mais recente primeiro (so leitura)
std::wstring MaisRecente();         // caminho do save de FILETIME maior (o que o Continue carrega), ou ""
int SlotVazio();                    // 1o N de 1..4 sem arquivo "HK GameSlot N", ou 0
bool Ler(const std::wstring& path, std::vector<uint8_t>& out);
bool Valido(const std::vector<uint8_t>& b);   // cabecalho, +0x30 == tamanho e CRC do corpo decifrado
uint32_t Crc(const uint8_t* p, size_t n);     // CRC-32/MPEG-2 (poly 04C11DB7, init FFFFFFFF, sem xor final)
// Grava em "HK GameSlot N": recusa se o arquivo existir (a quebra saveporcima deixa); grava .tmp e renomeia.
bool Gravar(int slot, const std::vector<uint8_t>& b);
void Recarregar();
uint64_t UltimaGravacao();          // maior data de escrita (FILETIME) entre os arquivos de save; 0 = nenhum                  // o jogo rele os cabecalhos dos saves (thread do jogo, no proximo tick do menu)

} // namespace saves
