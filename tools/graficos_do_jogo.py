"""Graficos do jogo para o placar do TAB: tira 7 texturas (DXT5) dos pacotes de UI do UI.big do jogo
instalado de quem roda. O mod nao distribui nada do jogo: este script gera os arquivos na maquina do jogador.

Uso: python -I tools/graficos_do_jogo.py <pasta do jogo (com UI.bix/UI.big)> build/ui
(o preparo das copias de teste copia build/ui para <copia>/sdcoop_ui)

Formatos (lidos no jogo DE, PC64):
  .bix = qChunk(16) + indice: na DE, +0x60 contagem, +0x68 qOffset64 -> entradas de 24 bytes
         (uid, offset/4, load_offset, tam. comprimido, extra, tam. real). uid = CRC-32/MPEG-2 do caminho em maiusculas.
  .big = blocos; comprimido = pula (load_offset & 0xFFF), cabecalho 'PMCQ' de 0x40 + LZ.
  X.perm.bin: chunks Illusion.Texture (0xCDBFA090); nome em +0x34, formato +0x5C, w/h +0x64, bytes +0x78,
  posicao no X.temp.bin +0x80.
Desenho em tinta da pausa (TINTA): a fenix do Game Log, 60 quadros DXT1 (tinta preta no branco). Vira DXT5
branco com alfa = 255 - brilho, para o mod pintar a tinta da cor que quiser por cima do jogo (precisa de numpy).
"""
import os, struct, sys

PACOTES = {
    r"Data\UI\SOCIALHUB_TexturePack": ["BACKING_9SLICE_DIALOG", "BACKING_9SLICE_FILL", "CCHAR_SOCIAL_HUB",
                                       "ICON_SOCIALHUB_AVATARPLAYER", "ICON_SOCIALHUB_AVATARFRIEND",
                                       "ICON_SOCIALHUB_CONNECTION"],
    r"Data\UI\HUD_TexturePack": ["ICON_GLOBAL_MONEY"],
}
TINTA = {r"Data\UI\gamelog_texturepack": ["TATTOO_PHOENIX_%03d" % i for i in range(60)]}
CHUNK_TEXTURA = 0xCDBFA090
FMT_DXT1, FMT_DXT5 = 1, 3

_T = []
for i in range(256):
    c = i << 24
    for _ in range(8):
        c = ((c << 1) ^ 0x04C11DB7) if c & 0x80000000 else (c << 1)
    _T.append(c & 0xFFFFFFFF)


def uid(caminho):
    h = 0xFFFFFFFF
    for b in caminho.upper().encode("latin1"):
        h = ((h << 8) & 0xFFFFFFFF) ^ _T[((h >> 24) ^ b) & 0xFF]
    return h


def ler_indice(bix):
    d = open(bix, "rb").read()
    _, _, _, doff = struct.unpack_from("<4I", d, 0)
    base = 0x10 + doff
    if d[base + 0x58:base + 0x60] != b"\xff" * 8:
        raise SystemExit("UI.bix nao e da Definitive Edition (PC64)")
    n = struct.unpack_from("<I", d, base + 0x60)[0]
    eoff = base + 0x68 + struct.unpack_from("<q", d, base + 0x68)[0]
    return {e[0]: e for e in (struct.unpack_from("<6I", d, eoff + i * 24) for i in range(n))}


def lz(buf):
    mid, _, _, doff, _, csize, usize, _ = struct.unpack_from("<IHHIIqqq", buf, 0)
    if mid != 0x51434D50:
        raise ValueError("bloco sem PMCQ")
    i, out, cache, cur = doff, bytearray(), [(0, 0)] * 32, 0
    while i < csize and len(out) < usize:
        bits = buf[i]; i += 1
        if bits < 32:
            out += buf[i:i + bits + 1]; i += bits + 1
            continue
        idx, et = bits & 31, bits >> 5
        if et == 1:
            off, ln = cache[idx]
        else:
            off = buf[i] | (idx << 8); i += 1
            if et == 7:
                ln = buf[i] + 1; i += 1
            else:
                ln = et + 1
            cache[cur] = (off, ln); cur = (cur + 1) & 31
        ini = len(out) - off
        if off >= ln:
            out += out[ini:ini + ln]
        else:
            for k in range(ln):
                out.append(out[ini + k])
    return bytes(out)


def ler_entrada(big, e):
    _, odiv4, load_off, csz, _, usz = e
    big.seek(odiv4 * 4)
    if csz == 0 or csz == usz:
        return big.read(usz)
    pula = load_off & 0xFFF
    return lz(big.read(pula + csz)[pula:])


def texturas(perm):
    p = 0
    while p + 16 <= len(perm):
        cuid, tam, _, doff = struct.unpack_from("<4I", perm, p)
        if tam == 0 and cuid == 0:
            break
        if cuid == CHUNK_TEXTURA:
            r = p + 16 + doff
            nome = perm[r + 0x34:r + 0x58].split(b"\0")[0].decode("latin1")
            fmt = perm[r + 0x5C]
            w, h = struct.unpack_from("<HH", perm, r + 0x64)
            nbytes = struct.unpack_from("<I", perm, r + 0x78)[0]
            pos = struct.unpack_from("<Q", perm, r + 0x80)[0]
            yield nome, fmt, w, h, nbytes, pos
        p += 16 + tam


def dds_dxt5(w, h, dados):
    pf = struct.pack("<II4s5I", 32, 0x4, b"DXT5", 0, 0, 0, 0, 0)
    cab = struct.pack("<7I44s", 124, 0x1 | 0x2 | 0x4 | 0x1000 | 0x80000, h, w, len(dados), 1, 1, b"\0" * 44)
    return b"DDS " + cab + pf + struct.pack("<5I", 0x1000, 0, 0, 0, 0) + dados


def tinta_dxt5(w, h, dados):
    """DXT1 (tinta escura no claro) -> blocos DXT5 brancos com alfa = 255 - brilho."""
    import numpy as np
    nb = max(1, (w + 3) // 4) * max(1, (h + 3) // 4)
    b = np.frombuffer(dados[:nb * 8], dtype=[("c0", "<u2"), ("c1", "<u2"), ("ix", "<u4")])
    def lum(c):
        c = c.astype(np.float32)
        r, g, bb = np.floor(c / 2048) % 32 * 255 / 31, np.floor(c / 32) % 64 * 255 / 63, c % 32 * 255 / 31
        return 0.299 * r + 0.587 * g + 0.114 * bb
    l0, l1 = lum(b["c0"]), lum(b["c1"])
    quatro = b["c0"] > b["c1"]
    pal = np.stack([l0, l1, np.where(quatro, (2 * l0 + l1) / 3, (l0 + l1) / 2),
                    np.where(quatro, (l0 + 2 * l1) / 3, 255.0)], 1)                     # (nb, 4)
    ind = (b["ix"][:, None] >> (2 * np.arange(16, dtype=np.uint32))) & 3                  # (nb, 16)
    a = 255 - np.take_along_axis(pal, ind.astype(np.int64), 1)                            # alfa por pixel
    a0, a1 = a.max(1), a.min(1)
    faixa = np.maximum(a0 - a1, 1e-6)
    q = np.rint((a0[:, None] - a) / faixa[:, None] * 7).astype(np.uint64)                 # 0 = a0 ... 7 = a1
    q = np.where(a0[:, None] == a1[:, None], 0, q)
    di = np.where(q == 0, 0, np.where(q == 7, 1, q + 1)).astype(np.uint64)                # indice DXT5
    bits = (di << (3 * np.arange(16, dtype=np.uint64))).sum(1).astype(np.uint64)
    out = np.zeros((nb, 16), np.uint8)
    out[:, 0], out[:, 1] = np.rint(a0), np.rint(a1)
    for k in range(6):
        out[:, 2 + k] = (bits >> np.uint64(8 * k)) & np.uint64(0xFF)
    out[:, 8:12] = 0xFF                                                                   # cor branca (c0 = c1 = 0xFFFF)
    return out.tobytes()


def main(pasta, saida):
    bix = os.path.join(pasta, "UI.bix")
    if not os.path.isfile(bix):
        raise SystemExit("nao achei %s" % bix)
    idx = ler_indice(bix)
    os.makedirs(saida, exist_ok=True)
    feitos = []
    with open(bix[:-4] + ".big", "rb") as big:
        for pacote, quero in PACOTES.items():
            up, ut = uid(pacote + ".perm.bin"), uid(pacote + ".temp.bin")   # o uid ignora maiusculas
            if up not in idx or ut not in idx:
                raise SystemExit("pacote %s nao esta no UI.big" % pacote)
            perm, temp = ler_entrada(big, idx[up]), ler_entrada(big, idx[ut])
            for nome, fmt, w, h, nbytes, pos in texturas(perm):
                if nome not in quero:
                    continue
                dados = temp[pos:pos + nbytes]
                esperado = max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * 16
                if fmt != FMT_DXT5 or len(dados) < esperado:
                    raise SystemExit("%s: formato %d ou tamanho inesperado (%d de %d bytes)" % (nome, fmt, len(dados), esperado))
                open(os.path.join(saida, nome + ".dds"), "wb").write(dds_dxt5(w, h, dados[:esperado]))
                feitos.append(nome)
                print("%-30s %4dx%-4d DXT5" % (nome, w, h))
        for pacote, quero in TINTA.items():
            up, ut = uid(pacote + ".perm.bin"), uid(pacote + ".temp.bin")
            if up not in idx or ut not in idx:
                raise SystemExit("pacote %s nao esta no UI.big" % pacote)
            perm, temp = ler_entrada(big, idx[up]), ler_entrada(big, idx[ut])
            for nome, fmt, w, h, nbytes, pos in texturas(perm):
                if nome not in quero:
                    continue
                dados = temp[pos:pos + nbytes]
                esperado = max(1, (w + 3) // 4) * max(1, (h + 3) // 4) * 8
                if fmt != FMT_DXT1 or len(dados) < esperado:
                    raise SystemExit("%s: formato %d ou tamanho inesperado (%d de %d bytes)" % (nome, fmt, len(dados), esperado))
                open(os.path.join(saida, nome + ".dds"), "wb").write(dds_dxt5(w, h, tinta_dxt5(w, h, dados)))
                feitos.append(nome)
            print("%-30s %d quadros de tinta -> DXT5" % (pacote.split("\\")[-1], len(quero)))
    faltam = [n for q in list(PACOTES.values()) + list(TINTA.values()) for n in q if n not in feitos]
    if faltam:
        raise SystemExit("faltaram: %s" % ", ".join(faltam))
    print("%d texturas em %s" % (len(feitos), saida))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit(__doc__)
    main(sys.argv[1], sys.argv[2])
