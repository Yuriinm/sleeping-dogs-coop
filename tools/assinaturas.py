"""Assinaturas de bytes dos enderecos fixos do mod (coop-reverse-engineer, passo 6).

    python -I tools/assinaturas.py gerar   [exe]   -> docs/assinaturas.tsv (a partir dos RVAs em src/*.cpp)
    python -I tools/assinaturas.py conferir [exe]  -> acha cada assinatura no exe e compara com o RVA do codigo
    python -I tools/assinaturas.py autoteste [exe] -> as quebras de proposito tem que ser pegas

So le o exe (nunca escreve nele). Funcoes: os primeiros bytes da funcao, com os rel32 (call/jmp/jcc) e os
deslocamentos RIP-relativos trocados por ??. Globais: uma instrucao que le o global por RIP-relativo, e o RVA sai
do deslocamento dela. Cada assinatura cresce ate ter exatamente 1 resultado no .text.
"""
import os
import re
import struct
import sys

import numpy as np

AQUI = os.path.dirname(os.path.abspath(__file__))
RAIZ = os.path.dirname(AQUI)
EXE_PADRAO = r"C:\Program Files (x86)\Steam\steamapps\common\SleepingDogsDefinitiveEdition\sdhdship.exe"
TSV = os.path.join(RAIZ, "docs", "assinaturas.tsv")
TAMANHOS = (16, 20, 24, 32, 40, 48, 64, 80, 96, 128)


# ---------------------------------------------------------------- PE
class Exe:
    def __init__(self, caminho):
        self.caminho = caminho
        with open(caminho, "rb") as f:
            self.dados = f.read()
        d = self.dados
        pe = struct.unpack_from("<I", d, 0x3C)[0]
        assert d[pe:pe + 4] == b"PE\0\0", "nao e um PE"
        nsec = struct.unpack_from("<H", d, pe + 6)[0]
        opt = struct.unpack_from("<H", d, pe + 20)[0]
        self.tam_imagem = struct.unpack_from("<I", d, pe + 24 + 56)[0]
        self.secoes = []
        s = pe + 24 + opt
        for i in range(nsec):
            nome = d[s:s + 8].rstrip(b"\0").decode("latin-1")
            vsize, va, rsize, raw = struct.unpack_from("<IIII", d, s + 8)
            self.secoes.append((nome, va, max(vsize, rsize), raw, rsize))
            s += 40
        t = next(x for x in self.secoes if x[0] == ".text")
        self.text_rva, self.text = t[1], d[t[3]:t[3] + t[4]]

    def secao(self, rva):
        for nome, va, tam, raw, rsize in self.secoes:
            if va <= rva < va + tam:
                return nome
        return None

    def ler(self, rva, n):
        for nome, va, tam, raw, rsize in self.secoes:
            if va <= rva < va + rsize:
                o = raw + rva - va
                return self.dados[o:o + n]
        return b""


# ---------------------------------------------------------------- RVAs do codigo do mod
RX = re.compile(r"constexpr\s+uintptr_t\s+(\w+)\s*=\s*0x([0-9A-Fa-f]{5,})\s*;\s*(?://\s*(.*))?")
NAO_RVA = {"SimObject_Name", "SimObject_Transform", "Transform_WorldPos"}


def rvas_do_codigo():
    vistos = {}
    pasta = os.path.join(RAIZ, "src")
    for arq in sorted(os.listdir(pasta)):
        if not arq.endswith((".cpp", ".h")):
            continue
        for n, linha in enumerate(open(os.path.join(pasta, arq), encoding="utf-8", errors="replace"), 1):
            m = RX.search(linha)
            if not m or m.group(1) in NAO_RVA:
                continue
            rva = int(m.group(2), 16)
            if rva < 0x1000:
                continue
            chave = (m.group(1), rva)
            if chave not in vistos:
                vistos[chave] = (m.group(1), rva, "%s:%d" % (arq, n), (m.group(3) or "").strip())
    return list(vistos.values())


# ---------------------------------------------------------------- padroes
def mascara(exe, rva, n):
    """Bytes a partir de rva, com rel32 e deslocamentos RIP-relativos trocados por None."""
    b = exe.ler(rva, n + 4)       # 4 a mais: um rel32 cortado no fim da janela tambem vira ?? (nao fica meio fixo)
    pad = list(b)
    for k in range(1, len(b) - 3):
        alvo = rva + k + 4 + struct.unpack_from("<i", b, k)[0]
        if not (0 <= alvo < exe.tam_imagem + 0x10):
            continue
        anterior = b[k - 1]
        jcc = k >= 2 and b[k - 2] == 0x0F and 0x80 <= anterior <= 0x8F
        if anterior in (0xE8, 0xE9) or jcc or (anterior & 0xC7) == 0x05:
            for j in range(k, k + 4):
                pad[j] = None
    return pad[:n]


def texto(pad):
    return " ".join("??" if x is None else "%02X" % x for x in pad)


def de_texto(s):
    return [None if t == "??" else int(t, 16) for t in s.split()]


def regex(pad):
    return re.compile(b"".join(b"." if x is None else re.escape(bytes([x])) for x in pad), re.DOTALL)


def achar(exe, pad, limite=2):
    """RVAs onde o padrao bate no .text (ate 'limite')."""
    r = []
    rx = regex(pad)
    pos = 0
    while len(r) < limite:
        m = rx.search(exe.text, pos)
        if not m:
            break
        r.append(exe.text_rva + m.start())
        pos = m.start() + 1
    return r


def sig_funcao(exe, rva):
    for n in TAMANHOS:
        pad = mascara(exe, rva, n)
        while pad and pad[-1] is None:
            pad.pop()
        if sum(x is not None for x in pad) < 8:
            continue
        if achar(exe, pad) == [rva]:
            return {"tipo": "funcao", "padrao": texto(pad), "desl": 0, "imm": 0, "ajuste": 0}
    return None


_ALVOS = {}


def alvos(exe):
    """Para cada posicao p do .text: p + 4 + int32(p), como RVA (o fim de uma instrucao RIP-relativa sem imediato)."""
    if "a" not in _ALVOS:
        t = exe.text
        n = len(t) - 3
        disp = np.ndarray(shape=(n,), dtype="<i4", buffer=t, offset=0, strides=(1,))
        _ALVOS["a"] = disp.astype(np.int64) + np.arange(n, dtype=np.int64) + (exe.text_rva + 4)
        _ALVOS["modrm"] = np.frombuffer(t, dtype=np.uint8)
    return _ALVOS["a"], _ALVOS["modrm"]


def sig_global(exe, rva):
    a, b = alvos(exe)
    cands = []
    for ajuste in (0, 8, 4, 0x10, -8):            # tambem le rva+8 etc. (campo do objeto global)
        for imm in (0, 1, 4):
            ps = np.nonzero(a == rva + ajuste - imm)[0]
            for p in ps[:40]:
                if p >= 1 and (b[p - 1] & 0xC7) == 0x05:
                    cands.append((int(p), imm, ajuste))
        if cands:
            break
    melhor = None
    for p, imm, ajuste in cands[:12]:
        ref = exe.text_rva + p
        for antes in (3, 4, 2, 5, 7, 1):
            ini = ref - antes
            for n in TAMANHOS:
                pad = mascara(exe, ini, n)
                for j in range(antes, antes + 4):      # o deslocamento do global sempre vira ??
                    pad[j] = None
                while pad and pad[-1] is None:
                    pad.pop()
                if sum(x is not None for x in pad) < 8:
                    continue
                if achar(exe, pad) == [ini]:
                    s = {"tipo": "global", "padrao": texto(pad), "desl": antes, "imm": imm, "ajuste": -ajuste}
                    if melhor is None or len(pad) < len(de_texto(melhor["padrao"])):
                        melhor = s
                    break
            if melhor and len(de_texto(melhor["padrao"])) <= 16:
                return melhor
    return melhor


def resolver(exe, sig):
    """RVA dado pela assinatura neste exe, ou (None, motivo)."""
    hits = achar(exe, de_texto(sig["padrao"]))
    if len(hits) != 1:
        return None, ("nao achada" if not hits else "ambigua (%d+)" % len(hits))
    h = hits[0]
    if sig["tipo"] == "funcao":
        return h, ""
    d = struct.unpack_from("<i", exe.ler(h + sig["desl"], 4))[0]
    return h + sig["desl"] + 4 + sig["imm"] + d + sig["ajuste"], ""


# ---------------------------------------------------------------- comandos
def ler_tsv():
    linhas = [l.rstrip("\n").split("\t") for l in open(TSV, encoding="utf-8") if l.strip() and not l.startswith("#")]
    cab = linhas[0]
    return [dict(zip(cab, l)) for l in linhas[1:]]


def sha256(caminho):
    import hashlib
    h = hashlib.sha256()
    with open(caminho, "rb") as f:
        for bloco in iter(lambda: f.read(1 << 20), b""):
            h.update(bloco)
    return h.hexdigest()


def gerar(exe):
    lista = rvas_do_codigo()
    saida, falhas = [], []
    for nome, rva, onde, coment in lista:
        sec = exe.secao(rva)
        sig = sig_funcao(exe, rva) if sec == ".text" else sig_global(exe, rva)
        if not sig:
            falhas.append((nome, rva, sec))
            print("  SEM ASSINATURA  %-22s 0x%07X (%s)" % (nome, rva, sec))
            continue
        r, _ = resolver(exe, sig)
        assert r == rva, (nome, hex(rva), r)
        saida.append((nome, rva, sec, onde, sig))
        print("  ok  %-22s 0x%07X %-6s %s" % (nome, rva, sig["tipo"], sig["padrao"][:60]))
    with open(TSV, "w", encoding="utf-8") as f:
        f.write("# Assinaturas dos enderecos fixos do mod. Gerado por tools/assinaturas.py a partir de src/*.cpp.\n")
        f.write("# exe %s sha256 %s\n" % (os.path.basename(exe.caminho), sha256(exe.caminho)))
        f.write("# global: RVA = achado + desl + 4 + imm + int32(achado + desl) + ajuste\n")
        f.write("nome\trva\tsecao\tonde\ttipo\tdesl\timm\tajuste\tpadrao\n")
        for nome, rva, sec, onde, s in saida:
            f.write("%s\t0x%X\t%s\t%s\t%s\t%d\t%d\t%d\t%s\n" % (nome, rva, sec, onde, s["tipo"], s["desl"], s["imm"],
                                                              s["ajuste"], s["padrao"]))
    print("%d de %d enderecos com assinatura -> %s" % (len(saida), len(lista), TSV))
    return not falhas


def conferir(exe, quebrar=None):
    """Acha cada assinatura no exe e compara com o RVA que esta no codigo do mod."""
    codigo = {nome: rva for nome, rva, _, _ in rvas_do_codigo()}
    if quebrar:
        codigo[quebrar] += 0x10
    ruins = 0
    linhas = ler_tsv()
    for l in linhas:
        sig = {"tipo": l["tipo"], "padrao": l["padrao"], "desl": int(l["desl"]), "imm": int(l["imm"]),
               "ajuste": int(l["ajuste"])}
        r, motivo = resolver(exe, sig)
        esperado = codigo.get(l["nome"])
        if r is None:
            ruins += 1
            print("  FALHOU  %-22s %s" % (l["nome"], motivo))
        elif esperado is None:
            print("  aviso   %-22s nao esta mais no codigo (achada em 0x%X)" % (l["nome"], r))
        elif r != esperado:
            ruins += 1
            print("  FALHOU  %-22s codigo 0x%X, exe 0x%X" % (l["nome"], esperado, r))
    faltam = sorted(set(codigo) - {l["nome"] for l in linhas})
    for n in faltam:
        ruins += 1
        print("  FALHOU  %-22s esta no codigo e nao tem assinatura (rode: gerar)" % n)
    print("%d assinaturas, %d problemas" % (len(linhas), ruins))
    return ruins == 0


def autoteste(exe):
    ok = conferir(exe)
    print("== quebra 1: um RVA do codigo errado em 0x10 tem que ser pego")
    pegou1 = not conferir(exe, quebrar="HandleHit")
    print("== quebra 2: um byte da assinatura trocado tem que fazer ela nao achar")
    l = ler_tsv()[0]
    pad = de_texto(l["padrao"])
    i = next(j for j, x in enumerate(pad) if x is not None)
    pad[i] ^= 0xFF
    pegou2 = achar(exe, pad) != [int(l["rva"], 16)]
    print("quebra 1 pega: %s; quebra 2 pega: %s" % (pegou1, pegou2))
    res = ok and pegou1 and pegou2
    print("RESULTADO: %s" % ("PASSOU" if res else "FALHOU"))
    return res


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ("gerar", "conferir", "autoteste"):
        print(__doc__)
        return 2
    exe = Exe(sys.argv[2] if len(sys.argv) > 2 else EXE_PADRAO)
    f = {"gerar": gerar, "conferir": conferir, "autoteste": autoteste}[sys.argv[1]]
    return 0 if f(exe) else 1


if __name__ == "__main__":
    sys.exit(main())
