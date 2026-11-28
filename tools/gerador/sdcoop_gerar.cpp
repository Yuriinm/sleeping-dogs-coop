// sdcoop_gerar: gera, a partir do jogo instalado de quem roda, os arquivos que o mod usa e nao pode distribuir:
//   <saida>\sdcoop_ui\*.dds      texturas do placar (TAB) e a fenix da pausa, tiradas do UI.big
//   <saida>\sdcoop_fontes\*.ttf  fontes do FontsEnglish (GFx dentro do UI.big)
// Porte em C++ de tools/graficos_do_jogo.py e tools/fontes_do_jogo.py, com saida byte a byte igual
// (conferido por testes/instalador_testes.py). Roda no instalador; so le os arquivos do jogo.
//
// Uso: sdcoop_gerar.exe <pasta do jogo (com UI.bix/UI.big)> <pasta de saida>
// Codigos de saida: 0 ok, 2 uso, 3 pasta sem UI.bix/UI.big ou nao e a DE, 4 textura, 5 fonte, 6 escrita, 9 outro.
// Mutantes do teste (variavel SDCOOP_GERAR_QUEBRA): "tinta" troca o alfa dos blocos, "fonte" nao acerta o
// sentido dos contornos. O teste tem que perceber os dois.
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using Bytes = std::vector<uint8_t>;

struct Erro : std::runtime_error {
    int codigo;
    Erro(int c, const std::string& m) : std::runtime_error(m), codigo(c) {}
};

static std::string g_quebra;
static FILE* g_log = nullptr;

static void Log(const char* fmt, ...)
{
    va_list a;
    va_start(a, fmt);
    vprintf(fmt, a);
    va_end(a);
    printf("\n");
    if (g_log) {
        va_start(a, fmt);
        vfprintf(g_log, fmt, a);
        va_end(a);
        fputs("\n", g_log);
        fflush(g_log);
    }
}

template <class T> static T Le(const Bytes& d, size_t p, int codigo = 4)
{
    if (p > d.size() || d.size() - p < sizeof(T)) throw Erro(codigo, "leitura fora dos dados");
    T v;
    memcpy(&v, d.data() + p, sizeof(T));
    return v;
}

// ------------------------------------------------------------------ escrita
struct Saida {
    Bytes b;
    void u8(uint8_t v) { b.push_back(v); }
    void be16(int64_t v) { b.push_back(uint8_t(v >> 8)); b.push_back(uint8_t(v)); }
    void be32(int64_t v) { for (int s = 24; s >= 0; s -= 8) b.push_back(uint8_t(v >> s)); }
    void be64(int64_t v) { for (int s = 56; s >= 0; s -= 8) b.push_back(uint8_t(uint64_t(v) >> s)); }
    void le32(uint32_t v) { for (int s = 0; s < 32; s += 8) b.push_back(uint8_t(v >> s)); }
    void raw(const void* p, size_t n) { b.insert(b.end(), (const uint8_t*)p, (const uint8_t*)p + n); }
    void zeros(size_t n) { b.insert(b.end(), n, 0); }
    void pad4() { while (b.size() % 4) b.push_back(0); }
};

static Bytes LerArquivo(const std::wstring& c, int codigo)
{
    FILE* f = _wfopen(c.c_str(), L"rb");
    if (!f) throw Erro(codigo, "nao consegui abrir um arquivo do jogo");
    _fseeki64(f, 0, SEEK_END);
    int64_t n = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    Bytes d(size_t(n > 0 ? n : 0));
    size_t r = d.empty() ? 0 : fread(d.data(), 1, d.size(), f);
    fclose(f);
    d.resize(r);
    return d;
}

static void Escrever(const std::wstring& c, const Bytes& d)
{
    FILE* f = _wfopen(c.c_str(), L"wb");
    if (!f) throw Erro(6, "nao consegui criar um arquivo na pasta do jogo (permissao?)");
    size_t w = d.empty() ? 0 : fwrite(d.data(), 1, d.size(), f);
    bool ok = fclose(f) == 0 && w == d.size();
    if (!ok) throw Erro(6, "falha ao gravar um arquivo (disco cheio?)");
}

static void CriarPasta(const std::wstring& c)
{
    if (!CreateDirectoryW(c.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        throw Erro(6, "nao consegui criar uma pasta na pasta do jogo (permissao?)");
}

static std::wstring Largo(const std::string& s)
{
    std::wstring w;
    for (unsigned char ch : s) w += wchar_t(ch); // latin1
    return w;
}

// ------------------------------------------------------------------ UI.bix / UI.big
static uint32_t g_crc[256];

static void IniciarCrc()
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i << 24;
        for (int k = 0; k < 8; k++) c = (c & 0x80000000u) ? ((c << 1) ^ 0x04C11DB7u) : (c << 1);
        g_crc[i] = c;
    }
}

static uint32_t Uid(const std::string& caminho) // CRC-32/MPEG-2 do caminho em maiusculas
{
    uint32_t h = 0xFFFFFFFFu;
    for (unsigned char ch : caminho) {
        if (ch >= 'a' && ch <= 'z') ch = ch - 'a' + 'A';
        h = (h << 8) ^ g_crc[((h >> 24) ^ ch) & 0xFF];
    }
    return h;
}

struct Entrada { uint32_t uid, odiv4, load, csz, extra, usz; };
using Indice = std::unordered_map<uint32_t, Entrada>;

static Indice LerIndice(const Bytes& d)
{
    size_t base = 0x10 + size_t(Le<uint32_t>(d, 12, 3));
    for (int i = 0; i < 8; i++)
        if (Le<uint8_t>(d, base + 0x58 + i, 3) != 0xFF) throw Erro(3, "UI.bix nao e da Definitive Edition (PC64)");
    uint32_t n = Le<uint32_t>(d, base + 0x60, 3);
    size_t eoff = size_t(int64_t(base + 0x68) + Le<int64_t>(d, base + 0x68, 3));
    Indice idx;
    for (uint32_t i = 0; i < n; i++) {
        Entrada e{};
        e.uid = Le<uint32_t>(d, eoff + i * 24 + 0, 3);
        e.odiv4 = Le<uint32_t>(d, eoff + i * 24 + 4, 3);
        e.load = Le<uint32_t>(d, eoff + i * 24 + 8, 3);
        e.csz = Le<uint32_t>(d, eoff + i * 24 + 12, 3);
        e.extra = Le<uint32_t>(d, eoff + i * 24 + 16, 3);
        e.usz = Le<uint32_t>(d, eoff + i * 24 + 20, 3);
        idx[e.uid] = e;
    }
    return idx;
}

static Bytes Lz(const Bytes& buf)
{
    if (Le<uint32_t>(buf, 0) != 0x51434D50u) throw Erro(4, "bloco sem PMCQ");
    size_t i = Le<uint32_t>(buf, 8);
    int64_t csize = Le<int64_t>(buf, 16), usize = Le<int64_t>(buf, 24);
    Bytes out;
    out.reserve(size_t(usize > 0 ? usize : 0));
    uint32_t cacheOff[32] = {}, cacheLn[32] = {};
    int cur = 0;
    while (int64_t(i) < csize && int64_t(out.size()) < usize) {
        uint8_t bits = Le<uint8_t>(buf, i);
        i++;
        if (bits < 32) {
            size_t n = size_t(bits) + 1;
            if (i < buf.size()) out.insert(out.end(), buf.begin() + i, buf.begin() + std::min(i + n, buf.size()));
            i += n;
            continue;
        }
        uint32_t idx = bits & 31, et = bits >> 5, off, ln;
        if (et == 1) {
            off = cacheOff[idx];
            ln = cacheLn[idx];
        } else {
            off = Le<uint8_t>(buf, i) | (idx << 8);
            i++;
            if (et == 7) {
                ln = uint32_t(Le<uint8_t>(buf, i)) + 1;
                i++;
            } else {
                ln = et + 1;
            }
            cacheOff[cur] = off;
            cacheLn[cur] = ln;
            cur = (cur + 1) & 31;
        }
        if (off == 0 || off > out.size()) throw Erro(4, "LZ invalido");
        size_t ini = out.size() - off;
        for (uint32_t k = 0; k < ln; k++) out.push_back(out[ini + k]);
    }
    return out;
}

static Bytes LerEntrada(FILE* big, const Entrada& e)
{
    _fseeki64(big, int64_t(e.odiv4) * 4, SEEK_SET);
    if (e.csz == 0 || e.csz == e.usz) {
        Bytes b(e.usz);
        b.resize(b.empty() ? 0 : fread(b.data(), 1, b.size(), big));
        return b;
    }
    size_t pula = e.load & 0xFFF;
    Bytes b(pula + e.csz);
    b.resize(fread(b.data(), 1, b.size(), big));
    if (b.size() < pula) b.clear();
    else b.erase(b.begin(), b.begin() + pula);
    return Lz(b);
}

// ------------------------------------------------------------------ texturas
static const uint32_t kChunkTextura = 0xCDBFA090u;
static const int kFmtDxt1 = 1, kFmtDxt5 = 3;

struct Tex { std::string nome; int fmt, w, h; uint32_t nbytes; uint64_t pos; };

static std::vector<Tex> Texturas(const Bytes& perm)
{
    std::vector<Tex> v;
    size_t p = 0;
    while (p + 16 <= perm.size()) {
        uint32_t cuid = Le<uint32_t>(perm, p), tam = Le<uint32_t>(perm, p + 4), doff = Le<uint32_t>(perm, p + 12);
        if (tam == 0 && cuid == 0) break;
        if (cuid == kChunkTextura) {
            size_t r = p + 16 + doff;
            Tex t;
            for (size_t k = r + 0x34; k < r + 0x58 && k < perm.size() && perm[k]; k++) t.nome += char(perm[k]);
            t.fmt = Le<uint8_t>(perm, r + 0x5C);
            t.w = Le<uint16_t>(perm, r + 0x64);
            t.h = Le<uint16_t>(perm, r + 0x66);
            t.nbytes = Le<uint32_t>(perm, r + 0x78);
            t.pos = Le<uint64_t>(perm, r + 0x80);
            v.push_back(t);
        }
        p += 16 + size_t(tam);
    }
    return v;
}

static Bytes DdsDxt5(int w, int h, const uint8_t* dados, size_t n)
{
    Saida o;
    o.raw("DDS ", 4);
    uint32_t cab[7] = {124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000, uint32_t(h), uint32_t(w), uint32_t(n), 1, 1};
    for (uint32_t v : cab) o.le32(v);
    o.zeros(44);
    o.le32(32);
    o.le32(0x4);
    o.raw("DXT5", 4);
    o.zeros(20);
    o.le32(0x1000);
    o.zeros(16);
    o.raw(dados, n);
    return o.b;
}

static float Lum(uint16_t cc)
{
    float c = float(cc);
    float r = std::fmod(std::floor(c / 2048.f), 32.f) * 255.f / 31.f;
    float g = std::fmod(std::floor(c / 32.f), 64.f) * 255.f / 63.f;
    float b = std::fmod(c, 32.f) * 255.f / 31.f;
    return 0.299f * r + 0.587f * g + 0.114f * b;
}

// DXT1 (tinta escura no claro) -> blocos DXT5 brancos com alfa = 255 - brilho (mesma conta em float32 do numpy).
static Bytes TintaDxt5(int w, int h, const uint8_t* d)
{
    size_t nb = size_t(std::max(1, (w + 3) / 4)) * size_t(std::max(1, (h + 3) / 4));
    Bytes out(nb * 16, 0);
    for (size_t k = 0; k < nb; k++) {
        const uint8_t* s = d + k * 8;
        uint16_t c0 = uint16_t(s[0] | (s[1] << 8)), c1 = uint16_t(s[2] | (s[3] << 8));
        uint32_t ix = uint32_t(s[4]) | (uint32_t(s[5]) << 8) | (uint32_t(s[6]) << 16) | (uint32_t(s[7]) << 24);
        float l0 = Lum(c0), l1 = Lum(c1);
        bool quatro = c0 > c1;
        float pal[4] = {l0, l1, quatro ? (2.f * l0 + l1) / 3.f : (l0 + l1) / 2.f, quatro ? (l0 + 2.f * l1) / 3.f : 255.f};
        float a[16];
        for (int p = 0; p < 16; p++) a[p] = 255.f - pal[(ix >> (2 * p)) & 3];
        float a0 = a[0], a1 = a[0];
        for (int p = 1; p < 16; p++) { a0 = std::max(a0, a[p]); a1 = std::min(a1, a[p]); }
        float faixa = std::max(a0 - a1, 1e-6f);
        uint64_t bits = 0;
        for (int p = 0; p < 16; p++) {
            uint64_t q = (a0 == a1) ? 0 : uint64_t(std::nearbyint((a0 - a[p]) / faixa * 7.f));
            uint64_t di = q == 0 ? 0 : (q == 7 ? 1 : q + 1);
            bits |= di << (3 * p);
        }
        uint8_t* o = out.data() + k * 16;
        o[0] = uint8_t(std::nearbyint(a0));
        o[1] = uint8_t(std::nearbyint(a1));
        if (g_quebra == "tinta") std::swap(o[0], o[1]);
        for (int b = 0; b < 6; b++) o[2 + b] = uint8_t(bits >> (8 * b));
        o[8] = o[9] = o[10] = o[11] = 0xFF;
    }
    return out;
}

struct Pacote { const char* caminho; std::vector<std::string> nomes; bool tinta; };

static int GerarTexturas(const Indice& idx, FILE* big, const std::wstring& saida)
{
    std::vector<Pacote> pacotes = {
        {"Data\\UI\\SOCIALHUB_TexturePack", {"BACKING_9SLICE_DIALOG", "BACKING_9SLICE_FILL", "CCHAR_SOCIAL_HUB",
                                             "ICON_SOCIALHUB_AVATARPLAYER", "ICON_SOCIALHUB_AVATARFRIEND",
                                             "ICON_SOCIALHUB_CONNECTION"}, false},
        {"Data\\UI\\HUD_TexturePack", {"ICON_GLOBAL_MONEY"}, false},
        {"Data\\UI\\gamelog_texturepack", {}, true},
    };
    for (int i = 0; i < 60; i++) {
        char n[32];
        snprintf(n, sizeof n, "TATTOO_PHOENIX_%03d", i);
        pacotes[2].nomes.push_back(n);
    }
    CriarPasta(saida);
    std::vector<std::string> feitos;
    for (const Pacote& pk : pacotes) {
        auto ip = idx.find(Uid(std::string(pk.caminho) + ".perm.bin"));
        auto it = idx.find(Uid(std::string(pk.caminho) + ".temp.bin"));
        if (ip == idx.end() || it == idx.end()) throw Erro(4, std::string("pacote nao esta no UI.big: ") + pk.caminho);
        Bytes perm = LerEntrada(big, ip->second), temp = LerEntrada(big, it->second);
        for (const Tex& t : Texturas(perm)) {
            if (std::find(pk.nomes.begin(), pk.nomes.end(), t.nome) == pk.nomes.end()) continue;
            size_t blocos = size_t(std::max(1, (t.w + 3) / 4)) * size_t(std::max(1, (t.h + 3) / 4));
            size_t esperado = blocos * (pk.tinta ? 8 : 16);
            size_t ini = size_t(std::min<uint64_t>(t.pos, temp.size()));
            size_t tem = std::min<size_t>(t.nbytes, temp.size() - ini);
            if (t.fmt != (pk.tinta ? kFmtDxt1 : kFmtDxt5) || tem < esperado)
                throw Erro(4, t.nome + ": formato ou tamanho inesperado");
            Bytes dds = pk.tinta ? [&] { Bytes b = TintaDxt5(t.w, t.h, temp.data() + ini); return DdsDxt5(t.w, t.h, b.data(), b.size()); }()
                                 : DdsDxt5(t.w, t.h, temp.data() + ini, esperado);
            Escrever(saida + L"\\" + Largo(t.nome) + L".dds", dds);
            feitos.push_back(t.nome);
        }
    }
    std::string faltam;
    for (const Pacote& pk : pacotes)
        for (const std::string& n : pk.nomes)
            if (std::find(feitos.begin(), feitos.end(), n) == feitos.end()) faltam += " " + n;
    if (!faltam.empty()) throw Erro(4, "faltaram texturas:" + faltam);
    return int(feitos.size());
}

// ------------------------------------------------------------------ zlib (inflate, no estilo do puff do zlib)
struct Huff { short count[16]; short symbol[320]; };

static int Construir(Huff& h, const short* length, int n)
{
    memset(h.count, 0, sizeof h.count);
    for (int s = 0; s < n; s++) h.count[length[s]]++;
    if (h.count[0] == n) return 0;
    int left = 1;
    for (int len = 1; len < 16; len++) {
        left <<= 1;
        left -= h.count[len];
        if (left < 0) return left;
    }
    short offs[16];
    offs[1] = 0;
    for (int len = 1; len < 15; len++) offs[len + 1] = short(offs[len] + h.count[len]);
    for (int s = 0; s < n; s++)
        if (length[s] != 0) h.symbol[offs[length[s]]++] = short(s);
    return left;
}

struct Inflador {
    const uint8_t* in;
    size_t n, pos = 0;
    uint32_t bitbuf = 0;
    int bitcnt = 0;
    Bytes out;

    int bits(int need)
    {
        uint32_t val = bitbuf;
        while (bitcnt < need) {
            if (pos >= n) throw Erro(5, "zlib curto");
            val |= uint32_t(in[pos++]) << bitcnt;
            bitcnt += 8;
        }
        bitbuf = need >= 32 ? 0 : (val >> need);
        bitcnt -= need;
        return int(val & ((1u << need) - 1));
    }
    int decode(const Huff& h)
    {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len < 16; len++) {
            code |= bits(1);
            int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        throw Erro(5, "zlib: codigo invalido");
    }
    void stored()
    {
        bitbuf = 0;
        bitcnt = 0;
        if (pos + 4 > n) throw Erro(5, "zlib curto");
        size_t len = size_t(in[pos]) | (size_t(in[pos + 1]) << 8);
        pos += 4;
        if (pos + len > n) throw Erro(5, "zlib curto");
        out.insert(out.end(), in + pos, in + pos + len);
        pos += len;
    }
    void codes(const Huff& lc, const Huff& dc)
    {
        static const short lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const short lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const short dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        for (;;) {
            int sym = decode(lc);
            if (sym < 256) {
                out.push_back(uint8_t(sym));
            } else if (sym == 256) {
                return;
            } else {
                sym -= 257;
                if (sym >= 29) throw Erro(5, "zlib: comprimento invalido");
                int len = lbase[sym] + bits(lext[sym]);
                int ds = decode(dc);
                if (ds >= 30) throw Erro(5, "zlib: distancia invalida");
                size_t dist = size_t(dbase[ds]) + size_t(bits(dext[ds]));
                if (dist > out.size()) throw Erro(5, "zlib: distancia longe demais");
                size_t ini = out.size() - dist;
                for (int k = 0; k < len; k++) out.push_back(out[ini + k]);
            }
        }
    }
    void fixo()
    {
        static Huff lc, dc;
        static bool feito = false;
        if (!feito) {
            short l[288];
            for (int s = 0; s < 288; s++) l[s] = s < 144 ? 8 : s < 256 ? 9 : s < 280 ? 7 : 8;
            Construir(lc, l, 288);
            for (int s = 0; s < 30; s++) l[s] = 5;
            Construir(dc, l, 30);
            feito = true;
        }
        codes(lc, dc);
    }
    void dinamico()
    {
        static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        short lengths[320];
        int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (nlen > 286 || ndist > 30) throw Erro(5, "zlib: tabela invalida");
        int index;
        for (index = 0; index < ncode; index++) lengths[order[index]] = short(bits(3));
        for (; index < 19; index++) lengths[order[index]] = 0;
        Huff lc, dc;
        if (Construir(lc, lengths, 19) != 0) throw Erro(5, "zlib: tabela invalida");
        index = 0;
        while (index < nlen + ndist) {
            int sym = decode(lc);
            if (sym < 16) {
                lengths[index++] = short(sym);
            } else {
                short len = 0;
                int rep;
                if (sym == 16) {
                    if (index == 0) throw Erro(5, "zlib: repeticao sem anterior");
                    len = lengths[index - 1];
                    rep = 3 + bits(2);
                } else if (sym == 17) {
                    rep = 3 + bits(3);
                } else {
                    rep = 11 + bits(7);
                }
                if (index + rep > nlen + ndist) throw Erro(5, "zlib: repeticao demais");
                while (rep--) lengths[index++] = len;
            }
        }
        if (lengths[256] == 0) throw Erro(5, "zlib: sem fim de bloco");
        int err = Construir(lc, lengths, nlen);
        if (err < 0 || (err > 0 && nlen - lc.count[0] != 1)) throw Erro(5, "zlib: tabela invalida");
        err = Construir(dc, lengths + nlen, ndist);
        if (err < 0 || (err > 0 && ndist - dc.count[0] != 1)) throw Erro(5, "zlib: tabela invalida");
        codes(lc, dc);
    }
    Bytes rodar()
    {
        int ultimo;
        do {
            ultimo = bits(1);
            int tipo = bits(2);
            if (tipo == 0) stored();
            else if (tipo == 1) fixo();
            else if (tipo == 2) dinamico();
            else throw Erro(5, "zlib: bloco invalido");
        } while (!ultimo);
        return out;
    }
};

static Bytes Zlib(const uint8_t* p, size_t n)
{
    if (n < 2 || (p[0] & 0x0F) != 8 || ((p[0] << 8) | p[1]) % 31) throw Erro(5, "zlib invalido");
    Inflador f{p + 2, n - 2};
    return f.rodar();
}

// ------------------------------------------------------------------ SWF / fontes
struct Bits {
    const Bytes& d;
    size_t p;
    int b = 0;
    uint32_t ub(int n)
    {
        uint32_t v = 0;
        for (int i = 0; i < n; i++) {
            if (p >= d.size()) throw Erro(5, "SWF curto");
            v = (v << 1) | ((d[p] >> (7 - b)) & 1);
            if (++b == 8) { b = 0; p++; }
        }
        return v;
    }
    int32_t sb(int n)
    {
        uint32_t v = ub(n);
        if (n && (v & (1u << (n - 1)))) return int32_t(int64_t(v) - (int64_t(1) << n));
        return int32_t(v);
    }
    void alinhar() { if (b) { b = 0; p++; } }
};

struct Pt { int64_t x, y; bool on; };
using Contorno = std::vector<Pt>;

struct Fonte {
    std::string nome;
    bool bold, italico;
    std::vector<std::vector<Contorno>> formas;
    std::vector<uint16_t> codigos;
    int asc, desc, lead, escala;
    std::vector<int> avancos;
};

static std::vector<Contorno> LerForma(const Bytes& d, size_t p)
{
    Bits b{d, p};
    int nf = int(b.ub(4)), nl = int(b.ub(4));
    std::vector<Contorno> cs;
    int atual = -1;
    int64_t x = 0, y = 0;
    for (;;) {
        if (b.ub(1) == 0) {
            uint32_t flags = b.ub(5);
            if (flags == 0) break;
            if (flags & 1) {
                int n = int(b.ub(5));
                x = b.sb(n);
                y = b.sb(n);
                cs.push_back({{x, y, true}});
                atual = int(cs.size()) - 1;
            }
            if (flags & 2) b.ub(nf);
            if (flags & 4) b.ub(nf);
            if (flags & 8) b.ub(nl);
            if (flags & 16) throw Erro(5, "NewStyles num glifo");
        } else {
            uint32_t reta = b.ub(1);
            int n = int(b.ub(4)) + 2;
            if (atual < 0) {
                cs.push_back({{x, y, true}});
                atual = int(cs.size()) - 1;
            }
            if (reta) {
                if (b.ub(1)) {
                    x += b.sb(n);
                    y += b.sb(n);
                } else if (b.ub(1)) {
                    y += b.sb(n);
                } else {
                    x += b.sb(n);
                }
                cs[atual].push_back({x, y, true});
            } else {
                int64_t cx = x + b.sb(n);
                int64_t cy = y + b.sb(n);
                x = cx + b.sb(n);
                y = cy + b.sb(n);
                cs[atual].push_back({cx, cy, false});
                cs[atual].push_back({x, y, true});
            }
        }
    }
    return cs;
}

static std::vector<Fonte> LerFontes(const Bytes& d)
{
    std::vector<Fonte> out;
    Bits b{d, 8};
    int n = int(b.ub(5));
    for (int i = 0; i < 4; i++) b.sb(n);
    b.alinhar();
    size_t p = b.p + 4;
    while (p < d.size()) {
        uint16_t cl = Le<uint16_t>(d, p, 5);
        p += 2;
        uint32_t t = cl >> 6, ln = cl & 0x3F;
        if (ln == 0x3F) {
            ln = Le<uint32_t>(d, p, 5);
            p += 4;
        }
        Bytes c(d.begin() + std::min(p, d.size()), d.begin() + std::min(p + size_t(ln), d.size()));
        p += ln;
        if (t == 75 || t == 48) {
            Fonte f;
            uint8_t flags = Le<uint8_t>(c, 2, 5), nl = Le<uint8_t>(c, 4, 5);
            std::string nome;
            for (size_t k = 5; k < 5u + nl && k < c.size(); k++) nome += char(c[k]);
            while (!nome.empty() && nome.back() == '\0') nome.pop_back();
            size_t q = 5 + nl;
            uint16_t ng = Le<uint16_t>(c, q, 5);
            q += 2;
            bool largo = flags & 0x08;
            size_t base = q, tam = largo ? 4 : 2;
            auto off = [&](size_t i) -> size_t { return largo ? Le<uint32_t>(c, base + i * tam, 5) : Le<uint16_t>(c, base + i * tam, 5); };
            for (size_t i = 0; i < ng; i++) f.formas.push_back(LerForma(c, base + off(i)));
            q = base + off(ng);
            for (size_t i = 0; i < ng; i++) f.codigos.push_back(Le<uint16_t>(c, q + 2 * i, 5));
            q += 2 * size_t(ng);
            f.asc = Le<uint16_t>(c, q, 5);
            f.desc = Le<uint16_t>(c, q + 2, 5);
            f.lead = Le<int16_t>(c, q + 4, 5);
            q += 6;
            for (size_t i = 0; i < ng; i++) f.avancos.push_back(Le<int16_t>(c, q + 2 * i, 5));
            f.nome = nome;
            f.bold = flags & 1;
            f.italico = (flags & 2) != 0;
            f.escala = t == 75 ? 20 : 1;
            out.push_back(std::move(f));
        }
        if (t == 0) break;
    }
    return out;
}

static int64_t Arred(double v) { return int64_t(std::nearbyint(v)); } // round() do Python: metade para o par

struct P2 { int64_t x, y; bool on; };

static int64_t Area2(const std::vector<P2>& pts)
{
    int64_t a = 0;
    for (size_t i = 0; i < pts.size(); i++) {
        const P2& p1 = pts[i];
        const P2& p2 = pts[(i + 1) % pts.size()];
        a += p1.x * p2.y - p2.x * p1.y;
    }
    return a;
}

static bool Dentro(double px, double py, const std::vector<P2>& pts)
{
    bool r = false;
    size_t n = pts.size();
    for (size_t i = 0; i < n; i++) {
        const P2& a = pts[i];
        const P2& b = pts[(i + n - 1) % n];
        double x1 = double(a.x), y1 = double(a.y), x2 = double(b.x), y2 = double(b.y);
        if (((y1 > py) != (y2 > py)) && px < (x2 - x1) * (py - y1) / (y2 - y1) + x1) r = !r;
    }
    return r;
}

struct Glifo { Bytes dados; int64_t bb[4] = {0, 0, 0, 0}; size_t npts = 0, ncont = 0; };

static Glifo GlifoTtf(const std::vector<Contorno>& contornos, int esc)
{
    std::vector<std::vector<P2>> cs;
    for (const Contorno& c : contornos) {
        std::vector<P2> pts;
        for (const Pt& p : c) pts.push_back({Arred(double(p.x) / esc), -Arred(double(p.y) / esc), p.on});
        if (pts.size() > 1 && pts[0].x == pts.back().x && pts[0].y == pts.back().y && pts.back().on) pts.pop_back();
        if (pts.size() >= 2) cs.push_back(pts);
    }
    // profundidade: fora (par) horario no y para cima = area negativa
    for (size_t i = 0; i < cs.size(); i++) {
        std::vector<P2>& c = cs[i];
        const P2* on = &c[0];
        for (const P2& p : c) if (p.on) { on = &p; break; }
        double px = double(on->x) + 0.25, py = double(on->y) + 0.25;
        int prof = 0;
        for (size_t j = 0; j < cs.size(); j++)
            if (j != i && Dentro(px, py, cs[j])) prof++;
        bool querHorario = prof % 2 == 0;
        if ((Area2(c) < 0) != querHorario && g_quebra != "fonte") std::reverse(c.begin(), c.end());
        if (std::none_of(c.begin(), c.end(), [](const P2& p) { return p.on; })) throw Erro(5, "contorno sem ponto na curva");
        while (!c[0].on) std::rotate(c.begin(), c.begin() + 1, c.end());
    }
    Glifo g;
    if (cs.empty()) return g;
    g.bb[0] = g.bb[2] = cs[0][0].x;
    g.bb[1] = g.bb[3] = cs[0][0].y;
    for (auto& c : cs)
        for (auto& p : c) {
            g.bb[0] = std::min(g.bb[0], p.x); g.bb[1] = std::min(g.bb[1], p.y);
            g.bb[2] = std::max(g.bb[2], p.x); g.bb[3] = std::max(g.bb[3], p.y);
        }
    Saida o;
    o.be16(int64_t(cs.size()));
    for (int k = 0; k < 4; k++) o.be16(g.bb[k]);
    size_t n = 0;
    for (auto& c : cs) { n += c.size(); o.be16(int64_t(n - 1)); }
    o.be16(0);
    for (auto& c : cs) for (auto& p : c) o.u8(p.on ? 1 : 0);
    int64_t px = 0, py = 0;
    for (auto& c : cs) for (auto& p : c) { o.be16(p.x - px); px = p.x; }
    for (auto& c : cs) for (auto& p : c) { o.be16(p.y - py); py = p.y; }
    o.pad4();
    g.dados = o.b;
    g.npts = n;
    g.ncont = cs.size();
    return g;
}

static uint32_t Soma(Bytes b)
{
    while (b.size() % 4) b.push_back(0);
    uint32_t s = 0;
    for (size_t i = 0; i < b.size(); i += 4) s += (uint32_t(b[i]) << 24) | (uint32_t(b[i + 1]) << 16) | (uint32_t(b[i + 2]) << 8) | b[i + 3];
    return s;
}

static int Log2(int v) { int r = 0; while (v > 1) { v >>= 1; r++; } return r; }

static Bytes Cmap4(const std::map<uint16_t, int>& mapa)
{
    struct Seg { int ini, fim, delta; };
    std::vector<Seg> segs;
    for (auto& kv : mapa)
        if (kv.first < 0xFFFF) segs.push_back({kv.first, kv.first, (kv.second - kv.first) & 0xFFFF});
    segs.push_back({0xFFFF, 0xFFFF, 1});
    int n = int(segs.size()), busca = 1;
    while (busca * 2 <= n) busca *= 2;
    Saida corpo;
    corpo.be16(n * 2); corpo.be16(busca * 2); corpo.be16(Log2(busca)); corpo.be16(n * 2 - busca * 2);
    for (auto& s : segs) corpo.be16(s.fim);
    corpo.be16(0);
    for (auto& s : segs) corpo.be16(s.ini);
    for (auto& s : segs) corpo.be16(s.delta);
    corpo.zeros(size_t(n) * 2);
    Saida o;
    o.be16(0); o.be16(1); o.be16(3); o.be16(1); o.be32(12);
    o.be16(4); o.be16(int64_t(14 + corpo.b.size())); o.be16(0);
    o.raw(corpo.b.data(), corpo.b.size());
    return o.b;
}

static Bytes NomeTab(const std::string& familia)
{
    std::string semEspaco;
    for (char ch : familia) if (ch != ' ') semEspaco += ch;
    std::vector<std::pair<int, std::string>> regs = {{1, familia}, {2, "Regular"}, {4, familia}, {6, semEspaco}};
    Saida recs, strs;
    for (auto& r : regs) {
        recs.be16(3); recs.be16(1); recs.be16(0x409); recs.be16(r.first);
        recs.be16(int64_t(r.second.size() * 2)); recs.be16(int64_t(strs.b.size()));
        for (unsigned char ch : r.second) strs.be16(ch);
    }
    Saida o;
    o.be16(0); o.be16(int64_t(regs.size())); o.be16(int64_t(6 + 12 * regs.size()));
    o.raw(recs.b.data(), recs.b.size());
    o.raw(strs.b.data(), strs.b.size());
    return o.b;
}

static Bytes Ttf(const Fonte& f)
{
    int esc = f.escala;
    std::vector<Glifo> glifos(1);
    for (auto& forma : f.formas) glifos.push_back(GlifoTtf(forma, esc));
    std::vector<int64_t> avanc = {Arred(double(f.asc) / esc / 2)};
    for (int a : f.avancos) avanc.push_back(Arred(double(a) / esc));
    Bytes glyf;
    std::vector<uint32_t> loca = {0};
    for (auto& g : glifos) { glyf.insert(glyf.end(), g.dados.begin(), g.dados.end()); loca.push_back(uint32_t(glyf.size())); }
    bool tem = false;
    int64_t xmin = 0, ymin = 0, xmax = 0, ymax = 0;
    for (auto& g : glifos) {
        if (g.dados.empty()) continue;
        if (!tem) { xmin = g.bb[0]; ymin = g.bb[1]; xmax = g.bb[2]; ymax = g.bb[3]; tem = true; continue; }
        xmin = std::min(xmin, g.bb[0]); ymin = std::min(ymin, g.bb[1]); xmax = std::max(xmax, g.bb[2]); ymax = std::max(ymax, g.bb[3]);
    }
    if (!tem) throw Erro(5, "fonte sem glifos");
    size_t ng = glifos.size();
    int64_t asc = Arred(double(f.asc) / esc), desc = Arred(double(f.desc) / esc);
    std::map<uint16_t, int> mapa;
    for (size_t i = 0; i < f.codigos.size(); i++) mapa[f.codigos[i]] = int(i) + 1;
    std::map<std::string, Bytes> tab;
    {
        Saida o;
        o.be32(0x00010000); o.be32(0x00010000); o.be32(0); o.be32(0x5F0F3CF5); o.be16(0x000B); o.be16(1024);
        o.be64(0); o.be64(0);
        o.be16(xmin); o.be16(ymin); o.be16(xmax); o.be16(ymax);
        o.be16((f.bold ? 1 : 0) | (f.italico ? 2 : 0)); o.be16(8); o.be16(2); o.be16(1); o.be16(0);
        tab["head"] = o.b;
    }
    {
        Saida o;
        int64_t maxAv = *std::max_element(avanc.begin(), avanc.end());
        o.be32(0x00010000); o.be16(asc); o.be16(-desc); o.be16(Arred(double(f.lead) / esc)); o.be16(maxAv);
        o.be16(xmin); o.be16(0); o.be16(xmax); o.be16(1);
        for (int k = 0; k < 7; k++) o.be16(0);
        o.be16(int64_t(ng));
        tab["hhea"] = o.b;
    }
    {
        Saida o;
        size_t mp = 0, mc = 0;
        for (auto& g : glifos) { mp = std::max(mp, g.npts); mc = std::max(mc, g.ncont); }
        o.be32(0x00010000); o.be16(int64_t(ng)); o.be16(int64_t(mp)); o.be16(int64_t(mc));
        o.be16(0); o.be16(0); o.be16(2);
        for (int k = 0; k < 8; k++) o.be16(0);
        tab["maxp"] = o.b;
    }
    {
        Saida o;
        for (size_t i = 0; i < ng; i++) { o.be16(avanc[i]); o.be16(glifos[i].bb[0]); }
        tab["hmtx"] = o.b;
    }
    {
        Saida o;
        for (uint32_t v : loca) o.be32(v);
        tab["loca"] = o.b;
    }
    tab["glyf"] = glyf;
    tab["cmap"] = Cmap4(mapa);
    tab["name"] = NomeTab(f.nome);
    {
        Saida o;
        o.be32(0x00030000); o.be32(0); o.be16(-100); o.be16(50);
        for (int k = 0; k < 5; k++) o.be32(0);
        tab["post"] = o.b;
    }
    int nt = int(tab.size()), busca = 1;
    while (busca * 2 <= nt) busca *= 2;
    Saida cab;
    cab.be32(0x00010000); cab.be16(nt); cab.be16(busca * 16); cab.be16(Log2(busca)); cab.be16(nt * 16 - busca * 16);
    size_t off = 12 + 16 * size_t(nt), posHead = 0;
    Saida dir, dados;
    for (auto& kv : tab) { // std::map ja vem em ordem de bytes, igual ao sorted() do Python
        const Bytes& b = kv.second;
        if (kv.first == "head") posHead = off + dados.b.size();
        dir.raw(kv.first.data(), 4);
        dir.be32(Soma(b)); dir.be32(int64_t(off + dados.b.size())); dir.be32(int64_t(b.size()));
        dados.raw(b.data(), b.size());
        dados.pad4();
    }
    Bytes arq = cab.b;
    arq.insert(arq.end(), dir.b.begin(), dir.b.end());
    arq.insert(arq.end(), dados.b.begin(), dados.b.end());
    uint32_t ajuste = 0xB1B0AFBAu - Soma(arq);
    for (int k = 0; k < 4; k++) arq[posHead + 8 + k] = uint8_t(ajuste >> (24 - 8 * k));
    return arq;
}

// FontsEnglish no UI.big: chunk 0x442A39D9 com o nome em +0x44, tamanho do SWF em +0x68 e o SWF em +0x78.
static const uint32_t kUidFontsEnglish = 0x119ADA9Du, kChunkTela = 0x442A39D9u;

static bool EhFontsEnglish(const Bytes& d)
{
    return d.size() > 0x78 && Le<uint32_t>(d, 0) == kChunkTela && memcmp(d.data() + 0x44, "FontsEnglish\0", 13) == 0;
}

static int GerarFontes(const Indice& idx, FILE* big, const std::wstring& saida)
{
    Bytes tela;
    auto it = idx.find(kUidFontsEnglish);
    if (it != idx.end()) tela = LerEntrada(big, it->second);
    if (!EhFontsEnglish(tela)) { // outra versao do UI.big: procura pelo nome
        tela.clear();
        for (auto& kv : idx) {
            Bytes d;
            try { d = LerEntrada(big, kv.second); } catch (const Erro&) { continue; }
            if (EhFontsEnglish(d)) { tela = std::move(d); break; }
        }
    }
    if (tela.empty()) throw Erro(5, "nao achei o FontsEnglish no UI.big");
    size_t n = Le<uint32_t>(tela, 0x68, 5);
    if (0x78 + n > tela.size()) throw Erro(5, "FontsEnglish cortado");
    Bytes swf(tela.begin() + 0x78, tela.begin() + 0x78 + n);
    if (swf.size() >= 8 && (memcmp(swf.data(), "CFX", 3) == 0 || memcmp(swf.data(), "CWS", 3) == 0)) {
        Bytes corpo = Zlib(swf.data() + 8, swf.size() - 8);
        swf.resize(8);
        swf.insert(swf.end(), corpo.begin(), corpo.end());
    }
    CriarPasta(saida);
    int feitas = 0;
    for (const Fonte& f : LerFontes(swf)) {
        std::string nome;
        for (char ch : f.nome) if (ch != ' ') nome += ch;
        Escrever(saida + L"\\" + Largo(nome) + L".ttf", Ttf(f));
        feitas++;
    }
    if (feitas == 0) throw Erro(5, "o FontsEnglish nao tem fontes");
    return feitas;
}

// ------------------------------------------------------------------ main
int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) {
        printf("Uso: sdcoop_gerar.exe <pasta do jogo (com UI.bix/UI.big)> <pasta de saida>\n");
        return 2;
    }
    char q[32] = {};
    if (GetEnvironmentVariableA("SDCOOP_GERAR_QUEBRA", q, sizeof q)) g_quebra = q;
    std::wstring pasta = argv[1], saida = argv[2];
    while (pasta.size() > 3 && (pasta.back() == L'\\' || pasta.back() == L'/')) pasta.pop_back();
    while (saida.size() > 3 && (saida.back() == L'\\' || saida.back() == L'/')) saida.pop_back();
    IniciarCrc();
    try {
        CriarPasta(saida);
        g_log = _wfopen((saida + L"\\sdcoop_gerar.log").c_str(), L"w");
        Log("sdcoop_gerar: lendo UI.bix/UI.big");
        if (GetFileAttributesW((pasta + L"\\UI.bix").c_str()) == INVALID_FILE_ATTRIBUTES ||
            GetFileAttributesW((pasta + L"\\UI.big").c_str()) == INVALID_FILE_ATTRIBUTES)
            throw Erro(3, "a pasta nao tem UI.bix/UI.big (nao e a pasta do Sleeping Dogs Definitive Edition)");
        Indice idx = LerIndice(LerArquivo(pasta + L"\\UI.bix", 3));
        FILE* big = _wfopen((pasta + L"\\UI.big").c_str(), L"rb");
        if (!big) throw Erro(3, "nao consegui abrir o UI.big");
        int nt = 0, nf = 0;
        try {
            nt = GerarTexturas(idx, big, saida + L"\\sdcoop_ui");
            Log("%d texturas em sdcoop_ui", nt);
            nf = GerarFontes(idx, big, saida + L"\\sdcoop_fontes");
            Log("%d fontes em sdcoop_fontes", nf);
        } catch (...) {
            fclose(big);
            throw;
        }
        fclose(big);
        Log("OK");
    } catch (const Erro& e) {
        Log("ERRO: %s", e.what());
        if (g_log) fclose(g_log);
        return e.codigo;
    } catch (const std::exception& e) {
        Log("ERRO: %s", e.what());
        if (g_log) fclose(g_log);
        return 9;
    }
    if (g_log) fclose(g_log);
    return 0;
}
