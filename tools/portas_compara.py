"""Compara o 'portas testar' entre as duas copias do jogo.

Le o log de quem rodou o teste e o log do amigo e mostra, porta por porta, se ela abriu nos dois jogos.
Tambem resume o atraso (rede e ate aplicar) das portas que chegaram.

Uso:  python -I tools/portas_compara.py [pasta_do_jogo]
(padrao: a pasta da Steam)
"""
import os
import re
import sys

AQUI = os.path.dirname(os.path.abspath(__file__))
PASTA = sys.argv[1] if len(sys.argv) > 1 else r"C:\Program Files (x86)\Steam\steamapps\common\SleepingDogsDefinitiveEdition"

R_TESTE = re.compile(r"\[obj\] teste geral (\d+)/(\d+): porta ([0-9A-F]{8}) (?:\(([\d.]+) m\) )?(.*)")
R_AMIGO = re.compile(r"\[obj\] porta ([0-9A-F]{8}): (abrir \(\w+\)|fechar) \(do amigo(?:; rede (-?\d+) ms)?(?:, )?(?:ate aplicar (-?\d+) ms)?")
R_NAO = re.compile(r"\[obj\] porta ([0-9A-F]{8}) \((.*?)\) nao esta carregada aqui")
R_JA = re.compile(r"\[obj\] porta ([0-9A-F]{8}) ja esta (aberta|fechada)")
R_SEM = re.compile(r"\[obj\] porta ([0-9A-F]{8}): sem animacao/arvore")


def ler(nome):
    p = os.path.join(PASTA, nome)
    if not os.path.exists(p):
        return []
    with open(p, encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()


def ultima_rodada(linhas):
    """Linhas a partir do ultimo 'teste geral: N portas'."""
    ini = None
    for i, l in enumerate(linhas):
        if "[obj] teste geral:" in l and "portas fechadas" in l:
            ini = i
    return linhas[ini:] if ini is not None else []


def main():
    logs = {"sdcoop.log": ler("sdcoop.log"), "sdcoop_2.log": ler("sdcoop_2.log")}
    quem = None
    for nome, linhas in logs.items():
        if ultima_rodada(linhas):
            quem = nome
    if not quem:
        print("Nenhum 'portas testar' achado nos logs.")
        return 1
    amigo = "sdcoop_2.log" if quem == "sdcoop.log" else "sdcoop.log"
    testadas = []
    for l in ultima_rodada(logs[quem]):
        m = R_TESTE.search(l)
        if m:
            testadas.append((m.group(3), m.group(4) or "", m.group(5)))
    res = {}
    atrasos = []
    for l in logs[amigo]:
        for rx, tipo in ((R_AMIGO, "abriu"), (R_NAO, "nao carregada"), (R_JA, "ja estava"), (R_SEM, "sem animacao")):
            m = rx.search(l)
            if m:
                nome = m.group(1)
                if tipo == "abriu" and m.group(2) == "fechar":
                    continue
                res.setdefault(nome, tipo)
                if tipo == "abriu" and m.group(3) is not None:
                    atrasos.append((int(m.group(3)), int(m.group(4) or 0)))
    print(f"Teste rodado em {quem}; amigo: {amigo}. {len(testadas)} portas.\n")
    cont = {}
    for nome, dist, txt in testadas:
        aqui = "FALHOU" if "FALHOU" in txt else "abriu"
        la = res.get(nome, "NAO CHEGOU") if aqui == "abriu" else "-"
        cont[la] = cont.get(la, 0) + 1
        print(f"  {nome}  {dist:>5} m   aqui: {aqui:6}  no amigo: {la}")
    print("\nResumo no amigo:", ", ".join(f"{k}: {v}" for k, v in sorted(cont.items())))
    if atrasos:
        rede = sorted(a for a, _ in atrasos)
        ap = sorted(b for _, b in atrasos)
        print(f"Atraso: rede mediana {rede[len(rede)//2]} ms (max {rede[-1]}), ate aplicar mediana {ap[len(ap)//2]} ms (max {ap[-1]}).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
