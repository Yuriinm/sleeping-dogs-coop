"""Testes do instalador do sdcoop (sem abrir o jogo).

Uso (na pasta "sleeping dogs coop"):
    python -I testes/instalador_testes.py gerador      o sdcoop_gerar.exe (C++) gera os mesmos bytes que os scripts Python
    python -I testes/instalador_testes.py instalador   compila o instalador e instala/desinstala numa pasta falsa do jogo
    python -I testes/instalador_testes.py tudo

So le a instalacao do dono (UI.bix/UI.big/sdhdship.exe). Tudo que e escrito fica em testes/resultados/instalador
e teste_copias/instalador. No fim imprime "RESULTADO DO INSTALADOR: PASSOU" ou "FALHOU".
"""
import hashlib
import os
import shutil
import subprocess
import time
import sys
from pathlib import Path

AQUI = Path(__file__).resolve().parent
RAIZ = AQUI.parent
JOGO = Path(r"C:\Program Files (x86)\Steam\steamapps\common\SleepingDogsDefinitiveEdition")
SWF_FONTES = Path(os.environ.get("SDCOOP_SWF_FONTES", r"extraido\FontsEnglish.swf"))   # SWF tirado do UI.big da sua copia
SAIDA = AQUI / "resultados" / "instalador"
GERADOR = RAIZ / "build" / "sdcoop_gerar.exe"
DLL = RAIZ / "build" / "dinput8.dll"
FALHAS = []


def ok(cond, msg):
    print(("  ok    " if cond else "  FALHA ") + msg)
    if not cond:
        FALHAS.append(msg)
    return cond


def limpar(p):
    p = Path(p)
    if p.exists():
        shutil.rmtree(p)
    p.mkdir(parents=True)
    return p


def arquivos(p):
    p = Path(p)
    return {f.name: f.read_bytes() for f in sorted(p.iterdir()) if f.is_file()} if p.is_dir() else {}


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest()


def rodar_gerador(jogo, saida, quebra=None):
    env = dict(os.environ)
    env.pop("SDCOOP_GERAR_QUEBRA", None)
    if quebra:
        env["SDCOOP_GERAR_QUEBRA"] = quebra
    r = subprocess.run([str(GERADOR), str(jogo), str(saida)], capture_output=True, text=True, env=env)
    return r.returncode, r.stdout


# ------------------------------------------------------------------ gerador
def referencia_python():
    """Saida dos scripts Python (a referencia): build/ui e build/fontes recriados em testes/resultados."""
    ref = limpar(SAIDA / "py")
    py = sys.executable
    r1 = subprocess.run([py, "-I", str(RAIZ / "tools" / "graficos_do_jogo.py"), str(JOGO), str(ref / "sdcoop_ui")],
                        capture_output=True, text=True)
    r2 = subprocess.run([py, "-I", str(RAIZ / "tools" / "fontes_do_jogo.py"), str(SWF_FONTES), str(ref / "sdcoop_fontes")],
                        capture_output=True, text=True)
    if r1.returncode or r2.returncode:
        raise SystemExit("referencia Python falhou:\n" + r1.stderr + r2.stderr)
    return ref


def comparar(ref, out, rotulo):
    iguais = True
    for sub in ("sdcoop_ui", "sdcoop_fontes"):
        a, b = arquivos(ref / sub), arquivos(out / sub)
        if set(a) != set(b):
            print("    %s/%s: nomes diferentes: falta %s, sobra %s" % (rotulo, sub, sorted(set(a) - set(b))[:5], sorted(set(b) - set(a))[:5]))
            iguais = False
            continue
        dif = [n for n in a if a[n] != b[n]]
        if dif:
            print("    %s/%s: %d arquivos diferentes (ex.: %s)" % (rotulo, sub, len(dif), dif[:3]))
            iguais = False
    return iguais


def t_gerador():
    print("[gerador]")
    if not ok(GERADOR.is_file(), "build/sdcoop_gerar.exe existe (rode build.ps1)"):
        return
    ref = referencia_python()
    nui, nf = len(arquivos(ref / "sdcoop_ui")), len(arquivos(ref / "sdcoop_fontes"))
    ok(nui == 67 and nf == 3, "referencia Python: 67 texturas e 3 fontes (deu %d e %d)" % (nui, nf))

    out = limpar(SAIDA / "cpp")
    cod, txt = rodar_gerador(JOGO, out)
    ok(cod == 0, "gerador termina com 0 (deu %d)" % cod)
    ok(comparar(ref, out, "cpp"), "C++ igual ao Python, byte a byte (texturas e fontes)")
    ok((out / "sdcoop_gerar.log").is_file() and "OK" in (out / "sdcoop_gerar.log").read_text(), "gerador escreve sdcoop_gerar.log com OK")

    # de novo por cima (reinstalar): mesma saida
    cod, _ = rodar_gerador(JOGO, out)
    ok(cod == 0 and comparar(ref, out, "cpp2"), "rodar de novo por cima da mesma pasta da o mesmo resultado")

    vazia = limpar(SAIDA / "pasta_sem_jogo")
    cod, txt = rodar_gerador(vazia, SAIDA / "saida_sem_jogo")
    ok(cod == 3, "pasta sem UI.bix/UI.big: codigo 3 (deu %d)" % cod)
    ok(not (SAIDA / "saida_sem_jogo" / "sdcoop_ui").exists(), "pasta sem jogo: nao cria sdcoop_ui")

    r = subprocess.run([str(GERADOR)], capture_output=True, text=True)
    ok(r.returncode == 2, "sem argumentos: codigo 2 (deu %d)" % r.returncode)

    # gemeos mutantes: cada quebra tem que ser pega pela comparacao
    for quebra in ("tinta", "fonte"):
        m = limpar(SAIDA / ("mut_" + quebra))
        cod, _ = rodar_gerador(JOGO, m, quebra)
        pegou = cod != 0 or not comparar(ref, m, "mutante " + quebra)
        ok(pegou, "mutante '%s' e pego (saida diferente do Python)" % quebra)


def main():
    modo = sys.argv[1] if len(sys.argv) > 1 else "tudo"
    if modo not in ("gerador", "instalador", "tudo"):
        raise SystemExit(__doc__)
    if modo in ("gerador", "tudo"):
        t_gerador()
    if modo in ("instalador", "tudo"):
        t_instalador()
    print()
    print("RESULTADO DO INSTALADOR: %s" % ("PASSOU" if not FALHAS else "FALHOU (%d)" % len(FALHAS)))
    return 1 if FALHAS else 0


# ------------------------------------------------------------------ instalador
COPIAS = RAIZ / "teste_copias" / "instalador"
OUTRO_MOD = b"dinput8 de outro mod (teste)"
MOD_ANTIGO = b"dinput8 do sdcoop instalado a mao (teste)"


def iscc():
    for p in (Path(os.environ.get("ProgramFiles(x86)", "")) / "Inno Setup 6" / "ISCC.exe",
              Path(os.environ.get("ProgramFiles", "")) / "Inno Setup 6" / "ISCC.exe",
              Path(os.environ.get("LOCALAPPDATA", "")) / "Programs" / "Inno Setup 6" / "ISCC.exe"):
        if p.is_file():
            return p
    return None


def versao():
    for linha in (RAIZ / "src" / "common.h").read_text().splitlines():
        if "SDCOOP_VERSION" in linha:
            return linha.split('"')[1]
    raise SystemExit("SDCOOP_VERSION nao achado")


def compilar(quebra=None):
    """Instalador normal (pelo criar_instalador.ps1) ou um mutante (ISCC com /DQUEBRA_<x>)."""
    if quebra is None:
        r = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                            str(RAIZ / "instalador" / "criar_instalador.ps1")], capture_output=True, text=True)
        exe = RAIZ / "build" / "instalador" / ("SleepingDogsCoop_Instalador_v%s.exe" % versao())
        return exe if r.returncode == 0 and exe.is_file() else None
    nome = "mutante_" + quebra
    r = subprocess.run([str(iscc()), "/Q", "/DAppVersao=0.0.0", "/DQUEBRA_" + quebra.upper(), "/F" + nome,
                        "/O" + str(SAIDA), str(RAIZ / "instalador" / "sdcoop.iss")], capture_output=True, text=True)
    exe = SAIDA / (nome + ".exe")
    return exe if r.returncode == 0 and exe.is_file() else None


def ligar(origem, destino):
    """Hard link para os arquivos grandes do jogo (so leitura); copia se nao der."""
    try:
        os.link(origem, destino)
    except OSError:
        shutil.copy2(origem, destino)


def pasta_do_jogo(p, dll=None, ini=False):
    p = limpar(p)
    for n in ("sdhdship.exe", "UI.bix", "UI.big"):
        ligar(JOGO / n, p / n)
    if dll is not None:
        (p / "dinput8.dll").write_bytes(dll)
    if ini:
        (p / "sdcoop.ini").write_text("[sdcoop]\nnome=Teste\n")
    return p


def steam_falsa(raiz, formato_antigo=False):
    """Steam falsa: a pasta da Steam aponta para outra biblioteca, onde esta o jogo (appmanifest_307690.acf)."""
    raiz = limpar(raiz)
    steam, bib = raiz / "Steam", raiz / "Biblioteca D"
    (steam / "steamapps").mkdir(parents=True)
    (bib / "steamapps" / "common").mkdir(parents=True)
    caminho = str(bib).replace("\\", "\\\\")
    if formato_antigo:
        vdf = '"LibraryFolders"\n{\n\t"TimeNextStatsReport"\t\t"1"\n\t"1"\t\t"%s"\n}\n' % caminho
    else:
        vdf = ('"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"%s"\n\t\t"label"\t\t""\n\t}\n'
               '\t"1"\n\t{\n\t\t"path"\t\t"%s"\n\t\t"apps"\n\t\t{\n\t\t\t"307690"\t\t"123"\n\t\t}\n\t}\n}\n'
               % (str(steam).replace("\\", "\\\\"), caminho))
    (steam / "steamapps" / "libraryfolders.vdf").write_text(vdf)
    (bib / "steamapps" / "appmanifest_307690.acf").write_text(
        '"AppState"\n{\n\t"appid"\t\t"307690"\n\t"name"\t\t"Sleeping Dogs: Definitive Edition"\n'
        '\t"installdir"\t\t"SleepingDogsDefinitiveEdition"\n}\n')
    jogo = pasta_do_jogo(bib / "steamapps" / "common" / "SleepingDogsDefinitiveEdition", dll=OUTRO_MOD)
    return steam, jogo


def instalar(exe, log, steam=None, pasta=None):
    args = [str(exe), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/CURRENTUSER", "/MERGETASKS=!firewall",
            "/LOG=" + str(log)]
    if steam is not None:
        args.append("/SDCOOP_STEAM=" + str(steam))
    if pasta is not None:
        args.append("/DIR=" + str(pasta))
    proc = subprocess.Popen(args)
    try:
        return proc.wait(timeout=120)
    except subprocess.TimeoutExpired:  # instalador parado esperando alguem: e falha, e o processo e nosso
        subprocess.run(["taskkill", "/PID", str(proc.pid), "/T", "/F"], capture_output=True)
        return -999


def desinstalar(jogo):
    unins = jogo / "sdcoop_instalador" / "unins000.exe"
    if not unins.is_file():
        return None
    cod = subprocess.run([str(unins), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART"], timeout=300).returncode
    for _ in range(120):  # o desinstalador termina numa copia dele em %TEMP%
        if not unins.exists():
            break
        time.sleep(0.5)
    time.sleep(1)
    return cod


def jogo_aberto():
    r = subprocess.run(["tasklist", "/FI", "IMAGENAME eq sdhdship.exe", "/NH"], capture_output=True, text=True)
    return "sdhdship.exe" in r.stdout.lower()


def instalado_certo(jogo, rotulo):
    ref = SAIDA / "py"
    good = ok((jogo / "dinput8.dll").is_file() and sha(jogo / "dinput8.dll") == sha(DLL), rotulo + ": dinput8.dll igual ao build")
    good &= ok(len(arquivos(jogo / "sdcoop_ui")) == 67, rotulo + ": 67 texturas em sdcoop_ui")
    good &= ok(len(arquivos(jogo / "sdcoop_fontes")) == 3, rotulo + ": 3 fontes em sdcoop_fontes")
    if ref.is_dir():
        good &= ok(comparar(ref, jogo, rotulo), rotulo + ": texturas e fontes iguais as do Python")
    good &= ok((jogo / "sdcoop_instalador" / "unins000.exe").is_file(), rotulo + ": desinstalador em sdcoop_instalador")
    return good


def desinstalado_certo(jogo, rotulo, dll_esperada):
    sobras = [n for n in ("sdcoop_ui", "sdcoop_fontes", "sdcoop_instalador", "sdcoop.ini", "sdcoop_gerar.log",
                          "dinput8.dll.antes_sdcoop") if (jogo / n).exists()]
    ok(not sobras, rotulo + ": nao sobra nada do mod (sobrou %s)" % sobras)
    atual = (jogo / "dinput8.dll").read_bytes() if (jogo / "dinput8.dll").is_file() else None
    ok(atual == dll_esperada, rotulo + ": dinput8.dll depois de desinstalar = %s" %
       ("o do outro mod" if dll_esperada == OUTRO_MOD else "nenhum"))
    ok(all((jogo / n).is_file() for n in ("sdhdship.exe", "UI.bix", "UI.big")), rotulo + ": arquivos do jogo continuam la")


def t_instalador():
    print("[instalador]")
    if jogo_aberto():
        ok(False, "feche o jogo (sdhdship.exe) antes deste teste")
        return
    if not ok(iscc() is not None, "Inno Setup 6 instalado"):
        return
    if not (SAIDA / "py").is_dir():
        referencia_python()
    dono_antes = sha(JOGO / "dinput8.dll") if (JOGO / "dinput8.dll").is_file() else None
    exe = compilar()
    if not ok(exe is not None, "criar_instalador.ps1 gera o instalador"):
        return
    SAIDA.mkdir(parents=True, exist_ok=True)

    # 1) acha o jogo sozinho numa biblioteca da Steam que nao e a pasta da Steam
    steam, jogo = steam_falsa(COPIAS / "steam_nova")
    cod = instalar(exe, SAIDA / "inst_steam.log", steam=steam)
    ok(cod == 0, "steam: instalacao silenciosa termina com 0 (deu %d)" % cod)
    log = (SAIDA / "inst_steam.log").read_text(errors="replace") if (SAIDA / "inst_steam.log").is_file() else ""
    ok("Jogo achado na Steam: " + str(jogo) in log, "steam: achou o jogo pela libraryfolders.vdf + appmanifest")
    instalado_certo(jogo, "steam")
    ok((jogo / "dinput8.dll.antes_sdcoop").is_file() and (jogo / "dinput8.dll.antes_sdcoop").read_bytes() == OUTRO_MOD,
       "steam: dinput8.dll de outro mod guardado como dinput8.dll.antes_sdcoop")

    # 2) instalar de novo por cima (atualizar): nao perde o backup do outro mod
    cod = instalar(exe, SAIDA / "inst_denovo.log", pasta=jogo)
    ok(cod == 0, "de novo: reinstalar por cima termina com 0 (deu %d)" % cod)
    ok((jogo / "dinput8.dll.antes_sdcoop").is_file() and (jogo / "dinput8.dll.antes_sdcoop").read_bytes() == OUTRO_MOD,
       "de novo: o backup do outro mod continua o mesmo")
    instalado_certo(jogo, "de novo")

    # 3) desinstalar: devolve o dinput8.dll do outro mod e nao deixa nada
    cod = desinstalar(jogo)
    ok(cod == 0, "desinstalar termina com 0 (deu %s)" % cod)
    desinstalado_certo(jogo, "desinstalar", OUTRO_MOD)

    # 4) libraryfolders.vdf no formato antigo ("1" "D:\\...")
    steam2, jogo2 = steam_falsa(COPIAS / "steam_antiga", formato_antigo=True)
    cod = instalar(exe, SAIDA / "inst_antiga.log", steam=steam2)
    ok(cod == 0 and (jogo2 / "sdcoop_instalador").is_dir(), "steam antiga: acha o jogo com o vdf no formato antigo")
    desinstalar(jogo2)

    # 5) fora da Steam (pasta escolhida a mao), com o mod ja instalado a mao antes: nao faz backup do dll do mod
    manual = pasta_do_jogo(COPIAS / "fora_da_steam", dll=MOD_ANTIGO, ini=True)
    cod = instalar(exe, SAIDA / "inst_manual.log", steam=COPIAS / "sem_steam", pasta=manual)
    ok(cod == 0, "fora da steam: instala numa pasta qualquer com o jogo (deu %d)" % cod)
    instalado_certo(manual, "fora da steam")
    ok(not (manual / "dinput8.dll.antes_sdcoop").exists(), "fora da steam: dll de mod antigo nao vira backup")
    desinstalar(manual)
    desinstalado_certo(manual, "fora da steam", None)

    # 6) pasta sem o jogo: nao instala
    vazia = limpar(COPIAS / "sem_jogo")
    cod = instalar(exe, SAIDA / "inst_vazia.log", steam=COPIAS / "sem_steam", pasta=vazia)
    ok(cod != 0 and not (vazia / "dinput8.dll").exists(), "pasta sem o jogo: recusa e nao copia nada (codigo %d)" % cod)

    ok(dono_antes == (sha(JOGO / "dinput8.dll") if (JOGO / "dinput8.dll").is_file() else None),
       "a instalacao do dono nao foi tocada")

    # gemeos mutantes: cada quebra tem que ser pega
    for quebra, caso in (("steam", "acha o jogo na biblioteca da Steam"), ("backup", "guarda o dinput8.dll de outro mod")):
        m = compilar(quebra)
        if not ok(m is not None, "mutante '%s' compila" % quebra):
            continue
        st, jg = steam_falsa(COPIAS / ("mut_" + quebra))
        instalar(m, SAIDA / ("inst_mut_%s.log" % quebra), steam=st)
        if quebra == "steam":
            pegou = not (jg / "sdcoop_instalador").is_dir()
        else:
            pegou = not ((jg / "dinput8.dll.antes_sdcoop").is_file() and
                         (jg / "dinput8.dll.antes_sdcoop").read_bytes() == OUTRO_MOD)
        ok(pegou, "mutante '%s' e pego (%s falha)" % (quebra, caso))
        desinstalar(jg)


if __name__ == "__main__":
    sys.exit(main())
