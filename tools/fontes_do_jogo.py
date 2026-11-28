"""Fontes do jogo para o painel CO-OP MODE: converte as DefineFont3 do FontsEnglish (GFx do Scaleform,
dentro do UI.big do jogo do usuario) em .ttf (glyf, curvas quadraticas). O mod nao distribui a fonte:
este script gera os arquivos a partir do jogo instalado de quem roda.

Uso: python -I tools/fontes_do_jogo.py FontsEnglish.swf build/fontes
(o preparo das copias de teste copia build/fontes para <copia>/sdcoop_fontes)
As curvas do SWF ja sao quadraticas (iguais as do TrueType): a conversao so muda o eixo y, a escala
(EM 1024 * 20 twips -> 1024) e acerta o sentido dos contornos (fora horario, buracos anti-horario).
"""
import sys, os, struct, zlib

def ler_swf(caminho):
    d = open(caminho, 'rb').read()
    if d[:3] in (b'CFX', b'CWS'):
        d = d[:8] + zlib.decompress(d[8:])
    return d

class Bits:
    def __init__(s, d, p): s.d, s.p, s.b = d, p, 0
    def ub(s, n):
        v = 0
        for _ in range(n):
            v = (v << 1) | ((s.d[s.p] >> (7 - s.b)) & 1)
            s.b += 1
            if s.b == 8: s.b, s.p = 0, s.p + 1
        return v
    def sb(s, n):
        v = s.ub(n)
        if n and v & (1 << (n - 1)): v -= 1 << n
        return v
    def alinhar(s):
        if s.b: s.b, s.p = 0, s.p + 1

def tags(d):
    b = Bits(d, 8)
    n = b.ub(5); [b.sb(n) for _ in range(4)]; b.alinhar()
    p = b.p + 4
    while p < len(d):
        cl, = struct.unpack_from('<H', d, p); p += 2
        t, ln = cl >> 6, cl & 0x3F
        if ln == 0x3F:
            ln, = struct.unpack_from('<I', d, p); p += 4
        yield t, d[p:p + ln]
        p += ln
        if t == 0: break

def ler_forma(d, p):
    """SHAPE de glifo -> lista de contornos; cada contorno = lista de (x, y, on_curve) em twips."""
    b = Bits(d, p)
    nf, nl = b.ub(4), b.ub(4)
    contornos, atual, x, y = [], None, 0, 0
    while True:
        if b.ub(1) == 0:
            flags = b.ub(5)
            if flags == 0: break
            if flags & 1:
                n = b.ub(5); x, y = b.sb(n), b.sb(n)
                atual = [(x, y, True)]; contornos.append(atual)
            if flags & 2: b.ub(nf)
            if flags & 4: b.ub(nf)
            if flags & 8: b.ub(nl)
            if flags & 16: raise ValueError('NewStyles num glifo')
        else:
            reta = b.ub(1)
            n = b.ub(4) + 2
            if atual is None:
                atual = [(x, y, True)]; contornos.append(atual)
            if reta:
                if b.ub(1):
                    x += b.sb(n); y += b.sb(n)
                elif b.ub(1):
                    y += b.sb(n)
                else:
                    x += b.sb(n)
                atual.append((x, y, True))
            else:
                cx, cy = x + b.sb(n), y + b.sb(n)
                x, y = cx + b.sb(n), cy + b.sb(n)
                atual.append((cx, cy, False)); atual.append((x, y, True))
    return contornos

def ler_fontes(d):
    out = []
    for t, c in tags(d):
        if t != 75 and t != 48: continue
        fid, flags, lang, nl = struct.unpack_from('<HBBB', c, 0)
        nome = c[5:5 + nl].rstrip(b'\0').decode('latin1')
        p = 5 + nl
        ng, = struct.unpack_from('<H', c, p); p += 2
        largo = flags & 0x08
        base = p
        fmt = '<I' if largo else '<H'
        tam = 4 if largo else 2
        offs = [struct.unpack_from(fmt, c, base + i * tam)[0] for i in range(ng)]
        code_off, = struct.unpack_from(fmt, c, base + ng * tam)
        formas = [ler_forma(c, base + o) for o in offs]
        p = base + code_off
        codigos = [struct.unpack_from('<H', c, p + 2 * i)[0] for i in range(ng)]
        p += 2 * ng
        asc, desc, lead = struct.unpack_from('<HHh', c, p); p += 6
        avancos = [struct.unpack_from('<h', c, p + 2 * i)[0] for i in range(ng)]
        out.append(dict(nome=nome, bold=bool(flags & 1), italico=bool(flags & 2), formas=formas, codigos=codigos,
                        asc=asc, desc=desc, lead=lead, avancos=avancos, escala=20 if t == 75 else 1))
    return out

# ---------------------------------------------------------------- geometria
def area(pts):
    a = 0
    for i in range(len(pts)):
        x1, y1 = pts[i][:2]; x2, y2 = pts[(i + 1) % len(pts)][:2]
        a += x1 * y2 - x2 * y1
    return a / 2

def dentro(px, py, pts):
    r = False
    for i in range(len(pts)):
        x1, y1 = pts[i][:2]; x2, y2 = pts[i - 1][:2]
        if (y1 > py) != (y2 > py) and px < (x2 - x1) * (py - y1) / (y2 - y1) + x1:
            r = not r
    return r

def glifo_ttf(contornos, esc):
    cs = []
    for c in contornos:
        pts = [(round(x / esc), -round(y / esc), on) for x, y, on in c]
        if len(pts) > 1 and pts[0][:2] == pts[-1][:2] and pts[-1][2]:
            pts = pts[:-1]
        if len(pts) >= 2:
            cs.append(pts)
    # profundidade: fora (par) horario no y para cima = area negativa
    for i, c in enumerate(cs):
        on = [p for p in c if p[2]] or c
        px, py = on[0][0] + 0.25, on[0][1] + 0.25
        prof = sum(1 for j, o in enumerate(cs) if j != i and dentro(px, py, o))
        quer_horario = prof % 2 == 0
        if (area(c) < 0) != quer_horario:
            c.reverse()
            # depois de inverter, manter um ponto on-curve no inicio
        while not c[0][2]:
            c.append(c.pop(0))
        cs[i] = c
    if not cs:
        return b'', (0, 0, 0, 0), 0, 0
    xs = [p[0] for c in cs for p in c]; ys = [p[1] for c in cs for p in c]
    bb = (min(xs), min(ys), max(xs), max(ys))
    out = struct.pack('>hhhhh', len(cs), *bb)
    fim, n = [], 0
    for c in cs:
        n += len(c); fim.append(n - 1)
    out += b''.join(struct.pack('>H', e) for e in fim)
    out += struct.pack('>H', 0)
    todos = [p for c in cs for p in c]
    out += bytes(1 if p[2] else 0 for p in todos)
    px = py = 0
    xb, yb = b'', b''
    for x, y, _ in todos:
        xb += struct.pack('>h', x - px); yb += struct.pack('>h', y - py); px, py = x, y
    out += xb + yb
    if len(out) % 4: out += b'\0' * (4 - len(out) % 4)
    return out, bb, len(todos), len(cs)

# ---------------------------------------------------------------- ttf
def soma(b):
    b = b + b'\0' * (-len(b) % 4)
    return sum(struct.unpack('>%dI' % (len(b) // 4), b)) & 0xFFFFFFFF

def cmap4(mapa):
    codigos = sorted(c for c in mapa if c < 0xFFFF)
    segs = [(c, c, (mapa[c] - c) & 0xFFFF) for c in codigos] + [(0xFFFF, 0xFFFF, 1)]
    n = len(segs)
    busca = 1
    while busca * 2 <= n: busca *= 2
    corpo = struct.pack('>HHHH', n * 2, busca * 2, busca.bit_length() - 1, n * 2 - busca * 2)
    corpo += b''.join(struct.pack('>H', s[1]) for s in segs) + b'\0\0'
    corpo += b''.join(struct.pack('>H', s[0]) for s in segs)
    corpo += b''.join(struct.pack('>H', s[2]) for s in segs)
    corpo += b'\0\0' * n
    sub = struct.pack('>HHH', 4, 14 + len(corpo), 0) + corpo
    return struct.pack('>HHHHI', 0, 1, 3, 1, 12) + sub

def nome_tab(familia):
    regs = [(1, familia), (2, 'Regular'), (4, familia), (6, familia.replace(' ', ''))]
    strs, recs, off = b'', b'', 0
    for nid, s in regs:
        e = s.encode('utf-16-be')
        recs += struct.pack('>HHHHHH', 3, 1, 0x409, nid, len(e), off)
        strs += e; off += len(e)
    return struct.pack('>HHH', 0, len(regs), 6 + 12 * len(regs)) + recs + strs

def escrever_ttf(f, caminho):
    esc = f['escala']
    glifos = [(b'', (0, 0, 0, 0), 0, 0)] + [glifo_ttf(c, esc) for c in f['formas']]
    avanc = [round(f['asc'] / esc / 2)] + [round(a / esc) for a in f['avancos']]
    glyf, loca = b'', [0]
    for g in glifos:
        glyf += g[0]; loca.append(len(glyf))
    bbs = [g[1] for g in glifos if g[0]]
    xmin = min(b[0] for b in bbs); ymin = min(b[1] for b in bbs); xmax = max(b[2] for b in bbs); ymax = max(b[3] for b in bbs)
    ng = len(glifos)
    asc, desc = round(f['asc'] / esc), round(f['desc'] / esc)
    mapa = {c: i + 1 for i, c in enumerate(f['codigos'])}
    tab = {}
    tab[b'head'] = struct.pack('>IIIIHHqqhhhhHHhhh', 0x00010000, 0x00010000, 0, 0x5F0F3CF5, 0x000B, 1024, 0, 0,
                               xmin, ymin, xmax, ymax, (1 if f['bold'] else 0) | (2 if f['italico'] else 0), 8, 2, 1, 0)
    tab[b'hhea'] = struct.pack('>IhhhHhhhhhhhhhhhH', 0x00010000, asc, -desc, round(f['lead'] / esc), max(avanc),
                               min(b[0] for b in bbs), 0, xmax, 1, 0, 0, 0, 0, 0, 0, 0, ng)
    tab[b'maxp'] = struct.pack('>IHHHHHHHHHHHHHH', 0x00010000, ng, max(g[2] for g in glifos), max(g[3] for g in glifos),
                               0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0)
    tab[b'hmtx'] = b''.join(struct.pack('>Hh', avanc[i], glifos[i][1][0]) for i in range(ng))
    tab[b'loca'] = b''.join(struct.pack('>I', o) for o in loca)
    tab[b'glyf'] = glyf
    tab[b'cmap'] = cmap4(mapa)
    tab[b'name'] = nome_tab(f['nome'])
    tab[b'post'] = struct.pack('>IIhhIIIII', 0x00030000, 0, -100, 50, 0, 0, 0, 0, 0)
    nomes = sorted(tab)
    nt = len(nomes)
    busca = 1
    while busca * 2 <= nt: busca *= 2
    cab = struct.pack('>IHHHH', 0x00010000, nt, busca * 16, busca.bit_length() - 1, nt * 16 - busca * 16)
    off = 12 + 16 * nt
    dir_, dados = b'', b''
    pos_head = None
    for n in nomes:
        b = tab[n]
        if n == b'head': pos_head = off + len(dados)
        dir_ += struct.pack('>4sIII', n, soma(b), off + len(dados), len(b))
        dados += b + b'\0' * (-len(b) % 4)
    arq = bytearray(cab + dir_ + dados)
    ajuste = (0xB1B0AFBA - soma(bytes(arq))) & 0xFFFFFFFF
    struct.pack_into('>I', arq, pos_head + 8, ajuste)
    open(caminho, 'wb').write(arq)

if __name__ == '__main__':
    d = ler_swf(sys.argv[1])
    os.makedirs(sys.argv[2], exist_ok=True)
    for f in ler_fontes(d):
        nome = f['nome'].replace(' ', '') + '.ttf'
        escrever_ttf(f, os.path.join(sys.argv[2], nome))
        cs = [c for c in f['codigos']]
        print('%s: %d glifos, asc %d desc %d, A-Z %s, a-z %s' % (nome, len(cs), f['asc'], f['desc'],
              all(ord(ch) in cs for ch in 'ABCDEFGHIJKLMNOPQRSTUVWXYZ'), all(ord(ch) in cs for ch in 'abcdefghijklmnopqrstuvwxyz')))
