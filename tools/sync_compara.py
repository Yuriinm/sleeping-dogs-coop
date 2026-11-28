"""Compara as fotos do sync das duas copias (sdcoop_sync_1.csv = host, sdcoop_sync_2.csv = convidado).

Uso:  python -I tools/sync_compara.py [pasta_do_jogo] [--desde SEGUNDOS]

Mesmo metodo do flight recorder do coop-anything: as duas copias gravam o estado no mesmo relogio
(GetTickCount do PC); aqui cada boneco do convidado e comparado com o NPC do host no instante
"agora - 120 ms" (o atraso da interpolacao), e o primeiro ponto de divergencia e mostrado.
Linhas: P jogador, A amigo, L pedestres ativos deste jogo,
N (host) uid x y z enviado, B (convidado) slot uid estado rx ry rz bx by bz idade_ms com_pose.
"""
import bisect, math, os, sys
from collections import defaultdict

ATRASO = 120          # ms, igual ao kAtrasoMs do npc.cpp
LIMITE = 1.0          # metros: acima disso conta como fora de sincronia
ESTADOS = {0: 'livre', 1: 'carregando', 2: 'vivo', 3: 'falhou'}


def ler(path, desde=None):
    linhas = []
    with open(path, encoding='utf-8', errors='replace') as f:
        for l in f:
            p = l.strip().split(';')
            if len(p) < 2 or not p[0].isdigit():
                continue
            linhas.append((int(p[0]), p[1], p[2:]))
    if desde is not None and linhas:
        fim = linhas[-1][0]
        linhas = [x for x in linhas if x[0] >= fim - desde * 1000]
    return linhas


def main():
    args = [a for a in sys.argv[1:]]
    desde = None
    if '--desde' in args:
        i = args.index('--desde'); desde = float(args[i + 1]); del args[i:i + 2]
    pasta = args[0] if args else r'C:\Program Files (x86)\Steam\steamapps\common\SleepingDogsDefinitiveEdition'
    h = ler(os.path.join(pasta, 'sdcoop_sync_1.csv'), desde)
    c = ler(os.path.join(pasta, 'sdcoop_sync_2.csv'), desde)
    if not h or not c:
        print('faltam fotos: host %d linhas, convidado %d linhas' % (len(h), len(c))); return

    # Host: trilha de cada NPC (tempo -> posicao) e o que foi enviado.
    trilha = defaultdict(list)
    enviados = defaultdict(set)
    for t, k, v in h:
        if k == 'N':
            trilha[v[0]].append((t, float(v[1]), float(v[2]), float(v[3])))
            if v[4] == '1':
                enviados[t].add(v[0])
    def pos_host(uid, t):
        tr = trilha.get(uid)
        if not tr:
            return None
        ts = [x[0] for x in tr]
        i = bisect.bisect_left(ts, t)
        if i == 0 or i >= len(tr):
            j = min(max(i, 0), len(tr) - 1)
            return tr[j][1:] if abs(tr[j][0] - t) < 700 else None
        a, b = tr[i - 1], tr[i]
        k = (t - a[0]) / max(1, b[0] - a[0])
        return tuple(a[n] + (b[n] - a[n]) * k for n in (1, 2, 3))

    erros = []          # (t, uid, distancia)
    sem_boneco = 0; com_boneco = 0; total_b = 0
    primeiro = None
    pedestres_conv = [int(v[0]) for t, k, v in c if k == 'L']
    pedestres_host = [int(v[0]) for t, k, v in h if k == 'L']
    trocas = 0; ultimo_uid = {}
    for t, k, v in c:
        if k != 'B':
            continue
        slot, uid, est = int(v[0]), v[1], int(v[2])
        if ultimo_uid.get(slot) not in (None, uid):
            trocas += 1
        ultimo_uid[slot] = uid
        total_b += 1
        if est != 2:
            sem_boneco += 1; continue
        com_boneco += 1
        bx, by, bz = float(v[6]), float(v[7]), float(v[8])
        alvo = pos_host(uid, t - ATRASO)
        if alvo is None:
            continue
        d = math.dist((bx, by, bz), alvo)
        erros.append((t, uid, d, est, int(v[9]), v[10]))
        if d > LIMITE and primeiro is None:
            primeiro = (t, slot, uid, d, (bx, by, bz), alvo, int(v[9]))

    t0 = min(h[0][0], c[0][0])
    print('== fotos: host %d linhas, convidado %d linhas, %.1f s' % (len(h), len(c), (max(h[-1][0], c[-1][0]) - t0) / 1000))
    if pedestres_conv:
        print('pedestres proprios ativos no convidado: max %d, ultimo %d (deveria ser 0)' % (max(pedestres_conv), pedestres_conv[-1]))
    if pedestres_host:
        print('pedestres ativos no host: max %d, ultimo %d' % (max(pedestres_host), pedestres_host[-1]))
    n_env = [len(s) for s in enviados.values()]
    if n_env:
        print('NPCs enviados por foto: media %.1f, max %d' % (sum(n_env) / len(n_env), max(n_env)))
    print('bonecos: %d amostras vivas, %d sem boneco (carregando/livre/falhou), %d trocas de NPC num slot' % (com_boneco, sem_boneco, trocas))
    if erros:
        ds = sorted(e[2] for e in erros)
        med = ds[len(ds) // 2]; p90 = ds[int(len(ds) * 0.9)]
        fora = sum(1 for d in ds if d > LIMITE)
        print('distancia boneco x NPC do host: mediana %.2f m, 90%% %.2f m, max %.2f m; fora (> %.1f m): %d de %d (%.0f%%)'
              % (med, p90, ds[-1], LIMITE, fora, len(ds), 100.0 * fora / len(ds)))
        pior = defaultdict(float)
        for e in erros:
            pior[e[1]] = max(pior[e[1]], e[2])
        print('piores NPCs:', ', '.join('%s %.1f m' % (u, d) for u, d in sorted(pior.items(), key=lambda x: -x[1])[:6]))
    if primeiro:
        t, slot, uid, d, b, a, idade = primeiro
        print('PRIMEIRA DIVERGENCIA: %.1f s, slot %d, NPC %s, erro %.2f m (boneco %.1f %.1f %.1f, host %.1f %.1f %.1f, pacote com %d ms)'
              % ((t - t0) / 1000, slot, uid, d, *b, *a, idade))
    else:
        print('sem divergencia acima de %.1f m' % LIMITE)


if __name__ == '__main__':
    main()
