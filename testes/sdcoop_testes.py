"""Testes automaticos do sdcoop (Sleeping Dogs DE coop).

Abre duas copias de teste do jogo (pastas proprias, feitas com hard links: a instalacao de jogar nunca e
tocada), entra no mapa, conecta uma na outra e confere o que tem que estar igual nos dois jogos. Cada
teste usa a ponte de controle do mod (coopbridge, so em 127.0.0.1). No fim imprime uma linha:
    RESULTADO: PASSOU   ou   RESULTADO: FALHOU

Uso (na pasta "sleeping dogs coop"):
    python -I testes/sdcoop_testes.py autoteste            sem o jogo: avaliador + mundo falso (cada quebra tem que ser pega)
    python -I testes/sdcoop_testes.py preparar             cria/atualiza as copias de teste
    python -I testes/sdcoop_testes.py rodar [--mutantes]   abre os dois jogos e roda a suite
    python -I testes/sdcoop_testes.py rodar --so fantoche_segue,portas

Gemeos mutantes (--mutantes): depois da suite, liga cada "quebra" do mod (teste quebrar ...) e roda de novo o
teste dela. O teste tem que FALHAR; se passar, o teste nao prova nada e o resultado geral e FALHOU.
"""
import argparse
import datetime as dt
import json
import atexit
import hashlib
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

AQUI = Path(__file__).resolve().parent
RAIZ = AQUI.parent
sys.path.insert(0, str(AQUI / "vendor"))

JOGO_PADRAO = Path(r"C:\Program Files (x86)\Steam\steamapps\common\SleepingDogsDefinitiveEdition")
COPIAS = RAIZ / "teste_copias"
RESULTADOS = AQUI / "resultados"
DLL = RAIZ / "build" / "dinput8.dll"
PORTA_JOGO = 7787                 # UDP do host nos testes (nao briga com a 7777 de jogar)
PORTA_ANUNCIO = 7788              # UDP da descoberta nos testes (nao briga com a 7778 de jogar)
PORTA_PONTE = {1: 27991, 2: 27992}
REDE = ""                         # --rede <perfil>: o convidado liga o simulador de rede ruim do mod
LIMITE_COPIAR = 4 * 1024 * 1024   # arquivos menores que isso sao copiados (nao ligados)
DONO = "sdcoop-testes"


def janela_de_erro(pid):
    """Texto de uma caixa de dialogo do Windows (classe #32770) aberta pelo processo, ou None.
    Pega "o jogo parou de funcionar", assert do C runtime e MessageBox do proprio jogo."""
    if os.name != "nt":
        return None
    import ctypes
    from ctypes import wintypes
    u = ctypes.windll.user32
    achadas = []
    cb_t = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)

    def texto(h):
        n = u.GetWindowTextLengthW(h)
        b = ctypes.create_unicode_buffer(n + 1)
        u.GetWindowTextW(h, b, n + 1)
        return b.value.strip()

    def filho(h, _):
        s = texto(h)
        if s and s not in ("OK", "Cancelar", "Cancel", "&Sim", "&Nao", "&Yes", "&No"):
            achadas[-1].append(s)
        return True

    def topo(h, _):
        p = wintypes.DWORD()
        u.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value != pid or not u.IsWindowVisible(h):
            return True
        c = ctypes.create_unicode_buffer(64)
        u.GetClassNameW(h, c, 64)
        if c.value == "#32770":
            achadas.append([texto(h)])
            u.EnumChildWindows(h, cb_t(filho), 0)
        return True

    u.EnumWindows(cb_t(topo), 0)
    if not achadas:
        return None
    return " | ".join(x for x in achadas[0] if x)[:300] or "(sem texto)"


def log(msg):
    print(msg, flush=True)


def dist(a, b):
    return math.sqrt(sum((a[i] - b[i]) ** 2 for i in range(3)))


# =====================================================================================================
# Copias de teste
# =====================================================================================================
def deve_pular(rel):
    r = rel.replace("\\", "/").lower()
    nome = r.rsplit("/", 1)[-1]
    return nome.startswith("sdcoop") or nome == "dinput8.dll" or nome.endswith(".antes_do_sdcoop")


def deve_copiar(rel, tamanho):
    """Copia (em vez de hard link) tudo que o jogo pode gravar: saves, opcoes, ini e os pequenos."""
    r = rel.replace("\\", "/").lower()
    return (tamanho < LIMITE_COPIAR or r.startswith("data/hk ") or r == "data/displaysettings.xml"
            or r.endswith(".ini") or r.endswith(".xml"))


def escrever_ini(pasta, n):
    texto = ("[sdcoop]\r\ntecla_console=119\r\nnao_pausar_sem_foco=1\r\nporta=%d\r\nnome=Teste%d\r\nultimo_ip=\r\n"
             "host_automatico=0\r\nmenu_sem_pausa=1\r\nvarias_copias=1\r\naviso_crash=0\r\nponte=1\r\nponte_porta=%d\r\nporta_anuncio=%d\r\n"
             % (PORTA_JOGO, n, PORTA_PONTE[n], PORTA_ANUNCIO))
    (pasta / "sdcoop.ini").write_bytes(b"\xff\xfe" + texto.encode("utf-16-le"))


def preparar(jogo, quieto=False):
    """Cria/atualiza teste_copias/copia1 e copia2. Devolve a lista (origem, tamanho, mtime) dos hard links."""
    if not (jogo / "sdhdship.exe").is_file():
        raise SystemExit("sdhdship.exe nao encontrado em %s" % jogo)
    if jogo.drive.lower() != COPIAS.drive.lower():
        raise SystemExit("as copias de teste precisam ficar no mesmo disco do jogo (hard links)")
    if not DLL.is_file():
        raise SystemExit("compile primeiro: build.ps1 (falta %s)" % DLL)
    ligados = []
    for n in (1, 2):
        dst_raiz = COPIAS / ("copia%d" % n)
        dst_raiz.mkdir(parents=True, exist_ok=True)
        novos = copiados = 0
        for src in jogo.rglob("*"):
            if src.is_dir():
                continue
            rel = str(src.relative_to(jogo))
            if deve_pular(rel):
                continue
            st = src.stat()
            dst = dst_raiz / rel
            dst.parent.mkdir(parents=True, exist_ok=True)
            if deve_copiar(rel, st.st_size):
                # Os saves e opcoes da copia so sao trocados na primeira vez (a copia guarda o proprio progresso).
                if not dst.exists() or not rel.replace("\\", "/").lower().startswith("data/hk "):
                    shutil.copy2(src, dst)
                    copiados += 1
            else:
                if n == 1:
                    ligados.append((str(src), st.st_size, st.st_mtime_ns))
                if dst.exists():
                    if os.path.samefile(src, dst):
                        continue
                    dst.unlink()
                os.link(src, dst)
                novos += 1
        shutil.copy2(DLL, dst_raiz / "dinput8.dll")
        fontes = DLL.parent / "fontes"   # tools/fontes_do_jogo.py (fontes do proprio jogo, para o painel CO-OP MODE)
        if fontes.is_dir():
            (dst_raiz / "sdcoop_fontes").mkdir(exist_ok=True)
            for f in fontes.glob("*.ttf"):
                shutil.copy2(f, dst_raiz / "sdcoop_fontes" / f.name)
        ui = DLL.parent / "ui"   # tools/graficos_do_jogo.py (texturas do proprio jogo, para o placar do TAB)
        if ui.is_dir():
            (dst_raiz / "sdcoop_ui").mkdir(exist_ok=True)
            for f in ui.glob("*.dds"):
                shutil.copy2(f, dst_raiz / "sdcoop_ui" / f.name)
        escrever_ini(dst_raiz, n)
        if not quieto:
            log("copia%d: %d hard links novos, %d arquivos copiados, dinput8.dll e sdcoop.ini de teste." % (n, novos, copiados))
    return ligados


def conferir_integridade(ligados):
    """Os arquivos ligados nao podem mudar (seria o jogo de teste gravando na instalacao de jogar)."""
    mudou = []
    for src, tam, mt in ligados:
        try:
            st = os.stat(src)
        except OSError:
            mudou.append(src + " (sumiu)")
            continue
        if st.st_size != tam or st.st_mtime_ns != mt:
            mudou.append(src)
    return mudou


# =====================================================================================================
# Jogos (processos que este lancador abriu; nunca mexe em outro)
# =====================================================================================================
def jogos_rodando():
    """[(pid, caminho)] de todo sdhdship.exe aberto neste PC."""
    cmd = ["powershell", "-NoProfile", "-Command",
           "Get-Process -Name sdhdship -ErrorAction SilentlyContinue | ForEach-Object { \"$($_.Id)|$($_.Path)\" }"]
    try:
        out = subprocess.run(cmd, capture_output=True, text=True, timeout=30).stdout
    except Exception:
        return []
    res = []
    for linha in out.splitlines():
        if "|" in linha:
            pid, caminho = linha.split("|", 1)
            res.append((int(pid), caminho.strip()))
    return res


def gameslot(*args):
    env = dict(os.environ, GAMESLOT_DIR=str(AQUI / "local" / "gameslot"))
    p = subprocess.run([sys.executable, "-I", str(AQUI / "vendor" / "gameslot.py"), *args],
                       capture_output=True, text=True, env=env, timeout=900)
    return p.returncode, (p.stdout + p.stderr).strip()


class Jogo:
    """Uma copia de teste aberta por nos, com a ponte conectada."""

    def __init__(self, n):
        self.n = n
        self.pasta = COPIAS / ("copia%d" % n)

    def ler_ini(self, chave):
        """Valor de uma chave do sdcoop.ini da copia (UTF-16 com BOM, como o escrever_ini grava)."""
        b = (self.pasta / "sdcoop.ini").read_bytes()
        texto = b.decode("utf-16") if b[:2] in (b"\xff\xfe", b"\xfe\xff") else b.decode("mbcs", "replace")
        for linha in texto.splitlines():
            k, _, v = linha.partition("=")
            if k.strip().lower() == chave.lower():
                return v.strip()
        return None
        self.proc = None
        self.b = None

    def abrir(self):
        env = dict(os.environ, __COMPAT_LAYER="RunAsInvoker")
        self.proc = subprocess.Popen([str(self.pasta / "sdhdship.exe")], cwd=str(self.pasta), env=env)
        gameslot("register-pid", "--owner", DONO, "--pid", str(self.proc.pid))
        log("copia%d: jogo aberto (pid %d)." % (self.n, self.proc.pid))

    def conectar_ponte(self, espera_s=120):
        from bridge_client import Bridge
        self.b = Bridge.connect("tcp://127.0.0.1:%d" % PORTA_PONTE[self.n], wait_s=espera_s, timeout_s=40)
        return self.b

    def vivo(self):
        return self.proc is not None and self.proc.poll() is None

    def fechar(self):
        if self.b:
            try:
                self.b.close()
            except Exception:
                pass
        if self.vivo():
            self.proc.kill()
            try:
                self.proc.wait(20)
            except Exception:
                pass

    def problema(self):
        """None se a copia esta rodando normal; senao, o que aconteceu (fechou sozinha ou janela de erro)."""
        if not self.vivo():
            txt, _ = self.relatorio_crash()
            linhas = (txt or "").strip().splitlines()
            return "a copia %d fechou sozinha%s" % (self.n, (": " + linhas[1].strip()) if len(linhas) > 1 else "")
        d = janela_de_erro(self.proc.pid)
        if d:
            return "a copia %d mostrou uma janela de erro: %s" % (self.n, d)
        return None

    def relatorio_crash(self):
        suf = "" if self.n == 1 else "_%d" % self.n
        t = self.pasta / ("sdcoop_crash%s.txt" % suf)
        d = self.pasta / ("sdcoop_crash%s.dmp" % suf)
        txt = t.read_text(encoding="utf-8", errors="replace") if t.exists() else None
        return txt, (d.stat().st_size if d.exists() else 0)

    def netprobe_versao(self):
        """Um cliente com outra versao do protocolo (netprobe versao) entra neste host. True se o jogo recusou."""
        exe = RAIZ / "build" / "netprobe.exe"
        r = subprocess.run([str(exe), "127.0.0.1", str(PORTA_JOGO), "4", "versao"], capture_output=True, text=True, timeout=40)
        linhas = (r.stdout or "").strip().splitlines()
        return r.returncode == 0, (linhas[-1] if linhas else "sem saida (codigo %d)" % r.returncode)

    # mesma interface do jogo falso
    def exec(self, cmd):
        return self.b.exec(cmd)

    def state(self, secoes=None):
        return self.b.state(secoes)

    def eval(self, expr):
        return self.b.eval(expr)


# =====================================================================================================
# Testes. Cada um recebe (A = host, B = convidado) e devolve (ok, motivo). Mesma interface para o jogo
# de verdade e para o mundo falso. Nenhum teste "passa" sem conferir que o que ele mede aconteceu.
# =====================================================================================================
class Falhou(Exception):
    pass


def esperar(cond, limite_s, passo_s=0.25, relogio=None):
    relogio = relogio or Relogio()
    fim = relogio.agora() + limite_s
    while True:
        v = cond()
        if v is not None and v is not False:
            return True, v
        if relogio.agora() >= fim:
            return False, v
        relogio.dormir(passo_s)


class Relogio:
    def agora(self):
        return time.monotonic()

    def dormir(self, s):
        time.sleep(s)


def t_inicio(A, B, R):
    ma, mb = A.state(["mod"])["mod"], B.state(["mod"])["mod"]
    if ma["versao"] != mb["versao"]:
        return False, "versoes diferentes do mod: %s e %s" % (ma["versao"], mb["versao"])
    if not (ma["buildConhecido"] and mb["buildConhecido"]):
        return False, "exe desconhecido (enderecos fixos nao valem)"
    if ma["quebras"] or mb["quebras"]:
        return False, "alguma quebra de teste ficou ligada"
    return True, "mod %s nas duas copias, exe conhecido" % ma["versao"]


def t_no_mapa(A, B, R):
    a, b = A.eval("jogo.noMapa"), B.eval("jogo.noMapa")
    if not (a and b):
        return False, "jogador fora do mapa (host %s, convidado %s)" % (a, b)
    return True, "os dois jogadores no mapa"


def t_conexao(A, B, R):
    A.exec("host %d" % PORTA_JOGO)
    B.exec("conectar 127.0.0.1 %d" % PORTA_JOGO)
    ok, _ = esperar(lambda: A.eval("rede.conectado") and B.eval("rede.conectado"), 25, relogio=R)
    if not ok:
        return False, "nao conectou em 25 s"
    ra, rb = A.state(["rede"])["rede"], B.state(["rede"])["rede"]
    if ra["modo"] != "host" or rb["modo"] != "convidado":
        return False, "modos errados: %s / %s" % (ra["modo"], rb["modo"])
    extra = ""
    if REDE:
        B.exec("caos %s" % REDE)
        c = _caos(B)
        if not (c.get("ativo") and c.get("perfil") == REDE):
            return False, "o simulador de rede ruim nao ligou no convidado (%s)" % c
        extra = "; rede ruim '%s' ligada no convidado" % REDE
    return True, "conectados (ping %s ms)%s" % (rb.get("pingMs"), extra)


def _caos(g):
    return g.state(["caos"])["caos"]


def t_fantoche_aparece(A, B, R):
    ok, _ = esperar(lambda: A.eval("fantoche.vivo") and B.eval("fantoche.vivo"), 45, relogio=R)
    if not ok:
        fa, fb = A.state(["fantoche"])["fantoche"], B.state(["fantoche"])["fantoche"]
        return False, "fantoche nao ficou vivo em 45 s (host: %s; convidado: %s)" % (fa["status"], fb["status"])
    return True, "cada jogo mostra o boneco do outro"


DIRECOES = [(3, 0, 0), (-3, 0, 0), (0, 3, 0), (0, -3, 0)]


def _segue(quem, observador, R, rotulo):
    """quem se teleporta 3 m; o fantoche dele no observador tem que ir junto (e voltar)."""
    for d in DIRECOES:
        antes = quem.state(["jogo"])["jogo"].get("pos")
        if not antes:
            return False, "%s sem posicao" % rotulo
        quem.exec("teste mover %g %g %g" % d)
        R.dormir(0.6)
        depois = quem.state(["jogo"])["jogo"].get("pos")
        andou = dist(antes, depois) if depois else 0
        if andou < 2.0:   # teleporte falhou em silencio (parede): desfaz o pouco que andou e tenta outra direcao
            if andou > 0.5:
                quem.exec("teste mover %g %g %g" % (antes[0] - depois[0], antes[1] - depois[1], antes[2] - depois[2]))
                R.dormir(0.6)
            continue
        def perto():
            f = observador.state(["fantoche"])["fantoche"]
            return f.get("pos") and dist(f["pos"], depois) < 0.75
        ok, _ = esperar(perto, 3.0, relogio=R)
        f = observador.state(["fantoche"])["fantoche"]
        erro = dist(f["pos"], depois) if f.get("pos") else -1
        quem.exec("teste mover %g %g %g" % (-d[0], -d[1], -d[2]))
        R.dormir(0.6)
        if not ok:
            return False, "%s andou %.1f m e o boneco dele ficou a %.2f m" % (rotulo, andou, erro)
        return True, "%s andou %.1f m, boneco a %.2f m" % (rotulo, andou, erro)
    return False, "%s nao conseguiu se teleportar em nenhuma direcao (teste invalido)" % rotulo


def t_fantoche_segue(A, B, R):
    ok, m1 = _segue(A, B, R, "host")
    if not ok:
        return False, m1
    ok, m2 = _segue(B, A, R, "convidado")
    if not ok:
        return False, m2
    return True, m1 + "; " + m2


def t_fantoche_pose(A, B, R):
    """A pose da rede tem que ser escrita no boneco em quase toda vez que o jogo calcula a pose dele.
    Contar poses por segundo mediria o FPS (duas copias no mesmo PC), nao o mod."""
    def ler(g):
        f = g.state(["fantoche"])["fantoche"]
        return f.get("posesRede", 0), f.get("avaliacoes", 0)
    (pa0, aa0), (pb0, ab0) = ler(A), ler(B)
    R.dormir(4.0)
    (pa1, aa1), (pb1, ab1) = ler(A), ler(B)
    partes = []
    for rot, dp, da in (("host", pa1 - pa0, aa1 - aa0), ("convidado", pb1 - pb0, ab1 - ab0)):
        if da < 5:
            return False, "o jogo do %s quase nao animou o boneco (%d vezes em 4 s): teste inconclusivo" % (rot, da)
        if dp < 0.8 * da:
            return False, "%s: pose da rede escrita em %d de %d quadros do boneco" % (rot, dp, da)
        partes.append("%s %d de %d" % (rot, dp, da))
    return True, "pose da rede escrita no boneco (%s quadros em 4 s)" % ", ".join(partes)


def t_npcs(A, B, R):
    # 50 s: um teleporte do jogador ou a janela ganhando o foco fazem o jogo recriar os pedestres em volta (cai
    # para 0 a 1 e leva ~40 s para encher de novo; medido nos CSVs de 25/11).
    ok, _ = esperar(lambda: A.state(["npcs"])["npcs"]["enviados"] > 0, 50, relogio=R)
    if not ok:
        return False, "o host nao tem NPCs perto para mandar em 50 s (teste inconclusivo: mude o save de teste)"
    ok, _ = esperar(lambda: B.eval("npcs.bonecosVivos") > 0, 25, relogio=R)
    if not ok:
        return False, "o convidado nao criou nenhum boneco de NPC em 25 s"
    R.dormir(2.0)
    bons = total = 0
    piores = []
    for _ in range(5):
        na, nb = A.state(["npcs"])["npcs"], B.state(["npcs"])["npcs"]
        hostpos = {k["uid"]: k["pos"] for k in na["doHost"]}
        for bo in nb["bonecos"]:
            if "pos" not in bo or bo["uid"] not in hostpos:
                continue
            total += 1
            e = dist(bo["pos"], hostpos[bo["uid"]])
            if e < 2.5:
                bons += 1
            else:
                piores.append(e)
        R.dormir(0.5)
    if total == 0:
        return False, "nenhum boneco do convidado corresponde a um NPC do host"
    ped = B.state(["npcs"])["npcs"]["pedestresAtivos"]
    if ped > 2:
        return False, "o convidado ainda tem %d pedestres proprios" % ped
    if bons < 0.7 * total:
        return False, "so %d de %d bonecos perto do NPC do host (pior %.1f m)" % (bons, total, max(piores))
    return True, "%d de %d amostras de bonecos a menos de 2,5 m do NPC do host" % (bons, total)


def _candidatas(A, B, raio):
    pa = A.state(["portas"])["portas"]["perto"]
    pb = {p["nome"]: p for p in B.state(["portas"])["portas"]["perto"]}
    return [p for p in pa if not p["aberta"] and (p["esq"] or p["dir"]) and p["dist"] < raio
            and p["nome"] in pb and not pb[p["nome"]]["aberta"]], len(pa), len(pb)


def _levar_ate(g, alvo, R, metros=3.0):
    """Teleporta o jogador para perto da porta, do lado de onde ele esta (no plano x/y)."""
    pos = g.state(["jogo"])["jogo"].get("pos")
    if not pos:
        return False
    dx, dy = pos[0] - alvo[0], pos[1] - alvo[1]
    n = max((dx * dx + dy * dy) ** 0.5, 1e-3)
    dest = (alvo[0] + dx / n * metros, alvo[1] + dy / n * metros, alvo[2] + 0.2)
    g.exec("teste mover %g %g %g" % (dest[0] - pos[0], dest[1] - pos[1], dest[2] - pos[2]))
    R.dormir(0.6)
    return True


def _fechar_uma(A, B, raio, R):
    """Sem porta fechada nos dois: fecha (pelo host) uma porta que os dois veem aberta e espera fechar nos dois."""
    pa = A.state(["portas"])["portas"]["perto"]
    pb = {p["nome"]: p for p in B.state(["portas"])["portas"]["perto"]}
    for p in [p for p in pa if p["aberta"] and (p["esq"] or p["dir"]) and p["dist"] < raio and p["nome"] in pb][:2]:
        A.exec("porta fechar %s" % p["nome"])
        esperar(lambda: _candidatas(A, B, raio)[0], 3.0, relogio=R)
        if _candidatas(A, B, raio)[0]:
            return True
    return False


def _achar_porta(A, B, R):
    cand, na, nb = _candidatas(A, B, 40)
    if cand or _fechar_uma(A, B, 40, R):
        return _candidatas(A, B, 40)
    # Nenhuma perto: leva os dois ate as portas mais perto do host (ate 150 m, ate 3 tentativas) e espera carregar.
    longe = sorted([p for p in A.state(["portas"])["portas"]["perto"] if (p["esq"] or p["dir"]) and p["dist"] < 150],
                   key=lambda p: p["dist"])
    for alvo in longe[:3]:
        _levar_ate(A, alvo["pos"], R)
        _levar_ate(B, alvo["pos"], R, 6.0)   # longe: o corpo do convidado nao pode empurrar a porta
        esperar(lambda: _candidatas(A, B, 40)[0], 8.0, relogio=R)
        if _candidatas(A, B, 40)[0] or _fechar_uma(A, B, 40, R):
            return _candidatas(A, B, 40)
    return _candidatas(A, B, 40)


def t_portas(A, B, R):
    cand, na, nb = _achar_porta(A, B, R)
    if not cand:
        return False, "nenhuma porta fechada carregada nos dois jogos (host ve %d, convidado %d): teste inconclusivo" % (na, nb)
    for p in cand[:3]:
        nome = p["nome"]
        A.exec("porta abrir %s" % nome)

        def aberta(g):
            return any(q["nome"] == nome and q["aberta"] for q in g.state(["portas"])["portas"]["perto"])
        ok, _ = esperar(lambda: aberta(A), 2.0, relogio=R)
        if not ok:
            continue          # nao abriu nem no host: porta ruim para o teste, tenta outra
        ok, _ = esperar(lambda: aberta(B), 3.0, relogio=R)
        if not p["fechaSozinha"]:
            A.exec("porta fechar %s" % nome)
            R.dormir(1.5)
        if not ok:
            return False, "porta %s abriu no host e nao no convidado" % nome
        return True, "porta %s abriu nos dois jogos" % nome
    return False, "nenhuma das portas candidatas abriu no host (teste invalido)"


def t_crash(A, B, R):
    """Por ultimo (fecha os dois jogos). O host derruba o jogo com a quebra "crash" (nao pode sair relatorio) e o
    convidado derruba sem quebra: tem que sair o relatorio dizendo que caiu no mod, com o minidump."""
    A.exec("teste quebrar crash")
    A.exec("teste crash agora")
    B.exec("teste crash agora")
    ok, _ = esperar(lambda: not A.vivo() and not B.vivo(), 20.0, relogio=R)
    if not ok:
        return False, "o jogo nao fechou com o teste crash (host vivo=%s, convidado vivo=%s)" % (A.vivo(), B.vivo())
    R.dormir(1.0)
    ta, _ = A.relatorio_crash()
    tb, db = B.relatorio_crash()
    if ta:
        return False, "QUEBRA NAO PEGA: o host gravou relatorio com o registrador quebrado"
    if not tb:
        return False, "o convidado caiu e nao gravou sdcoop_crash_2.txt"
    if "o jogo caiu" not in tb or "dinput8.dll+0x" not in tb.lower():
        return False, "relatorio sem o lugar do crash: %r" % tb[:200]
    if db < 4096:
        return False, "minidump faltando ou vazio (%d bytes)" % db
    linha = next((l for l in tb.splitlines() if l.startswith("Codigo")), "")
    return True, "relatorio e minidump gravados (%s; dump %d KB); quebra pega no host" % (linha.strip(), db // 1024)


def _cb(g):
    return g.state(["combate"])["combate"]


def t_golpe(A, B, R):
    """O convidado bate no boneco de um NPC: o golpe tem que ir para o NPC de verdade no host e tirar vida dele."""
    a0, b0 = _cb(A), _cb(B)
    B.exec("teste golpe 30")
    ok, _ = esperar(lambda: _cb(A)["golpesAplicados"] > a0["golpesAplicados"], 4.0, relogio=R)
    if not ok:
        b1, a1 = _cb(B), _cb(A)
        if b1["golpesEnviados"] <= b0["golpesEnviados"]:
            return False, "o convidado nao mandou o golpe (sem boneco de NPC perto, ou o golpe nao passou pelo hook)"
        if a1["golpesRecebidos"] <= a0["golpesRecebidos"]:
            return False, "o golpe saiu do convidado e nao chegou ao host"
        return False, "o golpe chegou ao host e nao foi aplicado (NPC nao carregado no host: %d)" % (a1["semAlvo"] - a0["semAlvo"])
    def caiu():
        c = _cb(A)
        return c["alvoVida"] >= 0 and c["alvoVidaAntes"] > 0 and c["alvoVida"] < c["alvoVidaAntes"] and c
    ok, c = esperar(caiu, 4.0, relogio=R)
    c = c or _cb(A)
    if not ok:
        return False, "golpe aplicado no NPC %s do host, mas a vida dele nao caiu (antes %.0f, agora %.0f)" % (
            c["alvoUid"], c["alvoVidaAntes"], c["alvoVida"])
    return True, "golpe do convidado tirou vida do NPC %s no host (%.0f -> %.0f)" % (c["alvoUid"], c["alvoVidaAntes"], c["alvoVida"])


def t_apanhar(A, B, R):
    """Um NPC do host bate no fantoche: quem tem que perder vida e o jogador do convidado."""
    a0, b0 = _cb(A), _cb(B)
    A.exec("teste apanhar 20")
    ok, _ = esperar(lambda: _cb(B)["danosAplicados"] > b0["danosAplicados"], 4.0, relogio=R)
    if not ok:
        a1, b1 = _cb(A), _cb(B)
        if a1["danosEnviados"] <= a0["danosEnviados"]:
            return False, "o host nao mandou o golpe no fantoche (sem NPC perto do fantoche, ou o golpe nao passou pelo hook)"
        if b1["danosRecebidos"] <= b0["danosRecebidos"]:
            return False, "o golpe saiu do host e nao chegou ao convidado"
        return False, "o golpe chegou ao convidado e nao foi aplicado no jogador dele"
    def caiu():
        c = _cb(B)
        return c.get("vida", -1) >= 0 and c["vidaAntesDano"] > 0 and c["vida"] < c["vidaAntesDano"] and c
    ok, c = esperar(caiu, 4.0, relogio=R)
    c = c or _cb(B)
    if not ok:
        return False, "golpe aplicado no jogador do convidado, mas a vida nao caiu (antes %.0f, agora %.0f)" % (
            c["vidaAntesDano"], c.get("vida", -1))
    return True, "golpe do NPC no fantoche tirou vida do convidado (%.0f -> %.0f)" % (c["vidaAntesDano"], c["vida"])


def t_batida_veiculo(A, B, R):
    """Um veiculo "bate" no fantoche do host (o que a moto fazia todo quadro depois da garupa descer): o host nao
    pode mandar isso ao convidado (o jogo dele ja decide batidas de veiculo; mandado, o convidado morria)."""
    if _veic(A)["noVeiculo"]:
        A.exec("veic sair j"); R.dormir(3.0)
    A.exec("veic apagar")
    for _ in range(5):   # na rua (fora dela a moto nascia num desnivel e caia longe do fantoche)
        _ir(A, RUA_A); _ir(B, RUA_B); R.dormir(2.0)
        if dist(_veic(A)["pos"], RUA_A) < 2.0 and dist(_veic(B)["pos"], RUA_B) < 2.0:
            break
    A.exec("veic criar CS750R"); R.dormir(4.0)
    a0, b0 = _cb(A), _cb(B)
    A.exec("teste batida 100"); R.dormir(3.0)
    a1, b1 = _cb(A), _cb(B)
    A.exec("veic apagar")
    if b1["danosAplicados"] > b0["danosAplicados"] or (b0.get("vida", -1) > 0 and b1.get("vida", 0) < b0["vida"] - 1):
        return False, "a batida de veiculo no fantoche foi mandada ao convidado (vida %.0f -> %.0f)" % (b0.get("vida", -1), b1.get("vida", -1))
    if a1["danosEnviados"] > a0["danosEnviados"]:
        return False, "o host mandou a batida de veiculo no fantoche ao convidado"
    if a1.get("danosIgnorados", 0) <= a0.get("danosIgnorados", 0):
        return False, "a batida falsa nao chegou ao hook (sem veiculo perto do fantoche?): teste inconclusivo"
    return True, "batida de veiculo no fantoche ignorada pelo host (convidado com vida %.0f)" % b1.get("vida", -1)


MENU_ORIGINAIS = ["$PAUSE_CONTINUE_GAME", "$PAUSE_OPTIONS_UPPERCASE", "$PAUSE_EXIT_GAME"]
MENU_DO_JOGO = ["$PAUSE_CONTINUE_GAME", "$DLC_MAIN_STORY_CAMPAIGN", "$DLC_GHOST_CAMPAIGN", "$DLC_CNY_TITLE",
                "$PAUSE_OPTIONS_UPPERCASE", "$CREDITS", "$PAUSE_EXIT_GAME"]   # UI-MainMenu (pc), na ordem


def _menu(g):
    st = g.state(["menu"])
    if "menu" not in st:
        raise Falhou("sem secao menu na ponte")
    return st["menu"]


def t_menu_itens_originais(A, B, R):
    """No menu principal, o mod le os itens do jogo: Continuar primeiro, Opcoes e Sair presentes."""
    for g, quem in ((A, "host"), (B, "convidado")):
        m = _menu(g)
        if not m.get("noMenuPrincipal"):
            return False, "%s fora do menu principal" % quem
        it = [x for x in m.get("itens", []) if x != "COOP"]
        if not it or it[0] != MENU_ORIGINAIS[0] or any(x not in it for x in MENU_ORIGINAIS):
            return False, "%s: itens do menu lidos errado: %s" % (quem, it)
    return True, "itens do menu lidos: %s" % ", ".join(_menu(A)["itens"])


def _coop_ok(g, quem):
    it = _menu(g).get("itens", [])
    if it.count("COOP") != 1:
        return "%s: COOP aparece %d vezes: %s" % (quem, it.count("COOP"), it)
    if it[:2] != ["$PAUSE_CONTINUE_GAME", "COOP"] or [x for x in it if x != "COOP"] != MENU_DO_JOGO:
        return "%s: ordem errada: %s" % (quem, it)
    tx = _menu(g).get("textos", [])
    if len(tx) < 2 or tx[1] != "CO-OP MODE":
        return "%s: o item aparece como %r (devia ser CO-OP MODE)" % (quem, tx[1] if len(tx) > 1 else None)
    return None


ABAS_COOP = ["LOBBY", "OPTIONS", "INVITE FRIENDS", "FRIEND LIST"]
LINHAS_LOBBY_HOST = ["SAVE", "START GAME", "LEAVE LOBBY"]     # aba LOBBY do host (a sala abre junto com a tela)
LINHAS_LOBBY_CONV = ["CHARACTER", "READY", "LEAVE LOBBY"]     # aba LOBBY do convidado (READY vira NOT READY)
PERSONAGENS = ["WEI SHEN", "JACKIE MA", "WINSTON CHU", "CONROY WU", "SONNY", "VINCENT", "DOGEYES"]


def _textos(g):
    """Linhas da aba aberta sem o valor ("SAVE: AUTOSAVE" -> "SAVE")."""
    return [x.split(": ")[0] for x in (_menu(g).get("subitens") or [])]


def _apertar(g, texto):
    """Seleciona a linha que comeca com texto e aperta Enter. False se a linha nao existe."""
    ts = _textos(g)
    i = next((k for k, x in enumerate(ts) if x.startswith(texto)), -1)
    if i < 0:
        return False
    g.exec("menu linha %d" % i)
    g.exec("menu aceitar")
    return True


def _aba(g, nome, R):
    """Abre a aba nome (console "menu aba i") e espera ela ficar na tela."""
    g.exec("menu aba %d" % ABAS_COOP.index(nome))
    return esperar(lambda: _menu(g).get("aba") == nome, 5, relogio=R)[0]
SEM_PARTIDA = ["NO GAMES FOUND"]


def t_menu_coop_item(A, B, R):
    """CO-OP MODE logo abaixo do Continuar abre a tela CO-OP MODE na aba LOBBY ja com a sala criada (quem abre e o
    HOST), Esc fecha a sala e a tela, e o item continua uma vez so depois de jogar e voltar ao menu."""
    for g, quem in ((A, "host"), (B, "convidado")):
        erro = _coop_ok(g, quem)
        if erro:
            return False, erro
    for g, quem in ((A, "host"), (B, "convidado")):
        _fechar_coop(g, R)   # sobra de um teste anterior que falhou com o painel aberto
        g.exec("menu escolher 1")
        ok, _ = esperar(lambda: _menu(g).get("telaCoop") and _menu(g).get("titulo") == "CO-OP MODE" and _menu(g).get("aba") == "LOBBY"
                        and _textos(g) == LINHAS_LOBBY_HOST and _menu(g).get("anunciando"), 15, relogio=R)
        if not ok:
            m = _menu(g)
            _fechar_coop(g, R)
            return False, "%s: tela CO-OP MODE errada (aberta %s, titulo %r, aba %r, linhas %s, sala %s)" % (
                quem, m.get("telaCoop"), m.get("titulo"), m.get("aba"), m.get("subitens"), m.get("anunciando"))
        g.exec("menu voltar")   # Esc na aba LOBBY: fecha a sala e a tela (o outro vai hospedar na mesma porta logo depois)
        if not esperar(lambda: not _menu(g).get("telaCoop") and _menu(g).get("noMenuPrincipal") and not _menu(g).get("anunciando"), 15, relogio=R)[0]:
            return False, "%s: Esc nao fechou a tela e a sala (tela %s, sala %s)" % (quem, _menu(g).get("telaCoop"), _menu(g).get("anunciando"))
    for g in (A, B):
        g.exec("menu escolher 0")   # Continuar: entra no mapa
    for g, quem in ((A, "host"), (B, "convidado")):
        # o jogador ja existe no fundo do menu: o sinal e a tela do menu fechar e o update do jogo rodar
        ok, _ = esperar(lambda: not _menu(g).get("tela") and g.eval("jogo.noMapa") and _menu(g).get("quadrosNoJogo", 0) >= 300,
                        240, passo_s=2, relogio=R)
        if not ok:
            m = _menu(g)
            return False, "%s nao entrou no mapa pelo Continuar (tela %s, quadros %s)" % (quem, m.get("tela"), m.get("quadrosNoJogo"))
    for g in (A, B):
        g.exec("menu sair_para_menu")
    for g, quem in ((A, "host"), (B, "convidado")):
        if not esperar(lambda: _menu(g).get("noMenuPrincipal"), 180, passo_s=2, relogio=R)[0]:
            return False, "%s nao voltou ao menu principal" % quem
        erro = _coop_ok(g, quem)
        if erro:
            return False, "depois de voltar ao menu: " + erro
    return True, "CO-OP MODE em 2o lugar, aba LOBBY %s com a sala, Esc fecha, uma vez so depois de jogar e voltar" % LINHAS_LOBBY_HOST


def t_menu_tela_coop(A, B, R):
    """Enter em CO-OP MODE abre a tela real (como Audio e Video): o menu principal sai de cena, os nativos da
    Options_Game somem, a entrada anima ate 1; Esc fecha a tela e o menu principal volta."""
    _fechar_coop(A, R)
    A.exec("menu escolher 1")
    # logo depois do clique o painel nao pode aparecer inteiro antes da tela do jogo (o "pisca" de 1 s)
    m = _menu(A)
    tr = m.get("telaReal") or {}
    limite = (tr.get("entrada", 0) if tr.get("aberta") else 0) + 0.05
    if m.get("alfaPainel", 1) > limite:
        _fechar_coop(A, R)
        return False, "o painel apareceu antes da tela do jogo (alfa %s, telaReal %s)" % (m.get("alfaPainel"), tr)
    ok, _ = esperar(lambda: (_menu(A).get("telaReal") or {}).get("aberta") and not _menu(A).get("noMenuPrincipal"), 3, relogio=R)
    if not ok:
        m = _menu(A)
        _fechar_coop(A, R)
        return False, "a tela real nao abriu em 3 s (telaReal %s, menu principal %s)" % (m.get("telaReal"), m.get("noMenuPrincipal"))
    if not _menu(A).get("telaReal", {}).get("escondidos"):
        _fechar_coop(A, R)
        return False, "a lista, a moldura e o selo da Options_Game continuam na tela"
    if not _menu(A).get("telaReal", {}).get("movidos"):
        _fechar_coop(A, R)
        return False, "o titulo CO-OP MODE e o BACK nao foram para o lugar da referencia (telaReal %s)" % _menu(A).get("telaReal")
    if not esperar(lambda: _menu(A).get("telaReal", {}).get("entrada", 0) >= 0.999, 3, relogio=R)[0]:
        e = _menu(A).get("telaReal", {}).get("entrada")
        _fechar_coop(A, R)
        return False, "a animacao de entrada nao chegou ao fim (entrada %s)" % e
    _fechar_coop(A, R)
    if not esperar(lambda: not (_menu(A).get("telaReal") or {}).get("aberta") and _menu(A).get("noMenuPrincipal"), 5, relogio=R)[0]:
        return False, "Esc nao fechou a tela real (telaReal %s)" % _menu(A).get("telaReal")
    return True, "a tela real abre com a animacao do jogo, sem os nativos, e o Esc volta ao menu principal"


def t_menu_fundo_coop(A, B, R):
    """Tela CO-OP aberta: o painel e as abas ficam translucidos (alfa do fundo 0,5 a 0,75) para a arte do menu
    principal (o video do dragao e da fenix e a tatuagem animada do Guan Yu da Options_Game) aparecer atras."""
    _fechar_coop(A, R)
    if not _abrir_coop(A, R):
        return False, "a tela CO-OP MODE nao abriu"
    a = _menu(A).get("fundoPainel")
    _fechar_coop(A, R)
    if a is None or not 0.5 <= a <= 0.75:
        return False, "o fundo do painel tampa a arte do menu (alfa %s; o certo e 0,5 a 0,75)" % a
    return True, "painel translucido (alfa %.2f): a arte do menu aparece atras" % a


def t_menu_layout_coop(A, B, R):
    """Tela CO-OP MODE como a referencia: abre na aba LOBBY; o host tem a coroa, HOST e START GAME e fica WEI SHEN;
    o convidado tem READY e a linha CHARACTER (Enter troca o personagem e grava no sdcoop.ini); o painel fica no
    lugar da referencia; Q e E trocam a aba."""
    try:
        erro = _hospedar(A, R) or _entrar(B, A, R, pronto=False)
        if erro:
            return False, erro
        ma, mb = _menu(A), _menu(B)
        if ma.get("aba") != "LOBBY" or mb.get("aba") != "LOBBY":
            return False, "a tela nao ficou na aba LOBBY (host %r, convidado %r)" % (ma.get("aba"), mb.get("aba"))
        js = ma.get("jogadores") or []
        if ma.get("coroa") != 0 or len(js) != 2 or not js[0].get("host") or js[1].get("host"):
            return False, "lista PLAYERS do host errada (coroa %s, jogadores %s)" % (ma.get("coroa"), js)
        if ma.get("botao") != "START GAME" or mb.get("botao") != "READY":
            return False, "botao errado (host %r, convidado %r)" % (ma.get("botao"), mb.get("botao"))
        if ma.get("personagem") != "WEI SHEN":
            return False, "o host nao e WEI SHEN (%r)" % ma.get("personagem")
        if (_textos(B) or [""])[0] != "CHARACTER" or mb.get("personagem") not in PERSONAGENS:
            return False, "convidado sem a linha CHARACTER (linhas %s, personagem %r)" % (mb.get("subitens"), mb.get("personagem"))
        antes = mb.get("personagem")
        depois = PERSONAGENS[(PERSONAGENS.index(antes) + 1) % len(PERSONAGENS)]
        _apertar(B, "CHARACTER")
        if not esperar(lambda: _menu(B).get("personagem") == depois and B.ler_ini("personagem") == depois, 5, relogio=R)[0]:
            return False, "Enter em CHARACTER nao trocou para %s (personagem %r, ini %r)" % (depois, _menu(B).get("personagem"), B.ler_ini("personagem"))
        r = (ma.get("ret") or {}).get("painel") or []
        if len(r) != 4 or not (0.08 <= r[0] < r[2] <= 0.77 and 0.22 <= r[1] < r[3] <= 0.71):
            return False, "painel fora do lugar da referencia (ret %s)" % r
        A.exec("teste tecla e")
        if not esperar(lambda: _menu(A).get("aba") == "OPTIONS", 5, relogio=R)[0]:
            return False, "E nao foi para a aba OPTIONS (aba %r)" % _menu(A).get("aba")
        A.exec("teste tecla q")
        if not esperar(lambda: _menu(A).get("aba") == "LOBBY", 5, relogio=R)[0]:
            return False, "Q nao voltou para a aba LOBBY (aba %r)" % _menu(A).get("aba")
        B.exec("menu personagem %s" % antes.replace(" ", "_"))
        return True, "aba LOBBY, coroa no host, START GAME/READY, CHARACTER %s -> %s, painel %s, Q/E trocam a aba" % (antes, depois, r)
    finally:
        _limpar_sala(A, B, R)


def t_menu_friend_list(A, B, R):
    """B escolhe a sala de A na aba FRIEND LIST e Enter entra: os dois ficam na aba LOBBY com os dois nomes na
    lista PLAYERS (host primeiro)."""
    try:
        erro = _hospedar(A, R) or _entrar(B, A, R, pronto=False)
        if erro:
            return False, erro
        esp = [_menu(A).get("nome"), _menu(B).get("nome")]
        for g, quem in ((A, "host"), (B, "convidado")):
            ok, _ = esperar(lambda: _menu(g).get("aba") == "LOBBY" and [j.get("nome") for j in (_menu(g).get("jogadores") or [])] == esp, 5, relogio=R)
            if not ok:
                return False, "%s: lista PLAYERS errada (aba %r, jogadores %s; esperado %s)" % (quem, _menu(g).get("aba"), _menu(g).get("jogadores"), esp)
        return True, "FRIEND LIST + Enter: os dois na aba LOBBY com PLAYERS %s" % esp
    finally:
        _limpar_sala(A, B, R)


def t_menu_convidar_ip(A, B, R):
    """Aba INVITE FRIENDS: mostra YOUR IP com a porta; B digita o IP do host em JOIN BY IP, Enter e entra na sala."""
    try:
        erro = _hospedar(A, R)
        if erro:
            return False, erro
        if not _abrir_coop(B, R) or not _aba(B, "INVITE FRIENDS", R):
            return False, "a aba INVITE FRIENDS do convidado nao abriu (aba %r)" % _menu(B).get("aba")
        ts = _menu(B).get("subitens") or []
        if len(ts) < 2 or not re.match(r"YOUR IP: \d+\.\d+\.\d+\.\d+:\d+$", ts[0]) or _textos(B)[1] != "JOIN BY IP":
            return False, "linhas da aba INVITE FRIENDS erradas (%s)" % ts
        _apertar(B, "JOIN BY IP")
        if not esperar(lambda: _menu(B).get("editandoNome"), 5, relogio=R)[0]:
            return False, "Enter em JOIN BY IP nao entrou na edicao"
        B.exec("menu digitar 127.0.0.1:%d" % PORTA_JOGO)
        B.exec("menu aceitar")
        ok, _ = esperar(lambda: (_menu(B).get("lobby") or {}).get("jogadores") == "2 / 2"
                        and (_menu(A).get("lobby") or {}).get("jogadores") == "2 / 2" and _menu(B).get("aba") == "LOBBY", 15, relogio=R)
        if not ok:
            return False, "JOIN BY IP nao entrou na sala (lobby do convidado %s, aba %r, linhas %s)" % (
                _menu(B).get("lobby"), _menu(B).get("aba"), _menu(B).get("subitens"))
        return True, "%s; JOIN BY IP 127.0.0.1:%d entrou na sala" % (ts[0], PORTA_JOGO)
    finally:
        _limpar_sala(A, B, R)


def t_menu_comecar_save(A, B, R):
    """O host escolhe na linha SAVE um save que nao e o mais recente (ou NEW CAMPAIGN com um save so), o convidado
    da READY e o START GAME leva os dois ao mapa carregando o save escolhido (menu.slotCarregado do host)."""
    try:
        erro = _hospedar(A, R) or _entrar(B, A, R, pronto=False)
        if erro:
            return False, erro
        reais = [x["slot"] for x in (_menu(A).get("saves") or []) if x.get("slot")]   # mais recente primeiro
        alvo = reais[-1] if len(reais) > 1 else 0
        for _ in range(8):
            antes = _menu(A).get("escolha")
            if antes == alvo:
                break
            _apertar(A, "SAVE")
            esperar(lambda: _menu(A).get("escolha") != antes, 3, relogio=R)
        texto = {0: "NEW CAMPAIGN", 5: "AUTOSAVE"}.get(alvo, "SLOT %d" % alvo)
        if _menu(A).get("escolha") != alvo or _menu(A).get("saveTexto") != texto:
            return False, "a linha SAVE nao chegou em %s (escolha %s, %r)" % (texto, _menu(A).get("escolha"), _menu(A).get("saveTexto"))
        B.exec("menu pronto 1")
        if not esperar(lambda: _menu(A).get("prontoRemoto") and _menu(A).get("podeComecar"), 10, relogio=R)[0]:
            return False, "o READY do convidado nao liberou o START GAME"
        erro = _comecar_e_esperar(A, B, R)
        if erro:
            return False, erro
        if _menu(A).get("slotCarregado") != alvo:
            return False, "o host carregou o slot %s em vez do escolhido %s (%s)" % (_menu(A).get("slotCarregado"), alvo, texto)
        return True, "SAVE %s escolhido, READY, START GAME: os dois no mapa com o slot %d" % (texto, alvo)
    finally:
        _limpar_sala(A, B, R)


def _fechar_coop(g, R):
    """Esc pela ponte ate a tela fechar (Esc numa aba volta para LOBBY; na LOBBY fecha a sala e a tela)."""
    for _ in range(4):
        if not _menu(g).get("telaCoop"):
            return
        g.exec("menu voltar")
        esperar(lambda: not _menu(g).get("telaCoop") or _menu(g).get("aba") == "LOBBY", 5, relogio=R)


def _abrir_coop(g, R):
    """Tela CO-OP MODE aberta na aba LOBBY."""
    m = _menu(g)
    if m.get("telaCoop") and m.get("aba") != "LOBBY":
        g.exec("menu aba 0")
    if not _menu(g).get("telaCoop"):
        g.exec("menu escolher 1")
    return esperar(lambda: _menu(g).get("telaCoop") and _menu(g).get("aba") == "LOBBY" and _menu(g).get("subitens"), 15, relogio=R)[0]


def t_menu_lista_saves(A, B, R):
    """Tela CO-OP MODE do host: a lista de saves para escolher (mais recente primeiro, so leitura) termina em NEW CAMPAIGN."""
    if not _abrir_coop(A, R):
        return False, "o painel CO-OP MODE nao abriu no host"
    try:
        s = _menu(A).get("saves")
        if not isinstance(s, list) or not s:
            return False, "sem lista de saves na ponte (%r)" % (s,)
        if s[-1].get("slot") != 0 or s[-1].get("historia") != "NEW CAMPAIGN":
            return False, "a lista nao termina em NEW CAMPAIGN: %s" % s[-1]
        reais = s[:-1]
        if any(not (1 <= x.get("slot", -1) <= 5) or not x.get("historia") for x in reais):
            return False, "save com slot ou historia invalidos: %s" % reais
        datas = [x.get("data", 0) for x in reais]
        if datas != sorted(datas, reverse=True):
            return False, "saves fora de ordem (mais recente primeiro): %s" % datas
        return True, "%d saves + NEW CAMPAIGN: %s" % (len(reais), [x["historia"] for x in reais])
    finally:
        _fechar_coop(A, R)


def _linha_nome(g):
    m = _menu(g)
    return (m.get("subitens") or [""])[0] if m.get("aba") == "OPTIONS" else ""


def t_menu_nome(A, B, R):
    """B muda o nome em OPTIONS (linha NAME, Enter, digita, Enter): a linha mostra o nome novo e o sdcoop.ini grava."""
    antigo = "Teste%d" % B.n
    if not _abrir_coop(B, R):
        return False, "o painel CO-OP MODE do convidado nao abriu"
    try:
        B.exec("menu nome Fulano")
        ok, _ = esperar(lambda: not _menu(B).get("editandoNome") and _linha_nome(B) == "NAME: Fulano", 10, relogio=R)
        m = _menu(B)
        if not ok:
            return False, "a linha NAME nao mostrou o nome novo (aba %r, linhas %s, editando %s)" % (m.get("aba"), m.get("subitens"), m.get("editandoNome"))
        if m.get("nome") != "Fulano":
            return False, "o nome do mod nao mudou (%r)" % m.get("nome")
        ini = B.ler_ini("nome")
        if ini != "Fulano":
            return False, "o sdcoop.ini nao gravou o nome novo (nome=%r)" % ini
        return True, "OPTIONS: NAME: Fulano, nome do mod e sdcoop.ini gravados"
    finally:
        _fechar_coop(B, R)
        B.exec("nome %s" % antigo)


def t_menu_nome_esc(A, B, R):
    """Em OPTIONS, editando o nome, digitar X e apertar Esc cancela: o nome nao muda, o painel continua e o console nao abre."""
    antigo = "Teste%d" % B.n
    if not _abrir_coop(B, R):
        return False, "o painel CO-OP MODE do convidado nao abriu"
    try:
        if not _aba(B, "OPTIONS", R):
            return False, "a aba OPTIONS nao abriu (aba %r)" % _menu(B).get("aba")
        B.exec("menu linha 0")
        B.exec("menu aceitar")
        if not esperar(lambda: _menu(B).get("editandoNome"), 10, relogio=R)[0]:
            return False, "Enter na linha NAME nao entrou na edicao"
        B.exec("menu digitar X")
        if not esperar(lambda: _linha_nome(B).startswith("NAME: %sX" % antigo), 10, relogio=R)[0]:
            return False, "o X digitado nao apareceu na linha (%s)" % _menu(B).get("subitens")
        B.exec("teste tecla esc")
        ok, _ = esperar(lambda: not _menu(B).get("editandoNome"), 10, relogio=R)
        m = _menu(B)
        if not ok:
            return False, "Esc nao saiu da edicao"
        if m.get("nome") != antigo or B.ler_ini("nome") != antigo:
            return False, "Esc gravou o nome (mod %r, ini %r)" % (m.get("nome"), B.ler_ini("nome"))
        if _linha_nome(B) != "NAME: " + antigo:
            return False, "a linha nao voltou ao nome antigo (%s)" % m.get("subitens")
        R.dormir(1.0)
        m = _menu(B)
        if not m.get("telaCoop") or m.get("aba") != "OPTIONS":
            return False, "o Esc da edicao saiu da aba OPTIONS (devia so cancelar)"
        if m.get("console"):
            return False, "o console abriu durante a edicao"
        return True, "Esc cancelou: nome %s, OPTIONS aberta, console fechado" % antigo
    finally:
        _fechar_coop(B, R)


def t_menu_clique_fora(A, B, R):
    """O painel CO-OP MODE so fecha com ESC ou BACK: um clique fora dos paineis (ou o clique de volta na janela
    depois de sair do jogo) e o Backspace na pagina principal nao fecham."""
    if not _abrir_coop(B, R):
        return False, "o painel CO-OP MODE do convidado nao abriu"
    try:
        B.exec("teste clique 12 12")
        R.dormir(2.0)
        if not _menu(B).get("telaCoop"):
            return False, "o painel fechou com um clique fora dele"
        B.exec("teste tecla backspace")
        R.dormir(2.0)
        if not _menu(B).get("telaCoop"):
            return False, "o painel fechou com Backspace"
        B.exec("teste tecla esc")
        if not esperar(lambda: not _menu(B).get("telaCoop"), 10, relogio=R)[0]:
            return False, "Esc nao fechou o painel"
        return True, "clique fora e Backspace: painel aberto; Esc fechou"
    finally:
        _fechar_coop(B, R)


def t_menu_achar_partida(A, B, R):
    """A abre a tela (a sala dele abre junto); B abre a aba FRIEND LIST e ve a partida de A em 5 s.
    A sai da sala: em 5 s a lista de B volta a NO GAMES FOUND."""
    esp = ["TESTE%d'S SESSION — LOBBY (1/2)" % A.n]
    for g, quem in ((A, "host"), (B, "convidado")):
        if not _abrir_coop(g, R):
            return False, "o painel CO-OP MODE do %s nao abriu" % quem
    try:
        if not esperar(lambda: _menu(A).get("anunciando"), 10, relogio=R)[0]:
            return False, "abrir a tela nao ligou o anuncio da sala (op %r)" % _menu(A).get("ultimaOp")
        if not _aba(B, "FRIEND LIST", R) or not _menu(B).get("telaLista"):
            return False, "a aba FRIEND LIST nao abriu a lista (aba %r)" % _menu(B).get("aba")
        ok, _ = esperar(lambda: _menu(B).get("partidas") == esp, 5, relogio=R)
        if not ok:
            return False, "o convidado nao achou a partida do host em 5 s (lista %s)" % _menu(B).get("partidas")
        A.exec("menu sair_sala")
        ok, _ = esperar(lambda: _menu(B).get("partidas") == SEM_PARTIDA, 5, relogio=R)
        if not ok:
            return False, "o host saiu e a lista nao esvaziou em 5 s (lista %s)" % _menu(B).get("partidas")
        return True, "lista achou %s e esvaziou quando o host saiu" % esp[0]
    finally:
        A.exec("menu sair_sala")
        for g in (A, B):
            _fechar_coop(g, R)


def t_menu_lobby(A, B, R):
    """A abre a tela: a sala aparece com a sessao, PLAYERS 1 / 2, o momento da historia traduzido
    e as vagas (A como HOST, a outra vazia), com SAVE, START GAME e LEAVE LOBBY. Saindo da sala, o lobby some."""
    if not _abrir_coop(A, R):
        return False, "o painel CO-OP MODE do host nao abriu"
    try:
        nome = "Teste%d" % A.n
        ok, _ = esperar(lambda: (_menu(A).get("lobby") or {}).get("aberto"), 10, relogio=R)
        lb = _menu(A).get("lobby") or {}
        if not ok:
            return False, "a sala nao abriu junto com a tela (lobby %s)" % lb
        if lb.get("sessao") != "%s's Session" % nome or lb.get("jogadores") != "1 / 2":
            return False, "lobby com sessao/jogadores errados (%r, %r)" % (lb.get("sessao"), lb.get("jogadores"))
        h = lb.get("historia") or ""
        if not h or h.startswith("$") or "SGTITLE" in h.upper():
            return False, "STORY do lobby sem o momento da historia traduzido (%r)" % h
        if lb.get("vagas") != ["%s — HOST" % nome, "EMPTY SLOT"]:
            return False, "vagas do lobby erradas (%s)" % lb.get("vagas")
        if _textos(A) != LINHAS_LOBBY_HOST:
            return False, "linhas do host na sala erradas (%s; esperado %s)" % (_menu(A).get("subitens"), LINHAS_LOBBY_HOST)
        A.exec("menu sair_sala")
        if not esperar(lambda: not (_menu(A).get("lobby") or {}).get("aberto"), 10, relogio=R)[0]:
            return False, "o lobby continuou depois de sair da sala"
        return True, "YOUR LOBBY: %s, 1 / 2, STORY %r, vagas %s" % (lb.get("sessao"), h, lb.get("vagas"))
    finally:
        A.exec("menu sair_sala")
        _fechar_coop(A, R)


def _hospedar(A, R):
    """A abre a tela CO-OP MODE: a sala abre junto (lobby aberto e anunciando)."""
    if not _abrir_coop(A, R):
        return "o painel CO-OP MODE do host nao abriu"
    if not esperar(lambda: (_menu(A).get("lobby") or {}).get("aberto") and _menu(A).get("anunciando"), 10, relogio=R)[0]:
        return "a sala nao abriu junto com a tela (lobby %s)" % _menu(A).get("lobby")
    return ""


def _entrar(B, A, R, pronto=True):
    """B abre a aba FRIEND LIST, escolhe a partida de A e fica na sala dele (os dois com 2 / 2). pronto: B aperta READY."""
    if not _abrir_coop(B, R):
        return "o painel CO-OP MODE do convidado nao abriu"
    if not _aba(B, "FRIEND LIST", R):
        return "a aba FRIEND LIST do convidado nao abriu"
    esp = "TESTE%d'S SESSION" % A.n
    if not esperar(lambda: any(x.startswith(esp) for x in (_menu(B).get("partidas") or [])), 10, relogio=R)[0]:
        return "o convidado nao achou a partida do host (lista %s)" % _menu(B).get("partidas")
    i = next(k for k, x in enumerate(_menu(B).get("partidas")) if x.startswith(esp))
    B.exec("menu linha %d" % i)
    B.exec("menu aceitar")
    ok, _ = esperar(lambda: (_menu(B).get("lobby") or {}).get("jogadores") == "2 / 2"
                    and (_menu(A).get("lobby") or {}).get("jogadores") == "2 / 2", 15, relogio=R)
    if not ok:
        return "o convidado nao entrou na sala (lobby do host %s; do convidado %s)" % (_menu(A).get("lobby"), _menu(B).get("lobby"))
    if pronto:
        B.exec("menu pronto 1")
        if not esperar(lambda: _menu(A).get("prontoRemoto"), 10, relogio=R)[0]:
            return "o host nao viu o READY do convidado"
    return ""


def t_menu_pronto(A, B, R):
    """Na sala: o START GAME do host so libera com o convidado READY; NOT READY bloqueia de novo."""
    try:
        erro = _hospedar(A, R) or _entrar(B, A, R, pronto=False)
        if erro:
            return False, erro
        esperar(lambda: _menu(A).get("progresso", -1) < 0 and _menu(B).get("progresso", -1) < 0, 120, relogio=R)
        if _menu(A).get("podeComecar"):
            return False, "START GAME liberado com o convidado NOT READY"
        B.exec("menu pronto 1")
        if not esperar(lambda: _menu(A).get("podeComecar") and _menu(A).get("prontoRemoto"), 10, relogio=R)[0]:
            return False, "o READY do convidado nao liberou o START GAME (prontoRemoto %s)" % _menu(A).get("prontoRemoto")
        if not _menu(B).get("pronto"):
            return False, "o convidado nao ficou READY do lado dele"
        B.exec("menu pronto 0")
        if not esperar(lambda: not _menu(A).get("podeComecar"), 10, relogio=R)[0]:
            return False, "NOT READY nao bloqueou o START GAME de novo"
        return True, "START GAME so com o convidado READY; NOT READY bloqueia"
    finally:
        _limpar_sala(A, B, R)


def t_menu_escolha_save(A, B, R):
    """O host escolhe o save (ou NEW CAMPAIGN): o convidado ve a escolha e o READY de todos volta a NOT READY."""
    try:
        erro = _hospedar(A, R) or _entrar(B, A, R)
        if erro:
            return False, erro
        A.exec("menu save 0")
        if not esperar(lambda: _menu(B).get("escolha") == 0 and _menu(B).get("historiaEscolhida") == "NEW CAMPAIGN", 5, relogio=R)[0]:
            return False, "o convidado nao viu NEW CAMPAIGN (escolha %s, %r)" % (_menu(B).get("escolha"), _menu(B).get("historiaEscolhida"))
        if _menu(B).get("pronto") or _menu(A).get("podeComecar"):
            return False, "trocar o save nao zerou o READY (convidado %s, START GAME %s)" % (_menu(B).get("pronto"), _menu(A).get("podeComecar"))
        reais = [s for s in (_menu(A).get("saves") or []) if s.get("slot")]
        if reais:
            slot = reais[0]["slot"]
            A.exec("menu save %d" % slot)
            if not esperar(lambda: _menu(B).get("escolha") == slot and _menu(B).get("historiaEscolhida") == reais[0]["historia"], 5, relogio=R)[0]:
                return False, "o convidado nao viu o save %d (escolha %s, %r)" % (slot, _menu(B).get("escolha"), _menu(B).get("historiaEscolhida"))
        return True, "o convidado ve NEW CAMPAIGN e o save escolhido; trocar zera o READY"
    finally:
        _limpar_sala(A, B, R)


def _sair_das_salas(A, B, R):
    for g in (B, A):
        g.exec("menu sair_sala")
    for g in (A, B):
        _fechar_coop(g, R)


def t_menu_sala_espera(A, B, R):
    """A fica 70 s na sala com o painel aberto: o menu principal nao pode cair na tela Splash
    (o jogo volta para a abertura com 60 s sem tecla no menu, e no painel as teclas nao chegam ao jogo)."""
    try:
        erro = _hospedar(A, R)
        if erro:
            return False, erro
        R.dormir(70.0)
        m = _menu(A)
        if not (m.get("tela") and m.get("telaCoop") and (m.get("lobby") or {}).get("aberto")):
            return False, "depois de 70 s na sala o menu caiu (menu principal %s, painel %s, lobby %s)" % (
                m.get("tela"), m.get("telaCoop"), (m.get("lobby") or {}).get("aberto"))
        return True, "70 s na sala: menu principal, painel e lobby continuam"
    finally:
        A.exec("menu sair_sala")
        caidos = [g for g in (A, B) if not _menu(g).get("noMenuPrincipal")]   # B, parado no menu, cai na Splash
        if caidos:
            entrar_no_menu(caidos, 120)
        _fechar_coop(A, R)


def t_menu_entrar_sala(A, B, R):
    """A hospeda e B entra pela aba FRIEND LIST: os dois veem a mesma sala (A HOST, B GUEST, 2 / 2).
    O host tem SAVE e START GAME; o convidado tem CHARACTER e READY, e volta para a aba LOBBY."""
    try:
        erro = _hospedar(A, R) or _entrar(B, A, R, pronto=False)
        if erro:
            return False, erro
        na, nb = "Teste%d" % A.n, "Teste%d" % B.n
        vagas = ["%s — HOST" % na, "%s — GUEST" % nb]
        la, lb = _menu(A).get("lobby") or {}, _menu(B).get("lobby") or {}
        for lob, quem in ((la, "host"), (lb, "convidado")):
            if lob.get("sessao") != "%s's Session" % na or lob.get("vagas") != vagas:
                return False, "sala do %s errada (sessao %r, vagas %s; esperado %s)" % (quem, lob.get("sessao"), lob.get("vagas"), vagas)
        if _textos(A) != LINHAS_LOBBY_HOST:
            return False, "linhas do host na sala erradas (%s)" % _menu(A).get("subitens")
        if _menu(B).get("aba") != "LOBBY" or _textos(B) != LINHAS_LOBBY_CONV:
            return False, "convidado na sala com aba errada (aba %r, linhas %s; esperado %s)" % (
                _menu(B).get("aba"), _menu(B).get("subitens"), LINHAS_LOBBY_CONV)
        # na sala, B escolhe a mesma partida de novo pela lista: continua na sala, sem o aviso de "host saiu"
        if not _aba(B, "FRIEND LIST", R):
            return False, "na sala, a aba FRIEND LIST do convidado nao abriu"
        esp = "TESTE%d'S SESSION" % A.n
        if not esperar(lambda: any(x.startswith(esp) for x in (_menu(B).get("partidas") or [])), 10, relogio=R)[0]:
            return False, "na sala, a lista FRIEND LIST do convidado nao achou a partida (%s)" % _menu(B).get("partidas")
        B.exec("menu linha %d" % next(k for k, x in enumerate(_menu(B).get("partidas")) if x.startswith(esp)))
        B.exec("menu aceitar")
        R.dormir(3.0)
        ok, _ = esperar(lambda: (_menu(B).get("lobby") or {}).get("jogadores") == "2 / 2" and B.eval("rede.conectado"), 15, relogio=R)
        if not ok or _menu(B).get("aviso"):
            return False, "entrar de novo na sala derrubou o convidado (lobby %s, conectado %s, aviso %r)" % (
                (_menu(B).get("lobby") or {}).get("jogadores"), B.eval("rede.conectado"), _menu(B).get("aviso"))
        return True, "sala %s com vagas %s; host com SAVE/START GAME, convidado com CHARACTER/READY; entrar de novo nao derruba" % (la.get("sessao"), vagas)
    finally:
        _sair_das_salas(A, B, R)


def _esperar_mapa(g, quem, depois_de, limite_s, R):
    """g entra no mapa (fora do menu, 300 quadros de jogo) em ate limite_s. Devolve o erro ou ""."""
    parado = []

    def no_mapa():
        try:
            r = not _menu(g).get("tela") and g.eval("jogo.noMapa") and _menu(g).get("quadrosNoJogo", 0) >= 300
            parado.clear()
            return r
        except Exception as e:   # RpcError: a thread do jogo nao atendeu (carregando)
            if type(e).__name__ != "RpcError":
                raise
            parado.append(1)
            return False
    ok, _ = esperar(no_mapa, limite_s, passo_s=2, relogio=R)
    if ok:
        return ""
    if parado:
        return "%s travou no carregamento depois do %s (a thread do jogo nao responde)" % (quem, depois_de)
    m = _menu(g)
    return "%s nao entrou no mapa depois do %s (tela %s, quadros %s, op %r)" % (
        quem, depois_de, m.get("tela"), m.get("quadrosNoJogo"), m.get("ultimaOp"))


def _comecar_e_esperar(A, B, R):
    """A (na sala com B) escolhe START GAME; os dois tem que chegar ao mapa conectados, com o fantoche. Devolve o erro ou ""."""
    if not _apertar(A, "START GAME"):
        return "o host na sala sem START GAME (%s)" % _menu(A).get("subitens")
    for g, quem in ((A, "host"), (B, "convidado")):
        erro = _esperar_mapa(g, quem, "START GAME", 240, R)
        if erro:
            return erro
    if not (A.eval("rede.conectado") and B.eval("rede.conectado")):
        return "no mapa, mas a conexao caiu no carregamento (host %s, convidado %s)" % (A.eval("rede.conectado"), B.eval("rede.conectado"))
    ok, _ = esperar(lambda: A.eval("fantoche.vivo") and B.eval("fantoche.vivo"), 60, relogio=R)
    if not ok:
        return "no mapa e conectados, mas o fantoche nao apareceu em 60 s"
    return ""


def _limpar_sala(A, B, R):
    """Os dois saem da sala e voltam ao menu principal com o painel fechado (de onde estiverem: menu ou mapa)."""
    def tentar(f):   # um jogo travado nao pode esconder o motivo do teste
        try:
            return f()
        except Exception as e:
            if type(e).__name__ != "RpcError":
                raise
    for g in (B, A):
        tentar(lambda: g.exec("menu sair_sala"))
    for g in (A, B):
        if not tentar(lambda: _menu(g).get("tela")):
            tentar(lambda: g.exec("menu sair_para_menu"))
    for g in (A, B):
        tentar(lambda: esperar(lambda: _menu(g).get("noMenuPrincipal"), 180, passo_s=2, relogio=R))
        tentar(lambda: _fechar_coop(g, R))


def t_menu_comecar(A, B, R):
    """Na sala com B, A escolhe START GAME: os dois carregam o jogo (Continue), entram no mapa conectados
    e cada um ve o fantoche do outro. No fim os dois saem da sala e voltam ao menu principal."""
    try:
        erro = _hospedar(A, R) or _entrar(B, A, R) or _comecar_e_esperar(A, B, R)
        if erro:
            return False, erro
        return True, "START GAME levou os dois ao mapa, conectados, com o fantoche"
    finally:
        _limpar_sala(A, B, R)


# --- save do host para quem nao tem (Tarefa 5) --------------------------------------------------------
NOMES_SAVE = ["HK Autosave Slot"] + ["HK GameSlot %d" % i for i in range(1, 5)]
LIXO_SLOT1 = b"isto nao e um save do jogo\n" * 4   # ocupa o slot 1 sem ser save: o baixado tem que ir para o 2


def _pasta_dados(g):
    """data/ da copia. So dentro de teste_copias (ou da pasta temporaria do mundo falso)."""
    raiz = Path(g.pasta).resolve()
    if not any(str(raiz).lower().startswith(str(Path(b).resolve()).lower()) for b in (COPIAS, tempfile.gettempdir())):
        raise Falhou("pasta fora de teste_copias: %s" % raiz)
    return raiz / "data"


def _cabecalho_ok(b):
    return len(b) >= 0x34 and b[:4] == b"TC01" and (struct.unpack_from("<I", b, 4)[0] >> 16) == 6


def _save_mais_recente(g):
    """Bytes do save que o Continue de g carrega (o de FILETIME maior), ou None."""
    melhor, quando = None, -1
    for n in NOMES_SAVE:
        f = _pasta_dados(g) / n
        if f.is_file():
            b = f.read_bytes()
            if _cabecalho_ok(b) and struct.unpack_from("<Q", b, 8)[0] >= quando:
                melhor, quando = b, struct.unpack_from("<Q", b, 8)[0]
    return melhor


def _hashes(d):
    return {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in d.iterdir() if f.is_file()}


class _SemSaves:
    """A copia g fica sem save (os de verdade vao para data/_guardado) e com um arquivo que nao e save no slot 1.
    No fim apaga o que o teste criou e devolve os saves. So mexe em teste_copias."""
    def __init__(self, g, R):
        self.g, self.R = g, R

    def __enter__(self):
        d = _pasta_dados(self.g)
        if (d / "_guardado").exists():
            self._restaurar()              # sobra de uma rodada que caiu no meio
        (d / "_guardado").mkdir()
        for n in NOMES_SAVE:
            if (d / n).exists():
                shutil.move(str(d / n), str(d / "_guardado" / n))
        (d / "HK GameSlot 1").write_bytes(LIXO_SLOT1)
        self.g.exec("menu recarregar_saves")
        esperar(lambda: _menu(self.g).get("saveContinuar") == -1, 15, relogio=self.R)
        return self

    def __exit__(self, *exc):
        self._restaurar()
        return False

    def _restaurar(self):
        d = _pasta_dados(self.g)
        for f in list(d.iterdir()):
            if f.is_file() and (f.name in NOMES_SAVE or (f.name.startswith("HK ") and f.suffix == ".tmp")):
                f.unlink()
        guard = d / "_guardado"
        if guard.exists():
            for f in list(guard.iterdir()):
                shutil.move(str(f), str(d / f.name))
            guard.rmdir()
        self.g.exec("menu recarregar_saves")
        esperar(lambda: _menu(self.g).get("saveContinuar", -1) >= 0, 15, relogio=self.R)


def t_menu_save_baixado(A, B, R):
    """B sem save entra na sala de A e baixa o save mais recente de A. A 1a vez chega corrompida (de proposito)
    e tem que ser recusada; a 2a grava no 1o slot vazio (o 2: o slot 1 tem um arquivo que nao e save), igual
    byte a byte, sem mexer nos outros arquivos. O jogo de B passa a ver o save e o START GAME leva os dois ao mapa."""
    esperado = _save_mais_recente(A)
    if not esperado:
        return False, "o host nao tem save para mandar (%s)" % _pasta_dados(A)
    with _SemSaves(B, R):
        try:
            d = _pasta_dados(B)
            antes = _hashes(d)
            A.exec("menu save_corromper 1")
            erro = _hospedar(A, R) or _entrar(B, A, R)
            if erro:
                return False, erro
            ok, _ = esperar(lambda: _menu(B).get("saveSlot", 0) != 0 and _menu(B).get("progresso", -1) == -1, 60, relogio=R)
            m = _menu(B)
            if not ok:
                return False, "o save nao chegou em 60 s (progresso %s, aviso %r, falhas %s, arquivos %s)" % (
                    m.get("progresso"), m.get("aviso"), m.get("saveFalhas"), sorted(_hashes(d)))
            if m.get("saveSlot") != 2:
                return False, "o save foi gravado no slot %s (o 1 estava ocupado; tinha que ser o 2)" % m.get("saveSlot")
            depois = _hashes(d)
            mudou = [n for n in antes if antes[n] != depois.get(n)]
            if mudou:
                return False, "arquivos que ja existiam mudaram: %s" % mudou
            sobra = sorted(set(depois) - set(antes) - {"HK GameSlot 2"})
            if sobra:
                return False, "sobrou arquivo do download: %s" % sobra
            novo = (d / "HK GameSlot 2").read_bytes()
            if novo != esperado:
                return False, "o save gravado (%d bytes) nao e igual ao do host (%d bytes)" % (len(novo), len(esperado))
            if m.get("saveFalhas", 0) < 1:
                return False, "o save corrompido de proposito nao foi recusado (falhas %s)" % m.get("saveFalhas")
            if not esperar(lambda: _menu(B).get("saveContinuar") == 1, 10, relogio=R)[0]:
                return False, "o jogo do convidado nao ve o save novo (Continue no indice %s; o slot 2 e o 1)" % _menu(B).get("saveContinuar")
            if not _menu(A).get("podeComecar"):
                return False, "save baixado, mas o START GAME do host continua cinza"
            erro = _comecar_e_esperar(A, B, R)
            if erro:
                return False, erro
            return True, "save de %d bytes (1 corrompido recusado) gravado no slot 2, igual ao do host; START levou os dois ao mapa" % len(novo)
        finally:
            A.exec("menu save_corromper 0")
            _limpar_sala(A, B, R)


def t_menu_barra_download(A, B, R):
    """Download lento (4 KB/s): o progresso de B fica entre 0 e 1 e so sobe, a barra aparece nos dois e o
    START GAME do host fica cinza (apertar nao carrega). No fim: progresso -1, barra some e o START volta."""
    with _SemSaves(B, R):
        try:
            A.exec("menu save_kbps 4")
            erro = _hospedar(A, R) or _entrar(B, A, R)
            if erro:
                return False, erro
            amostras, apertou = [], False
            fim = R.agora() + 40
            while R.agora() < fim:
                mb, ma = _menu(B), _menu(A)
                pb = mb.get("progresso", -1)
                if pb < 0 and amostras:
                    break
                if pb >= 0:
                    amostras.append((pb, mb.get("barraVisivel"), ma.get("barraVisivel"), ma.get("podeComecar"), ma.get("progresso", -1)))
                    if not apertou and pb > 0.1:
                        apertou = True
                        _apertar(A, "START GAME")   # START cinza: nao pode carregar
                R.dormir(0.25)
            if len(amostras) < 3:
                return False, "poucas amostras do download (%d): a barra nao apareceu" % len(amostras)
            ps = [a[0] for a in amostras]
            if any(not (0.0 <= x <= 1.0) for x in ps) or any(y < x for x, y in zip(ps, ps[1:])):
                return False, "progresso fora de 0..1 ou voltou: %s" % [round(x, 2) for x in ps]
            if not all(a[1] and a[2] for a in amostras):
                return False, "a barra nao ficou visivel nos dois durante o download (%s)" % [(a[1], a[2]) for a in amostras[:5]]
            if any(a[3] for a in amostras):
                return False, "o START GAME do host ficou liberado durante o download"
            if any(a[4] < 0 for a in amostras):
                return False, "o host nao mostrou o progresso do amigo"
            if not apertou:
                return False, "o download acabou antes de 10%"
            if not _menu(A).get("tela"):
                return False, "START GAME cinza carregou o jogo durante o download"
            ok, _ = esperar(lambda: _menu(B).get("progresso", 0) == -1 and not _menu(B).get("barraVisivel")
                            and not _menu(A).get("barraVisivel") and _menu(A).get("podeComecar"), 15, relogio=R)
            if not ok:
                ma, mb = _menu(A), _menu(B)
                return False, "depois do download: progresso %s, barra %s/%s, START liberado %s" % (
                    mb.get("progresso"), ma.get("barraVisivel"), mb.get("barraVisivel"), ma.get("podeComecar"))
            return True, "%d amostras de %.2f a %.2f, barra nos dois, START cinza ate o fim" % (len(ps), ps[0], ps[-1])
        finally:
            A.exec("menu save_kbps 32")
            _limpar_sala(A, B, R)


def t_menu_host_sai_no_download(A, B, R):
    """No meio do download o host sai da sala: B volta a lista JOIN GAME com o aviso THE HOST LEFT THE LOBBY,
    sem gravar slot novo e sem .tmp."""
    with _SemSaves(B, R):
        try:
            A.exec("menu save_kbps 2")
            erro = _hospedar(A, R) or _entrar(B, A, R)
            if erro:
                return False, erro
            if not esperar(lambda: _menu(B).get("progresso", -1) > 0.05, 20, relogio=R)[0]:
                return False, "o download nao comecou (progresso %s)" % _menu(B).get("progresso")
            A.exec("menu sair_sala")
            ok, _ = esperar(lambda: _menu(B).get("telaLista") and _menu(B).get("aviso") == "THE HOST LEFT THE LOBBY", 15, relogio=R)
            m = _menu(B)
            if not ok:
                return False, "o convidado nao voltou a lista com o aviso (lista %s, aviso %r, progresso %s)" % (
                    m.get("telaLista"), m.get("aviso"), m.get("progresso"))
            d = _pasta_dados(B)
            sobra = sorted(f.name for f in d.iterdir() if f.is_file() and f.name != "HK GameSlot 1"
                           and (f.name in NOMES_SAVE or f.suffix == ".tmp"))
            if sobra:
                return False, "sobrou arquivo do download: %s" % sobra
            if (d / "HK GameSlot 1").read_bytes() != LIXO_SLOT1:
                return False, "o arquivo do slot 1 mudou"
            if m.get("progresso", -1) != -1:
                return False, "a barra continua (%s) depois que o host saiu" % m.get("progresso")
            return True, "host saiu no meio: convidado na lista com o aviso, sem slot novo nem .tmp"
        finally:
            A.exec("menu save_kbps 32")
            _limpar_sala(A, B, R)


def t_versao(A, B, R):
    """Um mod de outra versao tenta entrar no host: tem que ser recusado, com o motivo no status."""
    A.exec("host %d" % PORTA_JOGO)
    R.dormir(1.0)
    recusou, saida = A.netprobe_versao()
    st = A.state(["rede"])["rede"].get("status", "")
    if not recusou:
        return False, "o host aceitou um mod de outra versao (%s)" % saida
    if "versao" not in st.lower():
        return False, "recusou, mas o status do host nao diz por que (%s)" % st
    return True, "outra versao recusada; status do host: %s" % st


def _mundo(g):
    return g.state(["mundo"])["mundo"]


def _dif_hora(a, b):
    d = (a - b) % 86400.0
    return d - 86400.0 if d > 43200.0 else d


def _hhmm(s):
    s = int(s) % 86400
    return "%02d:%02d" % (s // 3600, (s // 60) % 60)


def t_mundo(A, B, R):
    """O host muda a hora e o clima: o convidado tem que ficar igual em poucos segundos."""
    a0, b0 = _mundo(A), _mundo(B)
    if not (a0.get("tem") and b0.get("tem")):
        return False, "hora/clima nao disponiveis (host %s, convidado %s)" % (a0.get("tem"), b0.get("tem"))
    alvo_h = ((a0["segundos"] / 3600.0) + 12.0) % 24.0   # 12 h de diferenca: impossivel coincidir sem a rede
    alvo_c = 2.0 if a0["clima"] < 1.0 else 0.0
    A.exec("hora %.2f" % alvo_h)
    A.exec("clima %.1f" % alvo_c)

    def mudou_no_host():
        a = _mundo(A)
        return abs(_dif_hora(a["segundos"], alvo_h * 3600.0)) < 600 and abs(a["clima"] - alvo_c) < 0.2 and a
    ok, _ = esperar(mudou_no_host, 3.0, relogio=R)
    if not ok:
        a = _mundo(A)
        return False, "o host nao mudou a hora/clima pelo console (hora %s, clima %.2f)" % (_hhmm(a["segundos"]), a["clima"])

    def igual():
        a, b = _mundo(A), _mundo(B)
        return abs(_dif_hora(a["segundos"], b["segundos"])) < 90 and abs(a["clima"] - b["clima"]) < 0.15 and (a, b)
    ok, ab = esperar(igual, 6.0, relogio=R)
    a, b = ab if ok else (_mundo(A), _mundo(B))
    if not ok:
        return False, "convidado diferente do host depois de 6 s: hora %s x %s, clima %.2f x %.2f (recebidos %d)" % (
            _hhmm(a["segundos"]), _hhmm(b["segundos"]), a["clima"], b["clima"], b["recebidos"])
    return True, "o convidado copiou o host: hora %s, clima %.2f (diferenca %.0f s de jogo)" % (
        _hhmm(b["segundos"]), b["clima"], abs(_dif_hora(a["segundos"], b["segundos"])))


def t_marcador(A, B, R):
    """O nome do amigo e calculado nos dois jogos, com a camera certa e a posicao certa do amigo."""
    real = dist(A.state(["jogo"])["jogo"]["pos"], B.state(["jogo"])["jogo"]["pos"])
    partes = []
    for g, rot in ((A, "host"), (B, "convidado")):
        def pronto():
            m = g.state(["marcador"])["marcador"]
            return m["camera"] and m["temAmigo"] and m
        ok, m = esperar(pronto, 5.0, relogio=R)
        m = m or g.state(["marcador"])["marcador"]
        if not ok:
            return False, "%s: sem nome do amigo (camera %s, amigo %s)" % (rot, m["camera"], m["temAmigo"])
        ex, ey, ew = m["eu"]
        if not (ew > 0 and abs(ex) < 0.6 and abs(ey) < 0.9):
            return False, "%s: projecao da camera errada (o proprio jogador cai em %.2f %.2f, w %.2f)" % (rot, ex, ey, ew)
        if abs(m["dist"] - real) > 2.0:
            return False, "%s: distancia do amigo %.1f m, mas os jogadores estao a %.1f m" % (rot, m["dist"], real)
        partes.append("%s: amigo a %.1f m, jogador na tela em %.2f %.2f" % (rot, m["dist"], ex, ey))
    return True, "; ".join(partes)


def t_queda(A, B, R):
    """A internet do convidado cai por 8 s (simulador do mod): a conexao tem que aguentar e o fantoche voltar a seguir."""
    B.exec("caos queda 8")
    c = _caos(B)
    if not c.get("emQueda"):
        return False, "o simulador nao entrou em queda (%s)" % c
    t0, caiu = R.agora(), None
    while R.agora() - t0 < 11.0:
        if not (A.eval("rede.conectado") and B.eval("rede.conectado")):
            caiu = R.agora() - t0
            break
        R.dormir(0.5)
    c = _caos(B)
    descartados = int(c.get("envPerdidos", 0) + c.get("recPerdidos", 0))
    if not REDE:
        B.exec("caos 0")
    if caiu is not None:
        return False, "a conexao caiu %.1f s depois do inicio da queda de 8 s" % caiu

    def voltou():
        ra, rb = A.state(["rede"])["rede"], B.state(["rede"])["rede"]
        return ra.get("msSemPacote", 1e9) < 1000 and rb.get("msSemPacote", 1e9) < 1000
    ok, _ = esperar(voltou, 6.0, relogio=R)
    if not ok:
        return False, "continua conectado, mas os pacotes nao voltaram 6 s depois da queda"
    ok, _ = esperar(lambda: A.eval("fantoche.vivo") and B.eval("fantoche.vivo"), 15.0, relogio=R)
    if not ok:
        return False, "o fantoche nao voltou depois da queda"
    ok, m = _segue(A, B, R, "host")
    if not ok:
        return False, "depois da queda: " + m
    return True, "aguentou 8 s sem rede (%d pacotes descartados); depois: %s" % (descartados, m)


# --- placar do TAB (Tarefa 2: dados) ---------------------------------------------------------------
def _pausa(g):
    st = g.state(["pausaMenu"])
    if "pausaMenu" not in st:
        raise Falhou("sem secao pausaMenu na ponte")
    return st["pausaMenu"]


def t_pausa_original(A, B, R):
    """Esc no mapa abre o menu de pausa no formato do jogo original: lista a esquerda (164, 229 no palco 1920x1080),
    PAUSED 暂停 no alto a esquerda, sem o dinheiro do canto e sem o escuro com desfoque. Esc de novo fecha."""
    for g, quem in ((A, "host"), (B, "convidado")):
        g.exec("teste tecla esc")
        try:
            if not esperar(lambda: _pausa(g)["aberto"] and _pausa(g)["aplicado"], 4.0, relogio=R)[0]:
                p = _pausa(g)
                return False, "%s: o menu de pausa nao abriu no formato novo (aberto %s, aplicado %s)" % (quem, p["aberto"], p["aplicado"])
            R.dormir(0.5)
            p = _pausa(g)
            if abs(p["lista"][0] - 164) > 1 or abs(p["lista"][1] - 229) > 1:
                return False, "%s: lista em %s (esperava 164, 229)" % (quem, p["lista"])
            if abs(p["titulo"][0] + 458) > 1 or abs(p["titulo"][1] + 359) > 1:
                return False, "%s: PAUSED fora do canto (mc_inner em %s)" % (quem, p["titulo"])
            if p["infoY"] > -1000:
                return False, "%s: o dinheiro do canto continua no menu (y %s)" % (quem, p["infoY"])
            if p["passesEfeito"] != 0:
                return False, "%s: o escuro com desfoque continua (%s passes)" % (quem, p["passesEfeito"])
            if p["filtroLigado"]:
                return False, "%s: o filtro vermelho da pausa continua ligado" % quem
            if abs(p["cchar"][0] - 309) > 2 or abs(p["cchar"][1] - 106.5) > 2:
                return False, "%s: 暂停 fora do lugar (mc_cchar em %s, esperava 309, 106.5)" % (quem, p["cchar"])
        finally:
            g.exec("teste tecla esc")
        if not esperar(lambda: not _pausa(g)["aberto"], 3.0, relogio=R)[0]:
            return False, "%s: Esc nao fechou o menu de pausa" % quem
    return True, "menu de pausa no formato original nos dois: lista e PAUSED a esquerda, sem dinheiro, sem desfoque"


def t_pausa_arte(A, B, R):
    """Esc no mapa: atras da lista da pausa a fenix em tinta do jogo (TATTOO_PHOENIX, 60 quadros) se desenha aos
    poucos: o quadro anda de 0 ate 59 e fica no ultimo; o desenho fica atras da lista (164, 229 no palco
    1920x1080), translucido. Esc fecha e o desenho some."""
    g = A
    arte = lambda: _pausa(g).get("arte") or {}
    g.exec("teste tecla esc")
    try:
        if not esperar(lambda: _pausa(g)["aberto"], 4.0, relogio=R)[0]:
            return False, "o menu de pausa nao abriu"
        if arte().get("texturas") != 60:
            return False, "faltam os quadros da fenix em sdcoop_ui (%s de 60; rode tools/graficos_do_jogo.py)" % arte().get("texturas")
        q0 = arte().get("quadro", 99)
        if q0 >= 59:
            return False, "o desenho ja apareceu pronto (quadro %s): sem a animacao de ir desenhando" % q0
        if not esperar(lambda: arte().get("quadro") == 59 and arte().get("visivel"), 5.0, relogio=R)[0]:
            return False, "a animacao do desenho nao chegou ao fim (arte %s)" % arte()
        r = arte().get("ret") or [0, 0, 0, 0]
        if not (r[0] <= 190 and r[2] >= 560 and r[1] <= 260 and r[3] >= 640):
            return False, "o desenho nao fica atras da lista (ret %s no palco; lista em 164, 229)" % r
        op = arte().get("opacidade", 0)
        if not 0.2 <= op <= 0.7:
            return False, "opacidade do desenho fora de 0,2..0,7 (%s)" % op
    finally:
        g.exec("teste tecla esc")
    if not esperar(lambda: not _pausa(g)["aberto"] and not arte().get("visivel"), 3.0, relogio=R)[0]:
        return False, "o desenho continua com a pausa fechada (arte %s)" % arte()
    return True, "a fenix se desenha atras da lista (quadros 0..59, ret %s, opacidade %.2f) e some ao fechar" % (r, op)


def t_pausa_escuro(A, B, R):
    """Esc no mapa: degrade escuro da borda esquerda ate um pouco antes do meio da tela (35% a 50% da largura),
    escuro sem exagero na borda (alfa 0,35 a 0,7) e sumindo aos poucos; Esc fecha e o escuro some."""
    g = A
    esc = lambda: _pausa(g).get("escuro") or {}
    g.exec("teste tecla esc")
    try:
        if not esperar(lambda: _pausa(g)["aberto"] and esc().get("visivel"), 4.0, relogio=R)[0]:
            return False, "o degrade escuro nao apareceu com a pausa aberta (escuro %s)" % esc()
        e = esc()
        if not 0.35 <= e.get("alfaBorda", 0) <= 0.7:
            return False, "escuro da borda fora de 0,35..0,7 (%s)" % e.get("alfaBorda")
        if not 0.35 <= e.get("ate", 0) <= 0.5:
            return False, "o degrade nao termina um pouco antes do meio (ate %s da largura)" % e.get("ate")
    finally:
        g.exec("teste tecla esc")
    if not esperar(lambda: not _pausa(g)["aberto"] and not esc().get("visivel"), 3.0, relogio=R)[0]:
        return False, "o escuro continua com a pausa fechada (escuro %s)" % esc()
    return True, "degrade escuro na pausa: borda %.2f sumindo ate %.0f%% da largura" % (e["alfaBorda"], e["ate"] * 100)


def t_pausa_porta(A, B, R):
    """Esc no mapa: cada opcao da lista e uma porta entreaberta (giro Y ~ -30 graus: o dono viu +30 como "virada
    para a frente" e pediu a porta aberta para tras; dobradica na esquerda), com perspectiva (_perspfov 70..100; com 40-55 quase nao aparece; 38 graus com 90 fica
    ilegivel). So a selecionada (o mouse em cima ja seleciona, ou o teclado) fecha ate ficar reta, rapido e suave;
    as outras ficam paradas, mesmo com o mouse perto (o dono nao quer onda nem animacao constante)."""
    g = A
    porta = lambda: _pausa(g).get("porta") or {}
    rots = lambda: [s["rot"] for s in porta().get("slots", [])]

    def portas_ok(sel):
        pt, r = porta(), rots()
        a = abs(pt.get("abertura") or 0)
        return (pt.get("visivel") and len(r) >= 3 and 0 <= sel < len(r) and abs(r[sel]) <= 3
                and all(abs(x) >= a - 3 for i, x in enumerate(r) if i != sel))

    g.exec("teste pausamouse fora")
    g.exec("teste tecla esc")
    try:
        if not esperar(lambda: portas_ok(porta().get("selecionado", -1)), 4.0, relogio=R)[0]:
            return False, "as portas nao ficaram entreabertas, so a selecionada reta (porta %s)" % porta()
        pt = porta()
        if not -40 <= pt.get("abertura", 0) <= -20:
            return False, "abertura da porta fora de -40..-20 graus (%s; o dono pediu a porta aberta para tras)" % pt.get("abertura")
        if not 70 <= (pt.get("perspectiva") or 0) <= 100:
            return False, "perspectiva da lista fora de 70..100 (_perspfov %s; baixo: o giro so estreita; alto: ilegivel)" % pt.get("perspectiva")
        s = pt["selecionado"]
        g.exec("teste tecla baixo")
        if not esperar(lambda: porta().get("selecionado", s) != s and portas_ok(porta()["selecionado"]), 2.0, relogio=R)[0]:
            return False, "a porta nao fechou ao selecionar ou a antiga nao abriu (porta %s)" % porta()
        passo = porta().get("maiorPasso", 0)
        if not 0 < passo <= 20:
            return False, "a porta pulou ou nao animou (passo %.1f graus num quadro)" % passo
        pt = porta()
        sel, n = pt["selecionado"], len(pt["slots"])
        k = next((i for i in range(n - 1) if i != sel and i + 1 != sel), None)
        if k is None:
            return False, "lista curta demais para testar o mouse (%d opcoes)" % n
        g.exec("teste pausamouse %.1f" % pt["slots"][k]["centro"])
        esperar(lambda: False, 0.6, relogio=R)
        if not portas_ok(sel):
            return False, "o mouse (sem selecionar) mexeu nas portas %d/%d: so a selecionada pode girar (giros %s)" % (k, k + 1, rots())
        viz = rots()[k + 1]
    finally:
        g.exec("teste pausamouse off")
        g.exec("teste tecla esc")
    if not esperar(lambda: not porta().get("visivel"), 3.0, relogio=R)[0]:
        return False, "as portas continuam com a pausa fechada (porta %s)" % porta()
    return True, "portas na pausa: abertura %.0f graus, so a selecionada fecha (vizinha do mouse %.0f graus), passo max %.1f" % (
        pt["abertura"], viz, passo)


def _placar(g):
    st = g.state(["placar"])
    if "placar" not in st:
        raise Falhou("sem secao placar na ponte")
    return st["placar"]


def _status_placar(g):
    return [l["status"] for l in _placar(g)["linhas"]]


def t_placar_dados(A, B, R):
    """Placar do TAB: os dois jogos tem as 2 linhas (host primeiro, mesmos nomes), cada uma com o dinheiro de
    verdade do dono, o ping e CONNECTED. Dinheiro novo do host chega no convidado em <= 2 s."""
    din0 = A.eval("jogo.dinheiro"), B.eval("jogo.dinheiro")
    if din0[0] is None or din0[1] is None:
        return False, "o mod nao leu o dinheiro do jogador (host %s, convidado %s)" % din0
    try:
        A.exec("teste dinheiro 12450")
        B.exec("teste dinheiro 8900")

        def confere(esp_a, esp_b):
            la, lb = _placar(A)["linhas"], _placar(B)["linhas"]
            if len(la) != 2 or len(lb) != 2:
                return "linhas: host %d, convidado %d" % (len(la), len(lb))
            na, nb = [l["nome"] for l in la], [l["nome"] for l in lb]
            if na != nb or not all(na):
                return "nomes diferentes: host %s, convidado %s" % (na, nb)
            if not (la[0]["local"] and not la[1]["local"] and lb[1]["local"] and not lb[0]["local"]):
                return "o host nao esta em primeiro (local: host %s, convidado %s)" % ([l["local"] for l in la], [l["local"] for l in lb])
            for quem, ls in (("host", la), ("convidado", lb)):
                if [l["dinheiro"] for l in ls] != [esp_a, esp_b]:
                    return "dinheiro no %s: %s (esperado %s)" % (quem, [l["dinheiro"] for l in ls], [esp_a, esp_b])
                if not all(isinstance(l["ping"], (int, float)) and 0 <= l["ping"] < 1000 for l in ls):
                    return "ping no %s: %s" % (quem, [l["ping"] for l in ls])
                if [l["status"] for l in ls] != ["CONNECTED", "CONNECTED"]:
                    return "status no %s: %s" % (quem, [l["status"] for l in ls])
            return ""
        ok, m = esperar(lambda: confere(12450, 8900) == "" or None, 4.0, relogio=R)
        if not ok:
            return False, confere(12450, 8900)
        A.exec("teste dinheiro 12950")
        t0 = R.agora()
        ok, _ = esperar(lambda: confere(12950, 8900) == "" or None, 2.5, relogio=R)
        if not ok:
            return False, "o dinheiro novo do host nao chegou no convidado em 2 s: " + confere(12950, 8900)
        return True, "2 linhas iguais nos dois, dinheiro de cada um, ping e CONNECTED; +500 chegou em %.1f s" % (R.agora() - t0)
    finally:
        A.exec("teste dinheiro %d" % din0[0])
        B.exec("teste dinheiro %d" % din0[1])


def t_placar_queda(A, B, R):
    """Internet do convidado cai por 8 s: em <= 6 s a linha do amigo vira DISCONNECTED nos dois lados (a sua
    continua CONNECTED) e depois volta a CONNECTED."""
    B.exec("caos queda 8")
    try:
        ok, _ = esperar(lambda: _status_placar(A) == ["CONNECTED", "DISCONNECTED"] and _status_placar(B) == ["DISCONNECTED", "CONNECTED"], 6.5, relogio=R)
        if not ok:
            return False, "a linha do amigo nao virou DISCONNECTED em 6 s (host %s, convidado %s)" % (_status_placar(A), _status_placar(B))
        ok, _ = esperar(lambda: _status_placar(A) == ["CONNECTED", "CONNECTED"] and _status_placar(B) == ["CONNECTED", "CONNECTED"], 12.0, relogio=R)
        if not ok:
            return False, "nao voltou a CONNECTED depois da queda (host %s, convidado %s)" % (_status_placar(A), _status_placar(B))
        return True, "DISCONNECTED nos dois lados durante a queda e CONNECTED depois"
    finally:
        if not REDE:
            B.exec("caos 0")


def _campos_linha(l):
    """Linha do placar como o quadro desenha: NOME | $12,450 | 38 ms | CONNECTED (dinheiro sem valor = -)."""
    din = "$" + format(int(l["dinheiro"]), ",") if l["dinheiro"] is not None else "-"
    ping = "-" if l["status"] == "SOLO" else "%d ms" % int(l["ping"])
    return [l["nome"].upper(), din, ping, l["status"]]


def t_placar_tela(A, B, R):
    """Quadro do placar: abre e fecha pelo console, com as 7 texturas do jogo carregadas e as 2 linhas do placar
    desenhadas, num quadro pequeno no canto superior esquerdo, letra de um tamanho so e espaco de foto
    por jogador; com ele aberto as teclas continuam indo para o jogo."""
    for g, quem in ((A, "host"), (B, "convidado")):
        g.exec("placar abrir")
        try:
            ok, _ = esperar(lambda: _placar(g)["aberto"] and _placar(g)["quadros"] > 5, 3.0, relogio=R)
            if not ok:
                p = _placar(g)
                return False, "%s: o placar nao abriu (aberto %s, quadros %s)" % (quem, p.get("aberto"), p.get("quadros"))
            p = _placar(g)
            if p["titulo"] != "PLAYERS IN SESSION":
                return False, "%s: titulo do quadro %r" % (quem, p["titulo"])
            if p["texturas"] != 7:
                return False, "%s: %d de 7 texturas do jogo carregadas" % (quem, p["texturas"])
            tela, esp = [x.split(" | ") for x in p["linhasNaTela"]], [_campos_linha(l) for l in p["linhas"]]
            if len(tela) != 2 or len(esp) != 2 or any(len(t) != 4 for t in tela):
                return False, "%s: linhas na tela %s (placar %s)" % (quem, p["linhasNaTela"], esp)
            for t, e in zip(tela, esp):
                if [t[0], t[1], t[3]] != [e[0], e[1], e[3]] or not re.fullmatch(r"\d+ ms", t[2]):
                    return False, "%s: na tela %s, no placar %s" % (quem, p["linhasNaTela"], [" | ".join(x) for x in esp])
            x0, y0, x1, y1 = p["retangulo"]
            if not (0 <= x0 < 0.03 and 0 <= y0 < 0.05 and x1 < 0.3 and y1 < 0.2):
                return False, "%s: o quadro nao e pequeno no canto superior esquerdo (%.2f %.2f %.2f %.2f)" % (quem, x0, y0, x1, y1)
            if len(set(p["tamanhosLetra"])) != 1:
                return False, "%s: letras de tamanhos diferentes no quadro %s" % (quem, sorted(set(p["tamanhosLetra"])))
            if p["fotos"] != 2:
                return False, "%s: %s espacos de foto (esperava 1 por jogador)" % (quem, p["fotos"])
            if p.get("animInicio") is None or p["animInicio"] > 0.5:
                return False, "%s: o quadro nao abriu com animacao (no 1o quadro ja estava em %s)" % (quem, p.get("animInicio"))
            if not esperar(lambda: _placar(g)["anim"] >= 1.0, 2.0, relogio=R)[0]:
                return False, "%s: a animacao de abrir nao terminou em 2 s (%s)" % (quem, _placar(g)["anim"])
            t0 = p["teclasPassadas"]
            g.exec("teste tecla k")
            ok, _ = esperar(lambda: _placar(g)["teclasPassadas"] >= t0 + 2, 2.0, relogio=R)
            if not ok:
                return False, "%s: com o placar aberto a tecla nao chegou ao jogo" % quem
        finally:
            g.exec("placar fechar")
        if not esperar(lambda: not _placar(g)["aberto"], 2.0, relogio=R)[0]:
            return False, "%s: o placar nao fechou" % quem
        q = _placar(g)["quadros"]
        R.dormir(0.5)
        if _placar(g)["quadros"] != q:
            return False, "%s: fechado, mas continua desenhando" % quem
    if hasattr(A, "b"):   # jogo de verdade: print do quadro aberto (docs/prints/placar_tab.png)
        A.exec("placar abrir")
        R.dormir(1.0)
        try:
            A.b.screenshot()
            R.dormir(1.0)
            prints = sorted(A.pasta.glob("sdcoop_print*.bmp"), key=lambda x: x.stat().st_mtime)
            if prints:
                shutil.copy2(prints[-1], A.pasta / "sdcoop_placar.bmp")   # o print do fim da suite escreve por cima
        except Exception:
            pass
        A.exec("placar fechar")
    return True, "abre e fecha nos dois, 7 texturas, 2 linhas iguais ao placar, quadro no canto, letra unica, teclas vao para o jogo"


def t_placar_tab(A, B, R):
    """TAB segurado abre o placar e soltar fecha, nos dois jogos; perder o foco com TAB segurado fecha; apertar e
    soltar rapido varias vezes termina fechado; fora de sessao o TAB tambem abre, so com este jogador (SOLO)."""
    for g, quem in ((B, "convidado"), (A, "host")):
        g.exec("teste tecla tab baixo")
        if not esperar(lambda: _placar(g)["aberto"], 3.0, relogio=R)[0]:
            return False, "%s: TAB segurado nao abriu o placar" % quem
        g.exec("teste tecla tab cima")
        if not esperar(lambda: not _placar(g)["aberto"], 2.0, relogio=R)[0]:
            g.exec("placar fechar")
            return False, "%s: soltar o TAB nao fechou o placar" % quem
    B.exec("teste tecla tab baixo")
    esperar(lambda: _placar(B)["aberto"], 3.0, relogio=R)
    B.exec("teste foco perder")
    if not esperar(lambda: not _placar(B)["aberto"], 2.0, relogio=R)[0]:
        B.exec("placar fechar")
        return False, "perder o foco com TAB segurado nao fechou o placar"
    for _ in range(4):
        B.exec("teste tecla tab baixo")
        B.exec("teste tecla tab cima")
    R.dormir(1.0)
    if _placar(B)["aberto"]:
        B.exec("placar fechar")
        return False, "depois de apertar e soltar TAB rapido 4 vezes, o placar ficou aberto"
    B.exec("desconectar")
    esperar(lambda: not B.eval("rede.conectado"), 5.0, relogio=R)
    try:
        B.exec("teste tecla tab baixo")
        aberto = esperar(lambda: _placar(B)["aberto"], 3.0, relogio=R)[0]
        linhas = [(l["local"], l["status"]) for l in _placar(B)["linhas"]]
        B.exec("teste tecla tab cima")
        B.exec("placar fechar")
        if not aberto:
            return False, "fora de sessao o TAB nao abriu o placar"
        if linhas != [(True, "SOLO")]:
            return False, "fora de sessao o placar devia ter so este jogador (SOLO): %s" % linhas
    finally:
        extra = _garantir_conexao(A, B, R)
    return True, "TAB abre/fecha nos dois, foco perdido fecha, TAB rapido termina fechado, fora de sessao abre so com voce" + extra


def t_dinheiro_hud(A, B, R):
    """O dinheiro do jogador fica sempre na tela, logo abaixo do minimapa (canto inferior esquerdo),
    com o icone do jogo e o valor certo; muda junto quando o dinheiro muda."""
    for g, quem in ((A, "host"), (B, "convidado")):
        if not esperar(lambda: _placar(g)["dinheiroHud"]["visivel"], 3.0, relogio=R)[0]:
            return False, "%s: o dinheiro nao aparece abaixo do minimapa" % quem
        d = _placar(g)["dinheiroHud"]
        x0, y0, x1, y1 = d["ret"]
        if not (y0 > 0.88 and y1 <= 1.0 and x1 < 0.4):
            return False, "%s: o dinheiro nao esta abaixo do minimapa (%.2f %.2f %.2f %.2f)" % (quem, x0, y0, x1, y1)
        din = g.eval("jogo.dinheiro")
        if d["texto"] != "HK $" + format(int(din), ","):
            return False, "%s: mostra %r com dinheiro %s" % (quem, d["texto"], din)
        g.exec("teste dinheiro %d" % (int(din) + 250))
        try:
            ok, _ = esperar(lambda: _placar(g)["dinheiroHud"]["texto"] == "HK $" + format(int(din) + 250, ","), 2.0, relogio=R)
            if not ok:
                return False, "%s: depois de +250 mostra %r" % (quem, _placar(g)["dinheiroHud"]["texto"])
        finally:
            g.exec("teste dinheiro %d" % int(din))
    return True, "dinheiro abaixo do minimapa nos dois, valor certo e acompanha a mudanca"


def t_mapa_m(A, B, R):
    """No mapa o TAB e do placar: a tecla M vai ao jogo como TAB (abre o mapa) e nao abre o placar,
    em sessao e fora dela."""
    for g, quem in ((A, "host"), (B, "convidado")):
        n0 = _placar(g)["mParaMapa"]
        g.exec("teste tecla m")
        if not esperar(lambda: _placar(g)["mParaMapa"] == n0 + 1, 2.0, relogio=R)[0]:
            return False, "%s: em sessao o M nao foi mandado ao jogo como TAB (%s -> %s)" % (quem, n0, _placar(g)["mParaMapa"])
        if _placar(g)["aberto"]:
            g.exec("placar fechar")
            return False, "%s: o M abriu o placar" % quem
        g.exec("teste tecla esc")   # fecha o mapa
        R.dormir(1.0)
    B.exec("desconectar")
    esperar(lambda: not B.eval("rede.conectado"), 5.0, relogio=R)
    try:
        n0 = _placar(B)["mParaMapa"]
        B.exec("teste tecla m")
        if not esperar(lambda: _placar(B)["mParaMapa"] == n0 + 1, 2.0, relogio=R)[0]:
            return False, "fora de sessao o M nao foi mandado ao jogo como TAB"
        B.exec("teste tecla esc")
        R.dormir(1.0)
    finally:
        extra = _garantir_conexao(A, B, R)
    return True, "o M vai como TAB nos dois, em sessao e fora dela, e nao abre o placar" + extra


def _velocidades(amostras):
    """Maior velocidade (m/s) entre amostras (t, pos) separadas por >= 0,4 s."""
    v = 0.0
    for i in range(len(amostras)):
        for j in range(i + 1, len(amostras)):
            dt = amostras[j][0] - amostras[i][0]
            if dt >= 0.4:
                v = max(v, dist(amostras[i][1], amostras[j][1]) / dt)
                break
    return v


def _reagiu(A, R, a0, segundos=5.0):
    """Segue o ultimo NPC que apanhou (alvoPos no host): maior velocidade e se ele bateu no fantoche."""
    amostras = []
    fim = R.agora() + segundos
    c = _cb(A)
    ia = {"iaAtacante": set(), "iaProdutor": set(), "iaAmeaca": set()}
    while R.agora() < fim:
        c = _cb(A)
        if "alvoPos" in c:
            amostras.append((R.agora(), c["alvoPos"]))
        for k in ia:
            ia[k].add(c.get(k, 0))
        R.dormir(0.25)
    nomes = {0: "-", 1: "fantoche", 2: "jogador", 3: "outro"}
    c["ia"] = "atacante %s, produtor %s, ameaca %s" % tuple("/".join(nomes[x] for x in sorted(ia[k])) for k in ("iaAtacante", "iaProdutor", "iaAmeaca"))
    return _velocidades(amostras), c["danosEnviados"] > a0["danosEnviados"], c


def t_reacao(A, B, R):
    """O convidado bate num NPC: no host a IA tem que ser avisada (estimulo) e o NPC tem que reagir (fugir ou revidar)."""
    antes = {}
    for _ in range(3):   # velocidade de cada NPC do host antes do golpe (um que ja corre nao prova nada)
        for k in A.state(["npcs"])["npcs"]["doHost"]:
            antes.setdefault(k["uid"], []).append((R.agora(), k["pos"]))
        R.dormir(0.3)
    a0 = _cb(A)
    B.exec("teste golpe 5")
    ok, _ = esperar(lambda: _cb(A)["golpesAplicados"] > a0["golpesAplicados"], 4.0, relogio=R)
    if not ok:
        return False, "o golpe do convidado nao foi aplicado no host (veja o teste golpe)"
    c = _cb(A)
    if c.get("estimulos", 0) <= a0.get("estimulos", 0):
        return False, "golpe aplicado no NPC %s, mas a IA nao foi avisada (nenhum estimulo de ataque)" % c["alvoUid"]
    uid = c["alvoUid"]
    v0 = _velocidades(antes.get(uid, []))
    if v0 > 2.5:
        return False, "o NPC %s ja corria antes do golpe (%.1f m/s): teste inconclusivo" % (uid, v0)
    v, revidou, c = _reagiu(A, R, a0)
    if v < 2.5 and not revidou:
        # Comparacao: o mesmo golpe com o jogador do host como agressor (e com o fantoche, sem passar pela rede).
        comp = []
        for quem, rot in ((1, "jogador do host"), (2, "fantoche no host")):
            b0 = _cb(A)
            A.exec("teste reacao %d" % quem)
            R.dormir(0.3)
            vq, rq, cq = _reagiu(A, R, b0)
            comp.append("%s %s (%.1f m/s; IA: %s)" % (rot, "reagiu" if vq >= 2.5 or rq else "nao reagiu", vq, cq.get("ia")))
        return False, ("o NPC %s levou o golpe e nao reagiu (velocidade maxima %.1f m/s, nao bateu no fantoche; IA: %s; "
                       "faccao fantoche %s, jogador %s). Comparacao: %s") % (
            uid, v, c.get("ia"), c.get("faccaoFantoche"), c.get("faccaoJogador"), "; ".join(comp))
    return True, "o NPC %s reagiu ao convidado: %s (antes %.1f m/s; faccao do fantoche %s, jogador %s)" % (
        uid, "revidou no fantoche" if revidou else "correu a %.1f m/s" % v, v0, c.get("faccaoFantoche"), c.get("faccaoJogador"))


def t_roupa(A, B, R):
    """Os bonecos do convidado tem que nascer com a mesma roupa do NPC do host (TrueCrowd)."""
    B.exec("npcs refazer")
    R.dormir(1.0)
    ok, _ = esperar(lambda: B.eval("npcs.bonecosVivos") > 0, 25, relogio=R)
    if not ok:
        return False, "o convidado nao recriou os bonecos em 25 s"
    melhor = (0, 0, [])
    fim = R.agora() + 12.0
    while R.agora() < fim:
        na, nb = A.state(["npcs"])["npcs"], B.state(["npcs"])["npcs"]
        roupa_host = {k["uid"]: k.get("roupa", 0) for k in na["doHost"] if k.get("roupa")}
        iguais = total = 0
        dif = []
        for bo in nb["bonecos"]:
            if "pos" not in bo or not bo.get("roupa") or bo["uid"] not in roupa_host:
                continue
            total += 1
            if bo["roupa"] == roupa_host[bo["uid"]]:
                iguais += 1
            else:
                dif.append(bo["uid"])
        if total and (iguais > melhor[0] or (iguais == melhor[0] and total < melhor[1]) or melhor[1] == 0):
            melhor = (iguais, total, dif)
        if total >= 2 and iguais >= 0.8 * total:
            return True, "%d de %d bonecos com a mesma roupa do NPC do host (%s vestidos, %s sem conjunto aqui)" % (
                iguais, total, nb.get("roupasAplicadas"), nb.get("roupasSemSet"))
        R.dormir(0.5)
    iguais, total, dif = melhor
    if total == 0:
        return False, "nenhum boneco com roupa para comparar (host mandou %s roupas)" % A.eval("npcs.roupasEnviadas")
    nb = B.state(["npcs"])["npcs"]
    return False, "so %d de %d bonecos com a roupa do host (diferentes: %s; vestidos %s, sem conjunto %s)" % (
        iguais, total, ",".join(dif[:4]), nb.get("roupasAplicadas"), nb.get("roupasSemSet"))


def t_animacao_npc(A, B, R):
    """Todos os bonecos animam (antes so os 8 mais perto; os outros deslizavam) e o host forca a animacao cheia deles."""
    ok, _ = esperar(lambda: B.eval("npcs.bonecosVivos") > 0, 25, relogio=R)
    if not ok:
        return False, "o convidado nao tem bonecos de NPC"
    com = total = 0
    lod = 0
    for _ in range(8):
        nb = B.state(["npcs"])["npcs"]
        for bo in nb["bonecos"]:
            if "pos" in bo:
                total += 1
                com += 1 if bo.get("comPose") else 0
        lod = max(lod, A.state(["npcs"])["npcs"].get("lodForcados", 0))
        R.dormir(0.5)
    env = A.eval("npcs.enviados")
    if lod == 0:
        return False, ("o host nao forcou a animacao cheia de nenhum NPC mandado (%d mandados): "
                       "longe da camera dele eles animam devagar") % env
    if total == 0 or com < 0.9 * total:
        return False, "so %d de %d amostras de bonecos com animacao" % (com, total)
    return True, "%d de %d amostras de bonecos com animacao; host forca a animacao de %d NPCs" % (com, total, lod)


def t_regiao(A, B, R):
    """Jogadores longe: cada jogo simula os NPCs em volta do proprio jogador. Perto de novo: o host volta a mandar.
    A distancia de separar e baixada para 0,5 m (sem teleporte: os dois ficam onde estao)."""
    for g in (A, B):
        g.exec("npcs separa 0.5")
    try:
        ok, _ = esperar(lambda: A.eval("npcs.separados") and B.eval("npcs.separados"), 4.0, relogio=R)
        if not ok:
            return False, "a %.1f m os jogos nao passaram para separados (host %s, convidado %s)" % (
                B.eval("npcs.distAmigo"), A.eval("npcs.separados"), B.eval("npcs.separados"))

        def proprio():
            nb = B.state(["npcs"])["npcs"]
            return nb["pedestresLigados"] and nb["bonecosVivos"] == 0 and A.eval("npcs.enviados") == 0 and nb
        ok, nb = esperar(proprio, 6.0, relogio=R)
        if not ok:
            nb = B.state(["npcs"])["npcs"]
            return False, "separados, mas o convidado nao voltou a simular (pedestres ligados %s, bonecos %d, host mandando %d)" % (
                nb["pedestresLigados"], nb["bonecosVivos"], A.eval("npcs.enviados"))
        esperar(lambda: B.eval("npcs.pedestresAtivos") > 0, 20, relogio=R)
        ped = B.eval("npcs.pedestresAtivos")
    finally:
        for g in (A, B):
            g.exec("npcs separa 0")
    ok, _ = esperar(lambda: not A.eval("npcs.separados") and not B.eval("npcs.separados"), 4.0, relogio=R)
    if not ok:
        return False, "voltaram para perto e os jogos nao juntaram de novo"
    ok, _ = esperar(lambda: not B.eval("npcs.pedestresLigados") and B.eval("npcs.bonecosVivos") > 0, 25, relogio=R)
    if not ok:
        return False, "juntos de novo, mas o convidado nao voltou aos bonecos do host (pedestres %s, bonecos %d)" % (
            B.eval("npcs.pedestresLigados"), B.eval("npcs.bonecosVivos"))
    # Os pedestres do convidado tem que sumir logo (o jogo sozinho leva 20 a 40 s): senao ficam ao lado dos bonecos.
    ok, _ = esperar(lambda: B.eval("npcs.pedestresAtivos") <= 1, 6.0, relogio=R)
    if not ok:
        return False, "juntos de novo, mas o convidado ainda tem %d pedestres proprios depois de 6 s" % B.eval("npcs.pedestresAtivos")
    return True, "separados: o convidado simulou os proprios NPCs (%d pedestres); juntos: voltou aos bonecos do host e os dele sumiram" % ped


def t_morte_npc(A, B, R):
    """O convidado mata um NPC: o corpo (ragdoll) nao pode esticar, nem no host nem no boneco do convidado."""
    e0h, e0b = A.eval("npcs.esticadosHost"), B.eval("npcs.esticadosBoneco")
    ok = False
    for _ in range(6):   # um golpe so deixa o NPC com 1 de vida; o seguinte derruba
        a0 = _cb(A)
        B.exec("teste golpe 1000")
        if not esperar(lambda: _cb(A)["golpesAplicados"] > a0["golpesAplicados"], 4.0, relogio=R)[0]:
            return False, "o golpe do convidado nao foi aplicado no host"
        ok, c = esperar(lambda: (lambda c: c["alvoVida"] <= 0 and c)(_cb(A)), 2.0, relogio=R)
        if ok:
            break
        R.dormir(0.8)
    c = c or _cb(A)
    if not ok:
        return False, "o NPC %s nao morreu com 6 golpes (vida %.0f)" % (c["alvoUid"], c["alvoVida"])
    R.dormir(5.0)
    eh, eb = A.eval("npcs.esticadosHost") - e0h, B.eval("npcs.esticadosBoneco") - e0b
    if eh or eb:
        return False, "corpo do NPC %s esticado: %d vezes no host, %d no boneco do convidado" % (c["alvoUid"], eh, eb)
    return True, "o NPC %s morreu no host e o corpo ficou normal nos dois jogos (5 s olhando)" % c["alvoUid"]


# ----------------------------------------------------------------------------------------------- veiculos
RUA_A, RUA_B = [903.0, -131.0, 22.4], [905.0, -131.0, 22.4]   # rua na frente do apartamento (o save comeca dentro dele)


def _veic(g):
    return g.state(["veiculos"])["veiculos"]


def _ir(g, alvo):
    p = _veic(g)["pos"]
    g.exec("teste mover %.2f %.2f %.2f" % tuple(alvo[i] - p[i] for i in range(3)))


def _carro(g, vid=None):
    for c in _veic(g)["lista"]:
        if vid is None or c["id"] == vid:
            return c
    return None


def _carro_do_host(A, B, R):
    """Garante o host dirigindo um taxi na rua e o convidado a pe perto. Devolve (id, None) ou (None, motivo)."""
    va = _veic(A)
    if not (va["noVeiculo"] and va["papel"] == 4):
        if _veic(B)["noVeiculo"]:
            B.exec("veic sair"); R.dormir(4.0)
        _ir(A, RUA_A); _ir(B, RUA_B); R.dormir(3.0)
        A.exec("veic criar taxi")
        ok, _ = esperar(lambda: (A.exec("veic entrar m"), R.dormir(1.5), _veic(A)["noVeiculo"])[2], 14, passo_s=0.5, relogio=R)
        if not ok:
            return None, "o host nao conseguiu entrar no taxi criado"
        # O taxi nasce virado para onde o jogador olha (as vezes para a parede: "nao andou 1,5 m"); poe na rua reta.
        x, y, z, ang = LINHA_ATROP
        A.exec("veic por %.1f %.1f %.1f %d" % (x, y, z, ang))
        R.dormir(2.0)
    vid = _veic(A)["id"]
    if _veic(B)["noVeiculo"]:
        B.exec("veic sair"); R.dormir(4.0)
    return vid, None


def t_veiculo_sync(A, B, R):
    """O host dirige um taxi: o convidado tem que ver o mesmo taxi, com o fantoche no volante, andando junto."""
    vid, erro = _carro_do_host(A, B, R)
    if erro:
        return False, erro
    ok, c = esperar(lambda: (lambda c: c and c["amigoMotorista"] and c["fantocheDentro"] and c)(_carro(B, vid)), 10, relogio=R)
    if not ok:
        return False, "o convidado nao tem o taxi %s com o fantoche no volante (%s)" % (vid, c)
    a0 = _carro(A, vid)["pos"]
    A.exec("veic empurrar 30 2.5")
    pior = 0.0
    for _ in range(8):
        R.dormir(0.3)
        ca, cb = _carro(A, vid), _carro(B, vid)
        if not cb:
            return False, "o taxi sumiu no convidado com o host dirigindo"
        pior = max(pior, dist(ca["pos"], cb["pos"]))
    R.dormir(2.5)
    ca, cb = _carro(A, vid), _carro(B, vid)
    andou, d = dist(a0, ca["pos"]), dist(ca["pos"], cb["pos"])
    if andou < 4.0:
        return False, "o taxi do host nao andou (%.1f m); teste sem prova" % andou
    if d > 0.8 or pior > 4.0:
        return False, "o taxi do convidado nao acompanhou: parado %.2f m longe, andando ate %.2f m" % (d, pior)
    if not cb["fantocheDentro"]:
        return False, "o fantoche saiu do volante no convidado"
    return True, "o taxi andou %.1f m; no convidado ficou a %.2f m (andando ate %.2f m), fantoche no volante" % (andou, d, pior)


LINHA_ATROP = (895.0, -131.5, 22.8, 0)   # trecho reto e livre da rua (sondado: o taxi anda 10,7 m em 1,6 s sem subir)


def t_atropelar(A, B, R):
    """O host passa com o taxi por cima do convidado: no jogo do convidado ele tem que cair (atropelado pela replica)
    e, no jogo do host, o carro nao pode parar no fantoche (que e um boneco teleportado, "parede" de massa infinita)."""
    vid, erro = _carro_do_host(A, B, R)
    if erro:
        return False, erro
    x, y, z, ang = LINHA_ATROP
    A.exec("veic por %.1f %.1f %.1f %d" % (x, y, z, ang))
    R.dormir(2.0)
    c0 = _carro(A, vid)
    f = c0["frente"]
    _ir(B, [c0["pos"][0] + f[0] * 7.0, c0["pos"][1] + f[1] * 7.0, c0["pos"][2] + 0.4])
    R.dormir(2.5)
    v0 = _veic(B)
    if v0["caido"]:
        return False, "o convidado ja estava caido antes do carro passar"
    A.exec("veic empurrar 40 1.4")   # o HitTree so derruba com o veiculo acima de 7 m/s (25 km/h nao basta)
    ok, _ = esperar(lambda: (lambda v: v["caido"] or v["atropelamentos"] > v0["atropelamentos"])(_veic(B)), 5, passo_s=0.15, relogio=R)
    R.dormir(1.0)
    c1 = _carro(A, vid)
    andou = (c1["pos"][0] - c0["pos"][0]) * f[0] + (c1["pos"][1] - c0["pos"][1]) * f[1]
    v1 = _veic(B)
    if not ok:
        return False, "o taxi passou (%.1f m) e o convidado nao caiu" % andou
    if andou < 9.0:
        return False, "o taxi do host parou no fantoche (andou %.1f m, o convidado estava a 7 m)" % andou
    ok2, _ = esperar(lambda: not _veic(B)["caido"], 12, relogio=R)
    return True, "o convidado foi atropelado (atropelamentos %d, vida %.0f -> %.0f), o taxi seguiu %.1f m e ele %s" % (
        v1["atropelamentos"], v0["vida"], v1["vida"], andou, "levantou" if ok2 else "ainda estava no chao 12 s depois")


def _ao_lado(B, vid, R):
    c = _carro(B, vid)
    _ir(B, [c["pos"][i] - c["lado"][i] * 2.3 + (0.3 if i == 2 else 0.0) for i in range(3)])
    return esperar(lambda: _veic(B)["caronaDisp"], 4, relogio=R)[0]


def t_carona(A, B, R):
    """Convidado ao lado do taxi do host: E (tecla do jogo) nao rouba o carro; F entra de carona; E sai."""
    vid, erro = _carro_do_host(A, B, R)
    if erro:
        return False, erro
    if not _ao_lado(B, vid, R):
        return False, "ao lado do taxi do host, a carona (tecla F) nao ficou disponivel"
    B.exec("teste tecla e")
    R.dormir(3.5)
    vb, va, cb = _veic(B), _veic(A), _carro(B, vid)
    if vb["noVeiculo"] or not va["noVeiculo"] or not (cb and cb["fantocheDentro"]):
        return False, "a tecla E no carro do amigo mexeu nos bancos (convidado dentro %s, host dentro %s, fantoche no volante %s)" % (
            vb["noVeiculo"], va["noVeiculo"], bool(cb and cb["fantocheDentro"]))
    if not _ao_lado(B, vid, R):
        return False, "a carona sumiu depois da tecla E"
    B.exec("teste tecla f")
    ok, v = esperar(lambda: (lambda v: v["noVeiculo"] and v["papel"] == 5 and v)(_veic(B)), 20, passo_s=0.5, relogio=R)
    if not ok:
        return False, "F nao fez o convidado entrar de carona em 20 s (papel %s)" % _veic(B)["papel"]
    ok, _ = esperar(lambda: (lambda c: c and c["amigoPassageiro"])(_carro(A, vid)), 5, relogio=R)
    if not ok:
        return False, "o host nao viu o amigo no banco do passageiro"
    A.exec("veic empurrar 25 2")
    R.dormir(4.5)
    ca, cb, vb = _carro(A, vid), _carro(B, vid), _veic(B)
    if dist(ca["pos"], cb["pos"]) > 0.8 or dist(vb["pos"], cb["pos"]) > 2.5:
        return False, "com carona, carro ou passageiro fora do lugar (carros %.2f m, passageiro %.2f m do carro)" % (
            dist(ca["pos"], cb["pos"]), dist(vb["pos"], cb["pos"]))
    B.exec("teste tecla e")
    ok, _ = esperar(lambda: not _veic(B)["noVeiculo"], 10, relogio=R)
    if not ok:
        return False, "E nao tirou o convidado do banco do passageiro"
    ok, _ = esperar(lambda: (lambda c: c and not c["amigoPassageiro"])(_carro(A, vid)), 5, relogio=R)
    if not ok:
        return False, "o convidado saiu mas o host ainda ve ele no banco"
    return True, "E nao rouba, F entra de carona, os dois andam juntos e E sai (nos dois jogos)"


_GARUPA_N = 0
# As 10 motos e scooters do jogo (as mesmas do "veic motos") e o tipo esperado (1 moto, 6 scooter).
MOTOS = [("1100NAR01", 1), ("270DX01", 1), ("CS750R", 1), ("DX30501", 1), ("Drag97901", 1), ("Sting01", 1),
         ("CopBike", 1), ("Citta", 6), ("LittleBear01", 6), ("MVR01", 6)]
_MOTO = "moto"   # modelo do garupa_queda ("moto" = a 270 DX da garagem)


def _criar_e_montar(A, B, R):
    """Host cria a moto (_MOTO), monta e para ela na rua. Devolve (True, vid) ou (False, motivo)."""
    if _veic(B)["noVeiculo"]:
        B.exec("veic sair"); R.dormir(4.0)
        if _veic(B)["noVeiculo"]:
            B.exec("veic sair j"); R.dormir(2.0)
    if _veic(A)["noVeiculo"]:
        # para o carro antes de sair (saindo com ele andando, o boneco ficava preso nele)
        x, y, z, ang = LINHA_ATROP
        A.exec("veic por %.1f %.1f %.1f %d" % (x, y, z, ang)); R.dormir(1.5)
        A.exec("veic sair j")
        esperar(lambda: not _veic(A)["noVeiculo"], 8, relogio=R)
        R.dormir(2.0)
    if _veic(A)["noVeiculo"]:
        return False, "o host nao saiu do veiculo anterior"
    A.exec("veic apagar")   # tira as motos batidas das rodadas anteriores (e o taxi dos outros testes)
    # A moto nasce 5 m a frente do host: ele tem que estar na rua (saindo do taxi, o teleporte as vezes nao pega e a
    # moto nascia num desnivel e caia).
    for _ in range(10):   # logo depois de sair do taxi andando o jogo ainda puxa o boneco de volta por alguns segundos
        _ir(A, RUA_A); _ir(B, RUA_B); R.dormir(2.0)
        if dist(_veic(A)["pos"], RUA_A) < 2.0 and dist(_veic(B)["pos"], RUA_B) < 2.0:
            break
    else:
        return False, "host/convidado nao chegaram na rua para criar a moto (%.1f / %.1f m)" % (
            dist(_veic(A)["pos"], RUA_A), dist(_veic(B)["pos"], RUA_B))
    A.exec("veic criar %s" % _MOTO)
    R.dormir(4.0)   # a moto carrega antes (senao "entrar" pega o taxi do teste anterior, que esta perto)
    ok, _ = esperar(lambda: (A.exec("veic entrar m"), R.dormir(1.5), _veic(A)["noVeiculo"])[2], 14, passo_s=0.5, relogio=R)
    if not ok:
        return False, "o host nao conseguiu montar na moto criada"
    if _veic(A)["lista"] and [c for c in _veic(A)["lista"] if c["euDentro"] and c["tipo"] not in (1, 6)]:
        return False, "o host montou num veiculo que nao e a moto (tipo %s)" % [c["tipo"] for c in _veic(A)["lista"] if c["euDentro"]]
    vid = _veic(A)["id"]
    x, y, z, ang = LINHA_ATROP   # na rua, virada para +x (a moto nasce virada para onde o host olha: batia na calcada)
    global _GARUPA_N
    _GARUPA_N += 1   # cada rodada num ponto da rua (as motos batidas das rodadas anteriores ficam no lugar)
    x += 6.0 * ((_GARUPA_N - 1) % 4)
    A.exec("veic por %.1f %.1f %.1f %d" % (x, y, z - 0.5, ang))   # rente ao chao (22.2): caindo 0.6 m a moto derrubava o host
    R.dormir(3.5)
    if not _veic(A)["noVeiculo"]:
        return False, "o host caiu da moto antes da garupa subir"
    return True, vid


def _subir_garupa(A, B, R, vid):
    """Convidado vai ao lado da moto do host e sobe na garupa com F. Devolve (True, vid) ou (False, motivo)."""
    ca = _carro(A, vid)
    # Ao lado (-y, a moto esta virada para +x); o "lado" da moto nao e unitario/horizontal. Em cima dela o host caia.
    _ir(B, [ca["pos"][0], ca["pos"][1] - 2.5, ca["pos"][2] + 0.3])
    if not esperar(lambda: _veic(B)["caronaDisp"], 6, relogio=R)[0]:
        vb, cb = _veic(B), _carro(B, vid)
        return False, "ao lado da moto do host, a garupa (tecla F) nao ficou disponivel (B no veiculo %s; replica %s; "             "fantoche nela %s; B a %.1f m dela; replica a %.1f m da moto do host)" % (
                vb["noVeiculo"], "sim" if cb else "nao", bool(cb and cb["fantocheDentro"]),
                dist(vb["pos"], cb["pos"]) if cb else -1, dist(cb["pos"], ca["pos"]) if cb else -1)
    # Depois do "veic por" a replica e teletransportada e o fantoche e sentado de novo: F so vale com ele no banco.
    ok, notas = False, []
    for _ in range(3):
        esperar(lambda: (lambda c: _veic(B)["caronaDisp"] and c and c["fantocheDentro"])(_carro(B, vid)), 6, relogio=R)
        vb, cb = _veic(B), _carro(B, vid)
        notas.append("disp %s fantoche %s dist %.1f" % (vb["caronaDisp"], bool(cb and cb["fantocheDentro"]),
                                                        dist(vb["pos"], cb["pos"]) if cb else -1))
        B.exec("teste tecla f")
        ok, _ = esperar(lambda: (lambda v: v["noVeiculo"] and v["papel"] == 5)(_veic(B)), 4, passo_s=0.3, relogio=R)
        if ok:
            break
        cb = _carro(B, vid)
        if cb:   # chega perto de novo pela replica (ela pode ter assentado em outro lugar)
            _ir(B, [cb["pos"][0], cb["pos"][1] - 2.5, cb["pos"][2] + 0.3])
    if not ok:
        return False, "F nao pos o convidado na garupa da moto (3 tentativas: %s)" % "; ".join(notas)
    return True, vid


def t_garupa_queda(A, B, R):
    """Host pilota a moto com o convidado na garupa e cai (a queda do jogo numa batida, CRASHFRONT): no jogo do
    convidado a garupa tem que ser jogada da moto tambem (sair do banco, ragdoll, longe da moto) e depois levantar."""
    r = _criar_e_montar(A, B, R)
    if not r[0]:
        return r
    vid = r[1]
    r = _subir_garupa(A, B, R, vid)
    if not r[0]:
        return r
    esperar(lambda: (lambda c: c and c["amigoPassageiro"])(_carro(A, vid)), 5, relogio=R)
    R.dormir(2.5)   # a garupa assenta no banco (com a queda 1 s depois de subir, o jogo nao soltava a garupa)
    A.exec("veic empurrar 50 3")
    R.dormir(1.2)
    if _veic(B)["caido"]:
        return False, "a garupa ja estava caida antes da queda do piloto"
    A.exec("veic queda")
    R.dormir(0.3)
    va = _veic(A)
    ok, _ = esperar(lambda: (lambda v: not v["noVeiculo"] and v["caido"])(_veic(B)), 3, passo_s=0.1, relogio=R)
    vb = _veic(B)
    if not ok:
        return False, "o piloto caiu (%s) e a garupa continuou na moto (no veiculo %s, caida %s)" % (
            "caido" if va["caido"] else "de pe", vb["noVeiculo"], vb["caido"])
    R.dormir(1.5)
    cb = _carro(B, vid)
    longe = dist(_veic(B)["pos"], cb["pos"]) if cb else 0.0
    # O jogo joga a garupa de lado (1-4 m, as vezes 12 m); o impulso para a frente quase nao age (pendente). Fora do
    # banco e caida ja provam a queda; a distancia so confere que nao ficou grudada na moto.
    if longe < 1.0:
        return False, "a garupa saiu da moto mas ficou grudada nela (%.1f m): nao foi jogada" % longe
    ok2, _ = esperar(lambda: not _veic(B)["caido"], 12, relogio=R)
    return True, "piloto e garupa jogados da moto; a garupa parou a %.1f m da moto e %s" % (
        longe, "levantou" if ok2 else "ainda estava no chao 12 s depois")


def _saiu_bem(g, quem, R, moto_pos=None):
    """Depois do E: fora do veiculo, de pe no chao (nao caiu do mapa), vivo. None se ok, senao o motivo."""
    vida0 = _veic(g).get("vida", 200.0)
    ok, _ = esperar(lambda: not _veic(g)["noVeiculo"], 8, passo_s=0.3, relogio=R)
    if not ok:
        return "%s pediu para sair e continuou na moto" % quem
    z0 = _veic(g)["pos"][2]
    R.dormir(3.0)
    v = _veic(g)
    if v["pos"][2] < RUA_A[2] - 1.5 or v["pos"][2] < z0 - 1.5:
        return "%s saiu e caiu do mapa (z %.1f; a rua fica em %.1f)" % (quem, v["pos"][2], RUA_A[2])
    if v["noVeiculo"]:
        return "%s saiu e voltou a ficar preso na moto" % quem
    if v.get("vida", 1) <= 0 or (vida0 > 0 and v.get("vida", vida0) < vida0 * 0.5):
        return "%s saiu e morreu/apanhou sem motivo (vida %.0f -> %.0f)" % (quem, vida0, v.get("vida", -1))
    return None


def t_sair_motos(A, B, R):
    """Sair de cada moto pela saida animada do jogo (a do E; o E mandado pela janela nao chega ao jogo no gameplay): garupa sai com o piloto parado; depois o piloto sai com a garupa
    sentada, e a garupa sai por ultimo. Ninguem pode ficar preso na moto nem cair do mapa (SDCOOP_MOTOS escolhe)."""
    global _MOTO
    so = [x for x in os.environ.get("SDCOOP_MOTOS", "").split(",") if x]
    A.exec("npcs pedestres 0")
    feitas, falhas = [], []
    for nome, tipo in MOTOS:
        if (so and nome not in so) or tipo == 6:
            continue
        _MOTO = nome
        try:
            erro = None
            r = _criar_e_montar(A, B, R)
            vid = r[1] if r[0] else None
            if not r[0]:
                erro = "montar: " + r[1]
            if not erro:
                r = _subir_garupa(A, B, R, vid)
                erro = None if r[0] else "subir na garupa: " + r[1]
            if not erro:
                # 1) garupa sai (piloto parado na moto); a moto anda: a garupa nao pode ir junto
                R.dormir(2.0)
                B.exec("veic sair")
                erro = _saiu_bem(B, "a garupa", R)
                if not erro:
                    # a moto vai 8 m para tras (acelerando, a moto empurrava quem desceu ao lado da frente): presa nela,
                    # a garupa iria junto
                    pb, ca = _veic(B)["pos"], _carro(A, vid)
                    x, y, z, ang = LINHA_ATROP
                    A.exec("veic por %.1f %.1f %.1f %d" % (ca["pos"][0] - 8.0, ca["pos"][1], z - 0.5, ang)); R.dormir(2.5)
                    if dist(_veic(B)["pos"], pb) > 1.5:
                        erro = "a garupa saiu mas continuou presa na moto (foi junto %.1f m)" % dist(_veic(B)["pos"], pb)
            if not erro:
                r = _subir_garupa(A, B, R, vid)
                erro = None if r[0] else "subir de novo: " + r[1]
            if not erro:
                # 2) piloto sai com a garupa sentada; 3) a garupa sai depois
                R.dormir(2.0)
                A.exec("veic sair")
                erro = _saiu_bem(A, "o piloto (com a garupa sentada)", R)
            if not erro:
                R.dormir(1.0)
                if _veic(B)["noVeiculo"]:
                    B.exec("veic sair")
                erro = _saiu_bem(B, "a garupa (depois do piloto)", R)
        finally:
            _MOTO = "moto"
        for g in (A, B):   # limpa para a proxima moto
            if _veic(g)["noVeiculo"]:
                g.exec("veic sair j"); R.dormir(2.0)
        print("    sair_motos %-13s %s" % (nome, "ok" if not erro else "FALHOU: " + erro), flush=True)
        (falhas if erro else feitas).append("%s (%s)" % (nome, erro) if erro else nome)
    A.exec("npcs pedestres 1")
    if falhas:
        return False, "%d de %d motos com problema ao sair: %s" % (len(falhas), len(feitas) + len(falhas), "; ".join(falhas))
    return True, "saida ok nas %d motos (garupa sozinha, piloto com garupa, garupa depois)" % len(feitas)


def t_motos_patio(A, B, R):
    """"veic motos": as 10 motos e scooters do jogo aparecem em fila na frente do apartamento, todas de duas rodas
    (tipo 1 moto ou 6 scooter: as que a queda da garupa cobre)."""
    if _veic(A)["noVeiculo"]:
        A.exec("veic sair j"); R.dormir(3.0)
    _ir(A, RUA_A); R.dormir(2.0)
    A.exec("veic apagar")
    A.exec("veic motos")
    esperar(lambda: _veic(A)["motosCriando"], 5, relogio=R)
    ok, _ = esperar(lambda: not _veic(A)["motosCriando"], 120, passo_s=1.0, relogio=R)
    v = _veic(A)
    if not ok:
        return False, "nao terminou de criar as motos em 120 s (%d de %d)" % (v["motosFeitas"], len(MOTOS))
    if v["motosFeitas"] < len(MOTOS):
        return False, "so %d de %d motos foram criadas" % (v["motosFeitas"], len(MOTOS))
    if v["motosBoas"] < v["motosFeitas"]:
        return False, "%d das motos criadas nao sao moto/scooter para o jogo" % (v["motosFeitas"] - v["motosBoas"])
    return True, "as %d motos criadas na frente do apartamento, todas de duas rodas" % v["motosFeitas"]


def t_garupa_motos(A, B, R):
    """A queda da garupa em cada moto do jogo (SDCOOP_MOTOS=a,b escolhe quais). Scooters ficam de fora: o jogo nao
    tem garupa nelas."""
    global _MOTO
    so = [x for x in os.environ.get("SDCOOP_MOTOS", "").split(",") if x]
    feitas, falhas = [], []
    # Sem pedestres: a garupa jogada caia em cima deles e a missao do save falhava (o jogo para o mundo na tela de
    # "missao falhou" e o host ficava preso na moto seguinte).
    A.exec("npcs pedestres 0")
    for nome, tipo in MOTOS:
        if so and nome not in so:
            continue
        if tipo == 6:   # scooter: o jogo nao tem garupa (sem animacoes de passageiro; o PlaceCharacterInVehicle recusa)
            continue
        _MOTO = nome
        try:
            ok, msg = t_garupa_queda(A, B, R)
            if not ok:   # uma segunda chance (o "missao falhou" do save para o mundo por ~30 s); fica escrito no resultado
                print("    garupa_motos %-13s 1a tentativa FALHOU: %s" % (nome, msg), flush=True)
                R.dormir(30.0)
                ok, msg = t_garupa_queda(A, B, R)
                msg = "2a tentativa: " + msg
        finally:
            _MOTO = "moto"
        print("    garupa_motos %-13s %s: %s" % (nome, "ok" if ok else "FALHOU", msg), flush=True)
        (feitas if ok else falhas).append(nome if ok else "%s (%s)" % (nome, msg))
    A.exec("npcs pedestres 1")
    if falhas:
        return False, "%d de %d motos falharam: %s" % (len(falhas), len(feitas) + len(falhas), "; ".join(falhas))
    return True, "garupa jogada da moto nas %d motos: %s" % (len(feitas), ", ".join(feitas))


TESTES = [
    ("inicio", t_inicio), ("no_mapa", t_no_mapa), ("versao", t_versao), ("conexao", t_conexao),
    ("fantoche_aparece", t_fantoche_aparece), ("fantoche_segue", t_fantoche_segue), ("fantoche_pose", t_fantoche_pose),
    ("npcs", t_npcs), ("animacao_npc", t_animacao_npc), ("roupa", t_roupa), ("portas", t_portas),
    ("reacao", t_reacao), ("golpe", t_golpe), ("apanhar", t_apanhar), ("batida_veiculo", t_batida_veiculo), ("mundo", t_mundo), ("marcador", t_marcador), ("queda", t_queda), ("placar_dados", t_placar_dados), ("placar_queda", t_placar_queda), ("placar_tela", t_placar_tela), ("placar_tab", t_placar_tab), ("mapa_m", t_mapa_m), ("dinheiro_hud", t_dinheiro_hud), ("pausa_original", t_pausa_original), ("pausa_arte", t_pausa_arte), ("pausa_escuro", t_pausa_escuro), ("pausa_porta", t_pausa_porta),
    ("regiao", t_regiao), ("morte_npc", t_morte_npc), ("veiculo_sync", t_veiculo_sync), ("atropelar", t_atropelar), ("carona", t_carona),
    ("garupa_queda", t_garupa_queda), ("garupa_motos", t_garupa_motos),
    ("motos_patio", t_motos_patio), ("sair_motos", t_sair_motos),
]
# --- entrar em partida em andamento (Tarefa 6) ------------------------------------------------------
def _entrar_andamento(B, A, R, sem_save):
    """B, no menu, escolhe na aba FRIEND LIST a partida de A marcada IN PROGRESS e carrega direto (sem START GAME):
    em 90 s (mais o download, se nao tem save) esta no mapa, conectado e com o fantoche. Sem teleporte:
    cada um aparece onde o proprio save esta. Devolve o erro ou ""."""
    if not _abrir_coop(B, R):
        return "o painel CO-OP MODE do convidado nao abriu"
    if not _aba(B, "FRIEND LIST", R):
        return "a aba FRIEND LIST do convidado nao abriu"
    esp = "TESTE%d'S SESSION \u2014 IN PROGRESS" % A.n
    if not esperar(lambda: esp in (_menu(B).get("partidas") or []), 10, relogio=R)[0]:
        return "a lista FRIEND LIST nao mostrou %r (lista %s)" % (esp, _menu(B).get("partidas"))
    B.exec("menu linha %d" % _menu(B).get("partidas").index(esp))
    B.exec("menu aceitar")
    if sem_save:
        ok, _ = esperar(lambda: _menu(B).get("saveSlot", 0) > 0 or not _menu(B).get("tela"), 60, relogio=R)
        if not ok or not _menu(B).get("saveSlot"):
            return "sem save: o convidado nao baixou o save do host antes de carregar (slot %s, aviso %r)" % (
                _menu(B).get("saveSlot"), _menu(B).get("aviso"))
    erro = _esperar_mapa(B, "convidado", "escolher a partida em andamento", 90, R)
    if erro:
        return erro
    if not (A.eval("rede.conectado") and B.eval("rede.conectado")):
        return "o convidado entrou no mapa, mas a conexao caiu (host %s, convidado %s)" % (A.eval("rede.conectado"), B.eval("rede.conectado"))
    if not esperar(lambda: A.eval("fantoche.vivo") and B.eval("fantoche.vivo"), 60, relogio=R)[0]:
        return "no mapa e conectados, mas o fantoche nao apareceu em 60 s (host %s, convidado %s)" % (A.eval("fantoche.vivo"), B.eval("fantoche.vivo"))
    return ""


def t_menu_entrar_andamento(A, B, R):
    """A hospeda e aperta START GAME sozinho (fica no mapa). B, no menu, ve a partida IN PROGRESS, escolhe e
    entra no jogo direto. Depois B volta ao menu e repete sem save: baixa o do host e carrega."""
    try:
        erro = _hospedar(A, R)
        if erro:
            return False, erro
        _apertar(A, "START GAME")
        erro = _esperar_mapa(A, "host", "START GAME sozinho", 240, R)
        if erro:
            return False, erro
        erro = _entrar_andamento(B, A, R, sem_save=False)
        if erro:
            return False, "com save: " + erro
        B.exec("menu sair_sala")
        B.exec("menu sair_para_menu")
        if not esperar(lambda: _menu(B).get("noMenuPrincipal"), 180, passo_s=2, relogio=R)[0]:
            return False, "o convidado nao voltou ao menu principal para a 2a entrada"
        _fechar_coop(B, R)
        with _SemSaves(B, R):
            erro = _entrar_andamento(B, A, R, sem_save=True)
            slot = _menu(B).get("saveSlot")
            B.exec("menu sair_sala")
            B.exec("menu sair_para_menu")
            esperar(lambda: _menu(B).get("noMenuPrincipal"), 180, passo_s=2, relogio=R)
        if erro:
            return False, "sem save: " + erro
        return True, "partida IN PROGRESS: o convidado entrou direto com save e sem save (baixou no slot %s)" % slot
    finally:
        _limpar_sala(A, B, R)


def t_menu_volta_menu_conectado(A, B, R):
    """A hospeda e entra no mapa sozinho. B entra no jogo pelo CONTINUE e conecta pelo console (o jeito antigo);
    o host avisa que a partida esta em andamento. B sai para o menu principal ainda conectado: o jogo NAO pode
    carregar de novo sozinho (o "carrega direto" e so para quem escolheu a partida no menu)."""
    try:
        erro = _hospedar(A, R)
        if erro:
            return False, erro
        _apertar(A, "START GAME")
        erro = _esperar_mapa(A, "host", "START GAME sozinho", 240, R)
        if erro:
            return False, erro
        B.exec("menu escolher 0")
        erro = _esperar_mapa(B, "convidado", "CONTINUE", 240, R)
        if erro:
            return False, erro
        B.exec("conectar 127.0.0.1 %d" % PORTA_JOGO)
        if not esperar(lambda: B.eval("rede.conectado") and A.eval("rede.conectado"), 20, relogio=R)[0]:
            return False, "o convidado nao conectou pelo console"
        R.dormir(3.0)                             # o SALA_ANDAMENTO do host chega
        B.exec("menu sair_para_menu")
        if not esperar(lambda: _menu(B).get("noMenuPrincipal"), 180, passo_s=2, relogio=R)[0]:
            return False, "o convidado nao voltou ao menu principal"
        conectado = B.eval("rede.conectado")
        R.dormir(20.0)
        m = _menu(B)
        if not m.get("noMenuPrincipal") or not m.get("tela"):
            return False, "o convidado voltou ao menu conectado e o jogo carregou de novo sozinho (menu %s, tela %s, op %r)" % (
                m.get("noMenuPrincipal"), m.get("tela"), m.get("ultimaOp"))
        return True, "voltou ao menu (conectado: %s) e ficou 20 s no menu sem carregar sozinho" % conectado
    finally:
        _limpar_sala(A, B, R)


# --- miniatura do lobby tirada na hora do save ---------------------------------------------------------
def _saves_mtime(g):
    d = _pasta_dados(g)
    return max([(d / n).stat().st_mtime for n in NOMES_SAVE if (d / n).is_file()] or [0.0])


def t_menu_miniatura_save(A, B, R):
    """A miniatura do YOUR LOBBY (sdcoop_lobby.bmp) so muda quando o jogo grava um save. Segundo a segundo:
    cada mudanca da miniatura tem que vir depois de um save novo (o jogo pode fazer autosave sozinho). Depois de
    um save forcado (o autosave regravado igual) ela muda em ate 10 s; e mais 20 s sem save, nao muda."""
    mini = _pasta_dados(A).parent / "sdcoop_lobby.bmp"
    if mini.exists():
        mini.unlink()
    try:
        erro = _hospedar(A, R)
        if erro:
            return False, erro
        _apertar(A, "START GAME")
        erro = _esperar_mapa(A, "host", "START GAME sozinho", 240, R)
        if erro:
            return False, erro
        est = {"save": _saves_mtime(A), "mini": mini.stat().st_mtime_ns if mini.exists() else None, "saveNovo": False,
               "mudou": 0, "saves": 0}

        def vigiar(segundos):
            """Erro se a miniatura mudou sem um save novo desde a ultima mudanca; senao ""."""
            for _ in range(int(segundos)):
                R.dormir(1.0)
                _menu(A)                         # o jogo continua respondendo (e o mundo falso anda)
                sv = _saves_mtime(A)
                if sv > est["save"]:
                    est["save"], est["saveNovo"] = sv, True
                    est["saves"] += 1
                mm = mini.stat().st_mtime_ns if mini.exists() else None
                if mm != est["mini"]:
                    est["mini"] = mm
                    if not est["saveNovo"]:
                        return "a miniatura mudou sem nenhum save novo (ainda e o print a cada 15 s?)"
                    est["saveNovo"] = False
                    est["mudou"] += 1
            return ""

        erro = vigiar(25)
        if erro:
            return False, "antes do save: " + erro
        auto = _pasta_dados(A) / "HK Autosave Slot"
        antes = est["mudou"]
        auto.write_bytes(auto.read_bytes())      # mesmo conteudo, data nova: para o mod e um save novo
        erro = vigiar(10)
        if erro:
            return False, "no save: " + erro
        if est["mudou"] == antes:
            return False, "o jogo salvou e a miniatura nao mudou em 10 s (existe %s)" % mini.exists()
        if mini.stat().st_size < 1000:
            return False, "miniatura vazia depois do save (%d bytes)" % mini.stat().st_size
        erro = vigiar(20)
        if erro:
            return False, "depois do save: " + erro
        return True, "miniatura mudou %d vez(es), sempre logo depois de um save (%d save(s), %d KB)" % (
            est["mudou"], est["saves"], mini.stat().st_size // 1024)
    finally:
        _limpar_sala(A, B, R)


# Quebra do mod -> teste que tem que pegar. "versao" fica por ultimo: o teste dela refaz o host e derruba o convidado.
TESTES_MENU = [("inicio", t_inicio), ("menu_itens_originais", t_menu_itens_originais), ("menu_coop_item", t_menu_coop_item), ("menu_tela_coop", t_menu_tela_coop), ("menu_fundo_coop", t_menu_fundo_coop), ("menu_layout_coop", t_menu_layout_coop), ("menu_friend_list", t_menu_friend_list), ("menu_convidar_ip", t_menu_convidar_ip),
               ("menu_nome", t_menu_nome), ("menu_nome_esc", t_menu_nome_esc), ("menu_clique_fora", t_menu_clique_fora), ("menu_achar_partida", t_menu_achar_partida),
               ("menu_lobby", t_menu_lobby), ("menu_sala_espera", t_menu_sala_espera), ("menu_entrar_sala", t_menu_entrar_sala), ("menu_comecar", t_menu_comecar), ("menu_comecar_save", t_menu_comecar_save),
               ("menu_save_baixado", t_menu_save_baixado), ("menu_barra_download", t_menu_barra_download),
               ("menu_host_sai_no_download", t_menu_host_sai_no_download), ("menu_entrar_andamento", t_menu_entrar_andamento),
               ("menu_volta_menu_conectado", t_menu_volta_menu_conectado), ("menu_miniatura_save", t_menu_miniatura_save), ("menu_lista_saves", t_menu_lista_saves), ("menu_pronto", t_menu_pronto), ("menu_escolha_save", t_menu_escolha_save)]
MUTANTES_MENU = [("menuler", "menu_itens_originais"), ("cliquefora", "menu_clique_fora"), ("menutela", "menu_coop_item"), ("menunome", "menu_nome"),
                 ("anuncio", "menu_achar_partida"), ("lobby", "menu_lobby"), ("comecar", "menu_comecar"), ("menutempo", "menu_sala_espera"),
                 ("saveporcima", "menu_save_baixado"), ("savecrc", "menu_save_baixado"), ("savecinza", "menu_barra_download"),
                 ("hostsaiu", "menu_host_sai_no_download"), ("andamento", "menu_entrar_andamento"), ("anuncio", "menu_entrar_andamento"),
                 ("voltamenu", "menu_volta_menu_conectado"), ("minisave", "menu_miniatura_save"),
                 ("pronto", "menu_pronto"), ("escolha", "menu_escolha_save"), ("telacoop", "menu_tela_coop"),
                 ("lobby", "menu_friend_list"), ("joinip", "menu_convidar_ip"), ("slotsave", "menu_comecar_save"), ("painelpisca", "menu_tela_coop"), ("fundo", "menu_fundo_coop"),
                 ("menuitem", "menu_coop_item")]   # menuitem por ultimo: o menu so volta a ter COOP no proximo Popular

MUTANTES = [("pos", "fantoche_segue"), ("pose", "fantoche_pose"), ("npc", "npcs"), ("porta", "portas"),
            ("golpe", "golpe"), ("dano", "apanhar"), ("reacao", "reacao"), ("lod", "animacao_npc"), ("roupa", "roupa"),
            ("mundo", "mundo"), ("marcador", "marcador"), ("queda", "queda"), ("regiao", "regiao"), ("pedestres", "regiao"),
            ("veic", "veiculo_sync"), ("veicfisica", "veiculo_sync"), ("veicfantasma", "atropelar"), ("veicaliado", "carona"), ("veicqueda", "garupa_queda"), ("veicquedafant", "garupa_queda"), ("veicdescer", "sair_motos"), ("danoveic", "batida_veiculo"), ("veicesquecer", "sair_motos"), ("versao", "versao"), ("placarinfo", "placar_dados"), ("placartrava", "placar_tela"), ("placartextura", "placar_tela"), ("placarsoltar", "placar_tab"), ("mapam", "mapa_m"), ("placaranim", "placar_tela"), ("dinheirohud", "dinheiro_hud"), ("pausalayout", "pausa_original"), ("pausaefeito", "pausa_original"), ("pausaarte", "pausa_arte"), ("pausaescuro", "pausa_escuro"), ("pausaporta", "pausa_porta")]
# Rodam depois dos mutantes (fecham os jogos).
FINAIS = [("crash_relatorio", t_crash)]
PRECISAM = {"crash_relatorio": ["inicio"], "inicio": [], "no_mapa": [], "versao": ["no_mapa"], "conexao": ["no_mapa"],
            "fantoche_aparece": ["conexao"], "fantoche_segue": ["fantoche_aparece"], "fantoche_pose": ["fantoche_aparece"],
            "npcs": ["conexao"], "portas": ["conexao"], "golpe": ["npcs"], "apanhar": ["npcs", "fantoche_aparece"], "menu_itens_originais": ["inicio"], "menu_coop_item": ["menu_itens_originais"], "menu_nome": ["menu_itens_originais"], "menu_nome_esc": ["menu_itens_originais"], "menu_clique_fora": ["menu_itens_originais"], "menu_achar_partida": ["menu_itens_originais"], "menu_lobby": ["menu_itens_originais"], "menu_sala_espera": ["menu_itens_originais"], "menu_entrar_sala": ["menu_itens_originais"], "menu_comecar": ["menu_itens_originais"], "menu_save_baixado": ["menu_itens_originais"], "menu_entrar_andamento": ["menu_itens_originais"], "menu_miniatura_save": ["menu_itens_originais"], "menu_volta_menu_conectado": ["menu_itens_originais"], "menu_lista_saves": ["menu_itens_originais"], "menu_pronto": ["menu_itens_originais"], "menu_escolha_save": ["menu_itens_originais"], "menu_tela_coop": ["menu_itens_originais"], "menu_layout_coop": ["menu_itens_originais"], "menu_friend_list": ["menu_itens_originais"], "menu_convidar_ip": ["menu_itens_originais"], "menu_comecar_save": ["menu_itens_originais"], "menu_fundo_coop": ["menu_itens_originais"],
            "menu_barra_download": ["menu_itens_originais"], "menu_host_sai_no_download": ["menu_itens_originais"], "batida_veiculo": ["fantoche_aparece"],
            "mundo": ["conexao"], "placar_dados": ["conexao"], "placar_queda": ["placar_dados"], "placar_tela": ["placar_dados"], "placar_tab": ["placar_dados"], "mapa_m": ["placar_dados"], "dinheiro_hud": ["placar_dados"], "pausa_original": ["no_mapa"], "pausa_arte": ["no_mapa"], "pausa_escuro": ["no_mapa"], "pausa_porta": ["no_mapa"], "marcador": ["fantoche_aparece"], "queda": ["fantoche_aparece"],
            "animacao_npc": ["npcs"], "roupa": ["npcs"], "reacao": ["npcs", "fantoche_aparece"], "regiao": ["npcs"], "morte_npc": ["golpe"],
            "veiculo_sync": ["fantoche_aparece"], "atropelar": ["veiculo_sync"], "carona": ["veiculo_sync"],
            "garupa_queda": ["veiculo_sync"], "garupa_motos": ["veiculo_sync"], "motos_patio": ["no_mapa"], "sair_motos": ["veiculo_sync"]}


def _garantir_conexao(A, B, R):
    """Um mutante pode derrubar a conexao (o da queda derruba de proposito). Sem reconectar, os mutantes seguintes
    rodavam desconectados e "pegavam" a quebra pelo motivo errado."""
    if A.eval("rede.conectado") and B.eval("rede.conectado"):
        return ""
    ok, m = t_conexao(A, B, R)
    if ok:
        esperar(lambda: A.eval("fantoche.vivo") and B.eval("fantoche.vivo"), 15, relogio=R)
    return "; a conexao tinha caido: %s" % ("reconectado" if ok else "NAO VOLTOU (" + m + ")")


def rodar_um(nome, fn, A, B, R):
    t0 = time.monotonic()
    try:
        ok, motivo = fn(A, B, R)
        st = "PASSOU" if ok else "FALHOU"
    except Exception as e:  # erro do teste ou do jogo: nunca vira PASSOU
        st, motivo = "ERRO", "%s: %s" % (type(e).__name__, e)
    return {"teste": nome, "estado": st, "motivo": motivo, "s": round(time.monotonic() - t0, 1)}


def _parou(A, B, res):
    """Depois de cada teste: uma copia caiu ou mostrou erro? Entao para a suite (os proximos so esperariam o tempo acabar)."""
    for g in (A, B):
        p = g.problema()
        if p:
            r = {"teste": "jogos_rodando", "estado": "ERRO", "motivo": p + " (suite parada)", "s": 0}
            res.append(r)
            log("  %-17s %-7s %5.1fs  %s" % (r["teste"], r["estado"], r["s"], r["motivo"]))
            return True
    return False


def rodar_suite(A, B, R, so=None, mutantes=False, testes=None, lista_mutantes=None):
    testes = TESTES if testes is None else testes
    lista_mutantes = MUTANTES if lista_mutantes is None else lista_mutantes
    res = []
    feitos = {}
    for nome, fn in testes:
        if so and nome not in so and not any(nome in PRECISAM.get(s, []) or _precisa(s, nome) for s in so):
            continue
        falta = [p for p in PRECISAM[nome] if feitos.get(p) != "PASSOU"]
        if falta:
            r = {"teste": nome, "estado": "PULADO", "motivo": "depende de " + ",".join(falta), "s": 0}
        else:
            r = rodar_um(nome, fn, A, B, R)
        feitos[nome] = r["estado"]
        res.append(r)
        log("  %-17s %-7s %5.1fs  %s" % (r["teste"], r["estado"], r["s"], r["motivo"]))
        if _parou(A, B, res):
            return res
    if mutantes:
        so_m = [q for q in os.environ.get("SDCOOP_MUTANTES", "").split(",") if q]   # so estes mutantes (vazio = todos)
        for quebra, nome in lista_mutantes:
            if so_m and quebra not in so_m:
                continue
            if feitos.get(nome) != "PASSOU":
                r = {"teste": "mutante_" + quebra, "estado": "PULADO", "motivo": "o teste %s nao passou" % nome, "s": 0}
            else:
                for g in (A, B):
                    g.exec("teste quebrar %s" % quebra)
                R.dormir(3.0)
                rr = rodar_um(nome, dict(testes)[nome], A, B, R)
                for g in (A, B):
                    g.exec("teste consertar tudo")
                R.dormir(3.0)
                pego = rr["estado"] != "PASSOU"
                r = {"teste": "mutante_" + quebra, "estado": "PASSOU" if pego else "FALHOU", "s": rr["s"],
                     "motivo": ("quebra pega: " if pego else "QUEBRA NAO PEGA (o teste %s nao prova nada): " % nome) + rr["motivo"]
                               + (_garantir_conexao(A, B, R) if testes is TESTES else "")}
            res.append(r)
            log("  %-17s %-7s %5.1fs  %s" % (r["teste"], r["estado"], r["s"], r["motivo"]))
            if _parou(A, B, res):
                return res
    for nome, fn in FINAIS:
        if so and nome not in so:
            continue
        falta = [p for p in PRECISAM[nome] if feitos.get(p) != "PASSOU"]
        r = ({"teste": nome, "estado": "PULADO", "motivo": "depende de " + ",".join(falta), "s": 0} if falta
             else rodar_um(nome, fn, A, B, R))
        res.append(r)
        log("  %-17s %-7s %5.1fs  %s" % (r["teste"], r["estado"], r["s"], r["motivo"]))
    return res


def _precisa(alvo, nome):
    pend = list(PRECISAM.get(alvo, []))
    while pend:
        p = pend.pop()
        if p == nome:
            return True
        pend += PRECISAM.get(p, [])
    return False


def avaliar(esperados, resultados):
    """PASSOU so se todo teste esperado rodou e passou. Teste que nao imprimiu resultado conta como FALHOU."""
    por = {r["teste"]: r for r in resultados}
    if not esperados:
        return "FALHOU"
    for t in esperados:
        r = por.get(t)
        if r is None or r.get("estado") != "PASSOU":
            return "FALHOU"
    return "PASSOU"


# =====================================================================================================
# Mundo falso: dois "jogos" com as mesmas respostas da ponte e as mesmas quebras do mod, para testar os
# testes sem abrir o jogo (padrao fakeworld do coop-anything).
# =====================================================================================================
class RelogioFalso:
    def __init__(self):
        self.t = 0.0

    def agora(self):
        return self.t

    def dormir(self, s):
        self.t += s


class MundoFalso:
    def __init__(self, relogio, sem_npcs=False):
        self.R = relogio
        self.A = JogoFalso(self, 1, [888.5, -125.6, 22.3])
        self.B = JogoFalso(self, 2, [890.0, -125.6, 22.3])   # 1,5 m ao lado, como no jogo
        self.A.outro, self.B.outro = self.B, self.A
        self.npcs = [] if sem_npcs else [{"uid": "%08X" % (0xA000 + i), "pos": [880.0 + i, -120.0, 22.3]} for i in range(6)]
        self.portas = {"B14965D7": {"pos": [889.0, -126.0, 22.3], "fechaSozinha": True},
                       "16420071": {"pos": [880.0, -110.0, 22.3], "fechaSozinha": False}}
        for g in (self.A, self.B):
            g.portas = {k: False for k in self.portas}
        self.queda_ini, self.queda_fim = -1.0, -1.0   # simulador de rede ruim (vale para os dois sentidos)
        self.fuga_ini = None       # o NPC 0 foge do fantoche depois de um golpe com estimulo
        self.morto_uid = None
        for i, k in enumerate(self.npcs):
            k["roupa"] = 0x1000 + i
        self.tmp = Path(tempfile.mkdtemp(prefix="sdcoop_falso_"))   # data/ das copias falsas (saves)
        atexit.register(shutil.rmtree, str(self.tmp), True)
        for g in (self.A, self.B):
            g.pasta = self.tmp / ("copia%d" % g.n)
            (g.pasta / "data").mkdir(parents=True)
            (g.pasta / "data" / "HK Autosave Slot").write_bytes(_save_falso(g.n, 2000 + g.n))
            (g.pasta / "data" / "HK GameSlot 1").write_bytes(_save_falso(g.n, 1000 + g.n))
            (g.pasta / "data" / "HK Options").write_bytes(b"opcoes %d" % g.n)
        self.criados = {}          # n -> posicao do veiculo criado por "veic criar" (ainda sem dono)
        self.carro = None          # o veiculo coop: pos, frente, lado, motorista, passageiro, empurrao

    def carro_passo(self):
        c = self.carro
        if not c:
            return
        t = self.R.agora()
        t0, c["t"] = c["t"], t
        ini, fim, v = c["empurra"]
        dt = max(0.0, min(t, fim) - max(t0, ini))
        dono = self.A if c["motorista"] == 1 else self.B if c["motorista"] == 2 else None
        for k in range(max(1, int(dt / 0.05))):
            passo = [c["frente"][i] * v * dt / max(1, int(dt / 0.05)) for i in range(3)]
            nova = [c["pos"][i] + passo[i] for i in range(3)]
            outro = dono.outro if dono else None
            if outro and outro.papel == 0 and dist(nova, outro.pos) < 2.0 and v:
                if "veicfantasma" in dono.quebras:
                    break                       # no jogo do dono o fantoche e uma parede: o carro para
                if outro.caido_ate < t:
                    outro.caido_ate, outro.atrop = t + 3.0, outro.atrop + 1
            c["pos"] = nova

    def npc_pos(self, k):
        p = list(k["pos"])
        if self.fuga_ini is not None and k is self.npcs[0]:
            p[0] += 4.0 * min(self.R.agora() - self.fuga_ini, 6.0)
        return p

    def em_queda(self):
        return self.queda_ini <= self.R.agora() < self.queda_fim


def _save_falso(n, quando):
    """Arquivo com cabecalho de save (TC01, versao 6, FILETIME) e corpo qualquer, ~28 KB."""
    corpo = bytes((i * 7 + n) & 0xFF for i in range(28000))
    cab = b"TC01" + struct.pack("<IQ", 0x00060001, quando) + b"$SGTITLE_POPSTAR_START".ljust(32, b"\0")
    return cab + struct.pack("<I", 0x34 + len(corpo) + 4) + corpo + b"\0\0\0\0"


class JogoFalso:
    def __init__(self, mundo, n, pos):
        self.m, self.n, self.pos = mundo, n, list(pos)
        self.modo, self.conectado, self.quebras = "desligado", False, set()
        self.fantoche_vivo_em = None
        self.fantoche_pos = None
        self.poses = 0
        self.avaliacoes = 0
        self.ult_t = 0.0
        self.outro = None
        self.portas = {}
        self.morto = False
        self.crash_txt, self.crash_dmp = None, 0
        self.cb = {"golpesEnviados": 0, "golpesRecebidos": 0, "golpesAplicados": 0, "danosEnviados": 0,
                   "danosRecebidos": 0, "danosAplicados": 0, "semAlvo": 0, "danosIgnorados": 0, "vida": 200.0, "alvoUid": "00000000",
                   "alvoVidaAntes": -1, "alvoVida": -1, "vidaAntesDano": -1, "estimulos": 0,
                   "faccaoFantoche": 2, "faccaoJogador": 2}
        self.separa = 90.0
        self.bonecos_roupa = {}    # convidado: uid -> roupa do boneco
        self.seg, self.clima = 30000.0 + 5000.0 * n, 0.3 * n   # cada copia comeca com hora e clima diferentes
        self.mundo_rx = 0
        self.papel = 0             # 4 motorista, 5 passageiro
        self.caido_ate, self.atrop = -1.0, 0
        self.replica_pos = None
        self.status = "Desligado"
        self.caos = ""
        self.ult_pacote = 0.0
        self.no_menu = False       # modo --menu: a copia fica parada no menu principal
        self.pagina = None         # tela CO-OP MODE: None (fechada) ou a aba aberta (ABAS_COOP)
        self.tela_desde = 0.0      # tela real (Options_Game) aberta desde; ela vive enquanto o painel esta aberto
        self.ultima_op = ""
        self.ini = {"nome": "Teste%d" % n}
        self.linha, self.editando, self.texto = 0, False, ""
        self.campo, self.ip_digitado = "", ""   # edicao: "nome" ou "ip" (JOIN BY IP)
        self.slot_carregado = -1               # host: slot que o START GAME carregou (0 = NEW CAMPAIGN)
        self.coop_dup = False      # defeito de proposito: o COOP entra de novo a cada volta ao menu
        self.anunciando = False
        self.parado_desde = None   # painel aberto com a quebra menutempo: desde quando o menu nao ve tecla
        self.splash = False        # caiu na tela Splash (abertura)
        self.na_sala = False       # convidado dentro da sala do outro (conectado pelo JOIN GAME)
        self.andamento = False     # convidado: entrou numa partida IN PROGRESS (carrega direto quando o save resolver)
        self.kbps, self.corromper = 32.0, False   # host: taxa do envio do save e "corromper o proximo" (teste)
        self.dl = None             # convidado baixando: {"ini", "dados", "ruim"}
        self.save_pronto = False   # convidado: ja resolveu o save nesta sala (tinha, baixou ou o host nao tem)
        self.save_falhas, self.save_slot, self.aviso = 0, 0, ""
        # o host anuncia por 2 interfaces (LAN e Radmin): a lista junta pelo nome + porta e fica com o 26.*
        self.ips = ["192.168.0.%d" % (10 + n), "26.0.0.%d" % n]
        self.voltas = 0
        self.dinheiro = 1000 * n
        # saves no disco (so o que a tela CO-OP MODE le): slot 1..4, 5 = autosave
        self.saves_disco = [{"slot": 5, "historia": "$SGTITLE_AUTO%d" % n, "data": 2000},
                            {"slot": 1, "historia": "$SGTITLE_SLOT%d" % n, "data": 1000}]
        self.pronto_local = self.pronto_enviado = False   # convidado: READY dele / o que chegou ao host
        self.escolha = self.escolha_enviada = 5           # host: save escolhido (0 = NEW CAMPAIGN) / o que chegou ao convidado
        self.placar_aberto, self.placar_desde, self.placar_quadros, self.teclas_passadas = False, 0.0, 0, 0

    def netprobe_versao(self):
        if "versao" in self.quebras:
            return False, "FALHA: o jogo aceitou uma versao diferente."
        self.status = "Recusado: versao do mod diferente (amigo 106, voce 6)"
        return True, "RECUSADO pelo jogo (versao dele 6): OK"

    def _passo(self):
        t = self.m.R.agora()
        dtt, self.ult_t = t - self.ult_t, t
        o = self.outro
        self.seg = (self.seg + 30.0 * dtt) % 86400.0
        if self.m.em_queda():
            # Tempo limite padrao do ENet (~5 s): com a quebra "queda" a conexao cai; sem ela, so para de chegar pacote.
            if self.conectado and ("queda" in self.quebras or "queda" in o.quebras) and t - self.m.queda_ini > 5.0:
                self.conectado = o.conectado = False
                self.fantoche_pos = o.fantoche_pos = None
            return
        if self.conectado:
            self.ult_pacote = t
        if self.modo == "convidado" and self.conectado and "mundo" not in o.quebras:
            self.seg, self.clima = o.seg, o.clima
            self.mundo_rx += 1
        if self.conectado and self.fantoche_vivo_em is not None and t >= self.fantoche_vivo_em:
            if self.fantoche_pos is None:
                self.fantoche_pos = list(o.pos)
            if "pos" not in self.quebras:
                self.fantoche_pos = list(o.pos)
            self.avaliacoes += int(dtt * 30)
            if "pose" not in self.quebras:
                self.poses += int(dtt * 30)

    def _veic_cmd(self, p):
        m, o = self.m, self.outro
        c = m.carro
        if p[1] == "motos":
            self.motos = len(MOTOS)
        elif p[1] == "apagar":
            # quebra "veicesquecer": a moto apagada logo depois da garupa descer continua sendo lida; o mod dos
            # veiculos para de rodar (excecao todo quadro) e a garupa nao fica mais disponivel
            if "veicesquecer" in (self.quebras | o.quebras) and m.R.agora() - getattr(m, "desceu_em", -99) < 8.0:
                m.veic_travado = True
        elif p[1] == "criar":
            nome = p[2] if len(p) > 2 else ""
            m.criados[self.n] = ([self.pos[0] + 4.0, self.pos[1] + 2.0, self.pos[2]], 1 if nome == "moto" else dict(MOTOS).get(nome, 2))
        elif p[1] == "entrar" and self.papel == 0:
            cp, tipo = m.criados.get(self.n, (None, 2))
            if cp and dist(cp, self.pos) < 12.0:
                m.carro = {"id": "80000002", "pos": list(cp), "frente": [1.0, 0.0, 0.0], "lado": [0.0, -1.0, 0.0], "motorista": self.n,
                           "passageiro": None, "empurra": (0.0, 0.0, 0.0), "t": m.R.agora(), "tipo": tipo}
                del m.criados[self.n]
                self.papel = 4
        elif p[1] == "sair" and self.papel and c:
            # quebra "veicdescer": a garupa sai do banco mas fica presa a moto (anda com ela)
            self.arrastado = self.papel == 5 and c.get("tipo") == 1 and "veicdescer" in self.quebras
            # quebra "danoveic": o host manda ao convidado a batida da moto no fantoche (ele morre)
            if self.papel == 5 and c.get("tipo") == 1:
                m.desceu_em = m.R.agora()
            if self.papel == 5 and "danoveic" in (self.quebras | o.quebras):
                self.vida_zero = True
            c["motorista" if self.papel == 4 else "passageiro"] = None
            self.papel = 0
            self.pos = [c["pos"][i] - c["lado"][i] * 2.0 for i in range(3)]
        elif p[1] == "queda" and self.papel and c:
            # a queda do jogo numa batida; com o mod, o jogo do piloto avisa a garupa e ela e jogada tambem
            t = m.R.agora()
            jogados = [self]
            if self.papel == 4 and c["passageiro"] == o.n and c.get("tipo") in (1, 6) and self.conectado and not {"veicqueda", "veicquedafant"} & set(self.quebras):
                jogados.append(o)
            c["empurra"] = (0.0, 0.0, 0.0)
            for g, d in zip(jogados, (6.0, 8.0)):
                c["motorista" if g.papel == 4 else "passageiro"] = None
                g.papel, g.caido_ate = 0, t + 3.0
                g.pos = [c["pos"][i] + c["frente"][i] * d for i in range(3)]
        elif p[1] == "empurrar" and c and c["motorista"] == self.n:
            t = m.R.agora()
            c["empurra"] = (t, t + (float(p[3]) if len(p) > 3 else 3.0), float(p[2]) / 3.6)
        elif p[1] == "por" and c and self.papel == 4:
            c["pos"] = [float(x) for x in p[2:5]]
            a = math.radians(float(p[5]) if len(p) > 5 else 0.0)
            c["frente"], c["lado"] = [math.cos(a), math.sin(a), 0.0], [math.sin(a), -math.cos(a), 0.0]

    def _veic_vejo(self):
        """Posicao do veiculo coop neste jogo (o de verdade no dono, a replica no outro) ou None."""
        c = self.m.carro
        if not c:
            return None
        if c["motorista"] == self.n or (c["motorista"] is None and self.papel):
            return list(c["pos"])
        o = self.outro
        if self.conectado and "veic" not in o.quebras and ("veicfisica" not in self.quebras or self.replica_pos is None):
            self.replica_pos = list(c["pos"])
        return self.replica_pos

    def _tecla(self, k):
        c, o = self.m.carro, self.outro
        if k == "e" and self.papel in (4, 5):
            self._veic_cmd(["veic", "sair"])
        elif k == "e" and self.papel == 0 and self._carona_disp() and "veicaliado" in self.quebras:
            c["motorista"], self.papel, o.papel = self.n, 4, 0      # o jogo sem o mod: rouba o carro do amigo
            o.pos = [c["pos"][i] + c["lado"][i] * 2.0 for i in range(3)]
        elif k == "f" and self._carona_disp():
            c["passageiro"], self.papel, self.arrastado = self.n, 5, False

    def _carona_disp(self):
        c = self.m.carro
        vp = self._veic_vejo()
        return bool(self.papel == 0 and c and c["motorista"] == self.outro.n and vp and dist(vp, self.pos) < 6.0
                    and not getattr(self.m, "veic_travado", False))

    def _veiculos(self):
        c, o = self.m.carro, self.outro
        vp = self._veic_vejo()
        lista = []
        if c and vp:
            lista.append({"id": c["id"], "arq": "8CB0BCCA", "epoca": 1, "dono": c["motorista"] == self.n, "replica": c["motorista"] != self.n,
                          "amigoMotorista": c["motorista"] == o.n, "amigoPassageiro": c["passageiro"] == o.n,
                          "fantocheDentro": o.n in (c["motorista"], c["passageiro"]), "euDentro": self.papel > 0, "pos": vp, "vel": [0.0, 0.0, 0.0],
                          "erro": dist(vp, c["pos"]), "erroAng": 0.0, "alvo": list(c["pos"]), "lado": list(c["lado"]), "frente": list(c["frente"]), "tipo": c.get("tipo", 2)})
        pos = vp if ((self.papel or getattr(self, "arrastado", False)) and vp) else self.pos
        return {"noVeiculo": self.papel > 0, "papel": self.papel, "id": c["id"] if (c and self.papel) else "00000000",
                "caronaDisp": self._carona_disp(), "arq": "8CB0BCCA" if self.papel else "00000000", "pos": list(pos), "vel": [0.0, 0.0, 0.0],
                "caido": self.m.R.agora() < self.caido_ate, "vida": 0.0 if getattr(self, "vida_zero", False) else 200.0, "enviados": 0, "recebidos": 0, "criados": 0, "teleportes": 0, "trocasDono": 0,
                "atropelamentos": self.atrop, "lista": lista, "motosFeitas": getattr(self, "motos", 0),
                "motosBoas": getattr(self, "motos", 0), "motosCriando": False}

    def exec(self, cmd):
        self._passo()
        self.m.carro_passo()
        p = cmd.split()
        if p[0] == "veic" and len(p) > 1:
            self._veic_cmd(p)
        elif p[:3] == ["teste", "tecla", "tab"]:
            if p[3:4] == ["baixo"] and not self.no_menu:
                self._placar_quadros()
                self.placar_aberto, self.placar_desde = True, self.m.R.agora()
            elif p[3:4] == ["cima"] and "placarsoltar" not in self.quebras:
                self.placar_aberto = False
        elif p[:3] == ["teste", "foco", "perder"]:
            if "placarsoltar" not in self.quebras:
                self.placar_aberto = False
        elif p[0] == "desconectar":
            self.conectado = self.outro.conectado = False
            self.fantoche_pos = self.outro.fantoche_pos = None
            if self.modo == "convidado":
                self.modo = "desligado"
        elif p[:2] == ["teste", "tecla"] and p[2].lower() == "m":
            if not self.no_menu and "mapam" not in self.quebras:
                self.m_mapa = getattr(self, "m_mapa", 0) + 1
                self.mapa_aberto = True
        elif p[:2] == ["teste", "tecla"] and p[2].lower() == "k":
            if self.placar_aberto and "placartrava" not in self.quebras:
                self.teclas_passadas += 2
        elif p[:2] == ["teste", "pausamouse"] and len(p) > 2:
            self.pausa_mouse = 1e6 if p[2] == "fora" else None if p[2] == "off" else float(p[2])
        elif p[:3] == ["teste", "tecla", "baixo"] and getattr(self, "pausa_aberta", False) and not self.pagina:
            self.pausa_sel = (getattr(self, "pausa_sel", 0) + 1) % 8
        elif p[:2] == ["teste", "tecla"] and p[2].lower() == "esc" and not self.pagina and not self.no_menu:
            if getattr(self, "mapa_aberto", False):
                self.mapa_aberto = False
            else:
                self.pausa_aberta = not getattr(self, "pausa_aberta", False)
                self.pausa_desde = self.m.R.agora()
                self.pausa_sel = 0
        elif p[:2] == ["teste", "tecla"] and p[2].lower() == "esc" and self.pagina:
            self._voltar()
        elif p[:2] == ["teste", "tecla"] and p[2].lower() == "backspace" and self.pagina:
            if "cliquefora" in self.quebras and not self.editando:
                self._voltar()
        elif p[:2] == ["teste", "tecla"] and p[2].lower() in ("q", "e") and self.pagina and not self.editando:
            i = ABAS_COOP.index(self.pagina) + (1 if p[2].lower() == "e" else -1)
            self._abrir_aba(ABAS_COOP[i % len(ABAS_COOP)])
        elif p[:2] == ["teste", "clique"]:
            if "cliquefora" in self.quebras and self.pagina and not self.editando:
                self.pagina, self.linha = None, 0
        elif p[:2] == ["teste", "tecla"] and self.splash:
            self.splash = False
        elif p[:2] == ["teste", "tecla"]:
            self._tecla(p[2].lower())
        elif p[0] == "placar" and len(p) > 1 and p[1] in ("abrir", "fechar"):
            self._placar_quadros()
            self.placar_aberto, self.placar_desde = p[1] == "abrir", self.m.R.agora()
        elif p[:2] == ["teste", "dinheiro"]:
            self.dinheiro = int(p[2])
        elif p[0] == "nome" and len(p) > 1:
            self.ini["nome"] = p[1]
        elif p[0] == "host":
            self.modo = "host"
        elif p[:2] == ["menu", "escolher"] and self.no_menu:
            item = self._menu_itens()[int(p[2])]
            if item == "COOP":
                self.pagina, self.linha, self.tela_desde = "LOBBY", 1, self.m.R.agora()
                self._auto_hospedar()
            elif item == "$PAUSE_CONTINUE_GAME":
                self.no_menu, self.pagina = False, None
        elif p[:2] == ["menu", "sair_sala"]:
            self._sair_sala()
            self.pagina, self.editando, self.linha = None, False, 0     # sair da sala fecha a tela
        elif p[:2] == ["menu", "aba"] and self.pagina:
            self._abrir_aba(ABAS_COOP[int(p[2])])
        elif p[:2] == ["menu", "personagem"] and len(p) > 2:
            self.ini["personagem"] = p[2].replace("_", " ")
        elif p[:2] == ["menu", "pronto"] and self.na_sala and self.conectado:
            self.pronto_local = p[2] == "1"
            if "pronto" not in self.quebras:
                self.pronto_enviado = self.pronto_local
        elif p[:2] == ["menu", "save"] and self.anunciando:
            self._escolher(int(p[2]))
        elif p[:2] == ["menu", "save_kbps"]:
            self.kbps = float(p[2])
        elif p[:2] == ["menu", "save_corromper"]:
            self.corromper = p[2] == "1"
        elif p[:2] == ["menu", "recarregar_saves"]:
            pass
        elif p[:2] == ["menu", "linha"] and self.pagina:
            self.linha = int(p[2])
        elif p[:2] == ["menu", "aceitar"] and self.pagina and not self.editando:
            self._aceitar()
        elif p[:2] == ["menu", "aceitar"] and self.pagina and self.editando:
            self._terminar_edicao()
        elif p[:2] == ["menu", "digitar"] and self.editando:
            self.texto += " ".join(p[2:])
        elif p[:2] == ["menu", "nome"] and self.pagina and len(p) > 2:
            self.pagina, self.linha, self.ultima_op, self.editando, self.campo = "OPTIONS", 0, "coop_nome", False, "nome"
            if "menunome" not in self.quebras:
                self.ini["nome"] = " ".join(p[2:])
        elif p[:2] == ["menu", "voltar"] and self.pagina:
            self._voltar()
        elif p[:2] == ["menu", "sair_para_menu"] and not self.no_menu:
            self.no_menu, self.voltas = True, self.voltas + 1
        elif p[0] == "conectar":
            self.modo = "convidado"
            self.conectado = self.outro.conectado = True
            for g in (self, self.outro):
                g.fantoche_vivo_em = self.m.R.agora() + 5
        elif p[:2] == ["teste", "mover"]:
            self.arrastado = self.vida_zero = False
            for i in range(3):
                self.pos[i] += float(p[2 + i])
        elif p[:2] == ["teste", "quebrar"]:
            self.quebras.add(p[2])
        elif p[:2] == ["teste", "consertar"]:
            self.m.veic_travado = False
            self.quebras.clear()
        elif p[:2] == ["teste", "golpe"] and self.modo == "convidado" and self.m.npcs:
            if "golpe" not in self.quebras:
                self.cb["golpesEnviados"] += 1
                h = self.outro.cb
                h["golpesRecebidos"] += 1
                h["golpesAplicados"] += 1
                h["alvoUid"] = self.m.npcs[0]["uid"]
                vida = h["alvoVida"] if h["alvoVida"] >= 0 else 150.0
                h["alvoVidaAntes"], h["alvoVida"] = vida, max(0.0, vida - float(p[2]))
                if "reacao" not in self.quebras:
                    h["estimulos"] += 1
                    if self.m.fuga_ini is None:
                        self.m.fuga_ini = self.m.R.agora()
        elif p[:2] == ["teste", "apanhar"] and self.modo == "host" and self.m.npcs:
            if "dano" not in self.quebras:
                self.cb["danosEnviados"] += 1
                c = self.outro.cb
                c["danosRecebidos"] += 1
                c["danosAplicados"] += 1
                c["vidaAntesDano"] = c["vida"]
                c["vida"] -= float(p[2])
        elif p[:2] == ["teste", "batida"] and self.modo == "host":
            if "danoveic" in self.quebras:
                self.cb["danosEnviados"] += 1
                c = self.outro.cb
                c["danosRecebidos"] += 1
                c["danosAplicados"] += 1
                c["vidaAntesDano"] = c["vida"]
                c["vida"] -= float(p[2])
            else:
                self.cb["danosIgnorados"] += 1
        elif p[:2] == ["npcs", "separa"]:
            self.separa = float(p[2]) or 90.0
        elif p[:2] == ["npcs", "refazer"]:
            self.bonecos_roupa = {}
        elif p[:3] == ["teste", "crash", "agora"]:
            self.morto = True
            if "crash" not in self.quebras and not getattr(self, "crash_quebrado", False):
                self.crash_txt = "[00:00:00] sdcoop 0.4.0 (copia %d): o jogo caiu\nCodigo C0000005 em dinput8.dll+0x1234\n" % self.n
                self.crash_dmp = 900000
        elif p[0] == "caos":
            if len(p) >= 2 and p[1] == "queda":
                self.caos = self.caos or "lan"
                self.m.queda_ini, self.m.queda_fim = self.m.R.agora(), self.m.R.agora() + float(p[2])
            elif len(p) >= 2:
                self.caos = "" if p[1] == "0" else p[1]
        elif p[0] == "hora":
            self.seg = float(p[1]) * 3600.0
        elif p[0] == "clima":
            self.clima = float(p[1])
        elif p[0] == "porta" and p[1] in ("abrir", "fechar"):
            abrir = p[1] == "abrir"
            self.portas[p[2]] = abrir
            if self.conectado and "porta" not in self.quebras:
                self.outro.portas[p[2]] = abrir
        return {"ok": True, "output": ""}

    def vivo(self):
        return not self.morto

    def problema(self):
        if getattr(self, "caixa_erro", None):
            return "a copia %d mostrou uma janela de erro: %s" % (self.n, self.caixa_erro)
        return None if not self.morto else "a copia %d fechou sozinha" % self.n

    def relatorio_crash(self):
        return self.crash_txt, self.crash_dmp

    def state(self, secoes=None):
        self._passo()
        self._tempo_menu()
        self._baixar()
        self.outro._baixar()
        self._carregar_andamento()
        self._miniatura()
        self.m.carro_passo()
        cb = dict(self.cb)
        if self.modo == "host" and self.m.npcs and cb["alvoUid"] != "00000000":
            cb["alvoPos"] = self.m.npc_pos(self.m.npcs[0])
        st = {
            "combate": cb,
            "mod": {"versao": "0.4.0", "buildConhecido": True, "quebras": len(self.quebras), "copia": self.n},
            "jogo": {"noMapa": not self.no_menu, "pos": list(self.pos), "dinheiro": self.dinheiro},
            "placar": self._placar(),
            "pausaMenu": self._pausa_menu(),
            "menu": {"tela": self.no_menu and not self.splash, "quadrosNoJogo": 0 if self.no_menu else 1000, "noMenuPrincipal": self.no_menu and not self.splash and not self.pagina, "telaReal": self._tela_real(), "itens": [] if "menuler" in self.quebras or not self.no_menu else self._menu_itens(),
                     "textos": [] if "menuler" in self.quebras or not self.no_menu else ["CO-OP MODE" if x == "COOP" else x for x in self._menu_itens()],
                     "selecionado": 0, "telaCoop": bool(self.pagina), "subitens": self._linhas_coop(),
                     "saves": sorted(self.saves_disco, key=lambda x: -x["data"]) + [{"slot": 0, "historia": "NEW CAMPAIGN", "data": 0}],
                     "titulo": self._titulo(), "ultimaOp": self.ultima_op,
                     "nome": self.ini["nome"], "editandoNome": self.editando, "console": False,
                     "anunciando": self.anunciando, "telaLista": self.pagina == "FRIEND LIST",
                     "partidas": self._partidas() if self.pagina == "FRIEND LIST" else [], "lobby": self._lobby(),
                     "aba": self.pagina or "", "jogadores": self._jogadores(), "coroa": 0 if self._jogadores() else -1,
                     "botao": self._botao(), "saveTexto": self._save_texto(), "personagem": self._personagem(), "slotCarregado": self.slot_carregado,
                     "alfaPainel": (1.0 if "painelpisca" in self.quebras else self._tela_real()["entrada"]) if self.pagina else 0.0,
                     "ret": {"painel": [0.0837, 0.3209, 0.7584, 0.7046]} if self.pagina else {},
                     "fundoPainel": (0.87 if "fundo" in self.quebras else 0.65) if self.pagina else 0.0,
                     "progresso": self._progresso(), "barraVisivel": self._lobby().get("aberto", False) and self._progresso() >= 0,
                     "podeComecar": (not (self.dl or self.outro.dl) or "savecinza" in self.quebras) and self._todos_prontos(), "aviso": self.aviso,
                     "pronto": self.pronto_local, "prontoRemoto": self._todos_prontos() and self._com_convidado(),
                     "escolha": self._escolha_vista(), "historiaEscolhida": self._historia_escolhida(),
                     "saveFalhas": self.save_falhas, "saveSlot": self.save_slot, "saveContinuar": self._save_continuar()},
            "veiculos": self._veiculos(),
            "rede": {"modo": self.modo, "conectado": self.conectado, "pingMs": 1, "status": self.status,
                     "msSemPacote": (self.m.R.agora() - self.ult_pacote) * 1000.0},
            "caos": {"ativo": bool(self.caos), "perfil": self.caos, "emQueda": bool(self.caos) and self.m.em_queda(),
                     "envPerdidos": 40 if self.caos else 0, "recPerdidos": 40 if self.caos else 0},
            "mundo": {"tem": True, "segundos": self.seg, "velocidade": 30.0, "clima": self.clima, "climaAlvo": self.clima,
                      "enviados": 0, "recebidos": self.mundo_rx, "corrHora": 0, "corrClima": 0},
            "marcador": {"camera": True, "temAmigo": self.conectado and "marcador" not in self.quebras,
                         "eu": [0.02, -0.25, 4.0], "amigo": [0.3, 0.1, 5.0], "dist": dist(self.pos, self.outro.pos)},
            "fantoche": {"vivo": self.fantoche_pos is not None, "status": "vivo" if self.fantoche_pos else "sem fantoche",
                         "posesRede": self.poses, "avaliacoes": self.avaliacoes, **({"pos": self.fantoche_pos} if self.fantoche_pos else {})},
            "npcs": self._npcs(),
            "portas": {"perto": [{"nome": k, "aberta": v, "esq": True, "dir": True, "pos": list(self.m.portas[k]["pos"]), "dist": dist(self.m.portas[k]["pos"], self.pos),
                                  "fechaSozinha": self.m.portas[k]["fechaSozinha"]} for k, v in self.portas.items()]},
        }
        return {k: v for k, v in st.items() if not secoes or k in secoes}

    def _pausa_menu(self):
        aberta = getattr(self, "pausa_aberta", False)
        lay = "pausalayout" not in self.quebras
        return {"aberto": aberta, "aplicado": aberta and lay, "quadros": 0,
                "lista": [164, 229] if lay else [938.7, 304], "titulo": [-458, -359] if lay else [0, 0],
                "infoY": -2000 if lay else 74, "passesEfeito": 20 if "pausaefeito" in self.quebras else 0,
                "filtroLigado": aberta and "pausaefeito" in self.quebras, "efeitosBloqueados": 0,
                "cchar": [309, 106.5] if lay else [767, 465.5], "arte": self._pausa_arte(aberta),
                "escuro": {"visivel": aberta and "pausaescuro" not in self.quebras, "alfaBorda": 0.55, "ate": 0.45},
                "porta": self._pausa_porta(aberta)}

    def _pausa_porta(self, aberta):
        """Como pausamenu.cpp: 8 opcoes (mc_slot0..7); porta entreaberta -30 graus com perspectiva 80, so a selecionada fecha."""
        ok = aberta and "pausaporta" not in self.quebras
        sel = getattr(self, "pausa_sel", 0)
        slots = []
        for i in range(8):
            y = i * 48.0
            f = (1.0 if i == sel else 0.0) if ok else 1.0   # so a selecionada; o mouse perto nao mexe
            slots.append({"y": y, "centro": y + 20, "f": f, "rot": -30.0 * (1 - f)})
        return {"visivel": ok, "abertura": -30.0, "perspectiva": 80.0 if ok else 0.0, "selecionado": sel,
                "maiorPasso": 9.4 if ok else 0.0, "slots": slots if ok else []}

    def _pausa_arte(self, aberta):
        """Fenix em tinta (TATTOO_PHOENIX_000..059, 30 qps) atras da lista da pausa, no palco 1920x1080."""
        ok = aberta and "pausaarte" not in self.quebras
        q = min(59, int((self.m.R.agora() - getattr(self, "pausa_desde", 0)) * 30)) if ok else 0
        return {"texturas": 60, "quadro": q, "visivel": ok, "ret": [40, 150, 720, 830], "opacidade": 0.45}

    def _placar(self):
        """Como o placar.cpp: host primeiro; o amigo sem pacote ha > 5 s vira DISCONNECTED (> 1,5 s LAGGING)."""
        linhas = []
        if self.conectado and self.modo in ("host", "convidado"):
            ms = (self.m.R.agora() - self.ult_pacote) * 1000.0
            amigo = "DISCONNECTED" if ms > 5000 else "LAGGING" if ms > 1500 else "CONNECTED"
            host, conv = (self, self.outro) if self.modo == "host" else (self.outro, self)
            for pos, g in ((1, host), (2, conv)):
                eu = g is self
                linhas.append({"pos": pos, "nome": g.ini["nome"], "local": eu, "ping": 1,
                               "dinheiro": g.dinheiro if eu or "placarinfo" not in g.quebras else None,
                               "status": "CONNECTED" if eu else amigo})
        elif not self.no_menu:
            linhas.append({"pos": 1, "nome": self.ini["nome"], "local": True, "ping": 0, "dinheiro": self.dinheiro, "status": "SOLO"})
        self._placar_quadros()
        tela = [" | ".join(_campos_linha(l)) for l in linhas] if self.placar_aberto else []
        return {"aberto": self.placar_aberto, "linhas": linhas, "quadros": self.placar_quadros, "titulo": "PLAYERS IN SESSION",
                "texturas": 0 if "placartextura" in self.quebras else 7, "linhasNaTela": tela,
                "retangulo": [0.0125, 0.022, 0.27, 0.15], "tamanhosLetra": [13.6, 13.6],
                "fotos": 2, "teclasPassadas": self.teclas_passadas, "mParaMapa": getattr(self, "m_mapa", 0),
                "animInicio": 1.0 if "placaranim" in self.quebras else 0.0, "anim": 1.0,
                "dinheiroHud": {"visivel": not self.no_menu and "dinheirohud" not in self.quebras,
                                "texto": "HK $" + format(int(self.dinheiro), ","), "ret": [0.09, 0.935, 0.175, 0.965]}}

    def _placar_quadros(self):
        t = self.m.R.agora()
        if self.placar_aberto:
            self.placar_quadros += int((t - self.placar_desde) * 60)
        self.placar_desde = t

    def _tempo_menu(self):
        t = self.m.R.agora()
        if self.no_menu and self.pagina and "menutempo" in self.quebras and not self.splash:
            if self.parado_desde is None:
                self.parado_desde = t
            elif t - self.parado_desde > 60.0:
                self.splash, self.pagina = True, None
        else:
            self.parado_desde = None

    def _tem_save(self):
        d = self.pasta / "data"
        return any(_cabecalho_ok((d / n).read_bytes()) for n in NOMES_SAVE if (d / n).is_file())

    def _save_continuar(self):
        """Indice que o Continue carrega (autosave 4, GameSlot N -> N-1) ou -1."""
        d, melhor, quando = self.pasta / "data", -1, -1
        for i, n in enumerate(NOMES_SAVE):
            b = (d / n).read_bytes() if (d / n).is_file() else b""
            if _cabecalho_ok(b) and struct.unpack_from("<Q", b, 8)[0] >= quando:
                melhor, quando = (4 if i == 0 else i - 1), struct.unpack_from("<Q", b, 8)[0]
        return melhor

    def _baixar(self):
        """Convidado sem save na sala: baixa o do host a o.kbps; a 1a vez vem corrompida se o host pediu."""
        o, t = self.outro, self.m.R.agora()
        if self.dl is None:
            if self.na_sala and self.conectado and self.no_menu and not self.save_pronto:
                self.save_pronto = True
                dados = None if self._tem_save() else _save_mais_recente(o)
                if dados:
                    self.dl = {"ini": t, "dados": dados, "ruim": o.corromper}
                    o.corromper = False
            return
        dados = self.dl["dados"]
        if (t - self.dl["ini"]) * o.kbps * 1024 < len(dados):
            return
        if self.dl["ruim"]:
            if "savecrc" not in self.quebras:
                self.save_falhas += 1                   # CRC errado: recusa e pede de novo
                self.dl = {"ini": t, "dados": dados, "ruim": False}
                return
            dados = dados[:100] + bytes([dados[100] ^ 0xFF]) + dados[101:]
        self.dl = None
        d = self.pasta / "data"
        livre = [i for i in range(1, 5) if not (d / ("HK GameSlot %d" % i)).exists()]
        slot = 1 if "saveporcima" in self.quebras else (livre[0] if livre else 0)
        if slot:
            (d / ("HK GameSlot %d" % slot)).write_bytes(dados)
            self.save_slot = slot

    def _miniatura(self):
        if not hasattr(self, "pasta"):
            return
        t, mini = self.m.R.agora(), self.pasta / "sdcoop_lobby.bmp"
        if self.no_menu:
            self._mapa_desde = self._mini_base = None
            return
        d = self.pasta / "data"
        ult = max([(d / n).stat().st_mtime for n in NOMES_SAVE if (d / n).is_file()] or [0.0])
        if getattr(self, "_mapa_desde", None) is None:
            self._mapa_desde, self._mini_base = t, ult
        if "minisave" in self.quebras:
            if t - self._mapa_desde >= 5:
                mini.write_bytes(b"BM" + b"\0" * 4000)
        elif ult > self._mini_base:
            self._mini_base = ult
            mini.write_bytes(b"BM" + b"\0" * 4000)

    def _carregar_andamento(self):
        """Convidado numa partida em andamento: com o save resolvido (tinha ou baixou), carrega direto."""
        o = self.outro
        if ("voltamenu" in self.quebras and self.modo == "convidado" and self.conectado and not self.na_sala
                and self.no_menu and not o.no_menu and not self.splash):
            self.no_menu, self.pagina = False, None
        if (self.andamento and self.na_sala and self.conectado and self.no_menu and self.save_pronto and self.dl is None
                and not o.no_menu and "andamento" not in o.quebras):
            self.no_menu, self.pagina, self.andamento = False, None, False
            for g in (self, o):
                g.fantoche_vivo_em = self.m.R.agora() + 5

    def _progresso(self):
        g = self if self.dl else self.outro if self.outro.dl else None
        if not g:
            return -1
        return min(1.0, (self.m.R.agora() - g.dl["ini"]) * g.outro.kbps * 1024 / len(g.dl["dados"]))

    def _sair_sala(self):
        o = self.outro
        hostsaiu = self.anunciando and o.na_sala
        if hostsaiu and "hostsaiu" not in o.quebras:
            o.aviso, o.pagina, o.linha = "THE HOST LEFT THE LOBBY", "FRIEND LIST", 0
        for g in (self, o):
            g.dl, g.save_pronto, g.andamento = None, False, False
            g.pronto_local = g.pronto_enviado = False
        if self.anunciando or self.na_sala or (self.conectado and (o.anunciando or o.na_sala)):
            for g in (self, o):
                if g.anunciando or g.na_sala:
                    g.conectado = False
            self.conectado = o.conectado = False
            if self.na_sala:
                self.modo = "desligado"
            if o.na_sala and self.anunciando:
                o.na_sala, o.modo = False, "desligado"
        self.anunciando = self.na_sala = False
        if hostsaiu and o.pagina:
            o._auto_hospedar()            # a tela do convidado continua aberta: ele vira host da sala dele

    def _auto_hospedar(self):
        """Tela aberta sem rede: abre a sala (na mesma maquina a porta do outro host ocupada impede)."""
        if not (self.anunciando or self.na_sala or self.conectado or self.outro.anunciando):
            self.anunciando, self.modo, self.ultima_op = True, "host", "coop_host"

    def _abrir_aba(self, aba):
        self.pagina, self.editando, self.linha = aba, False, 1 if aba == "LOBBY" else 0

    def _escolher(self, slot):
        self.escolha = slot
        self.outro.pronto_enviado = False             # o host zera o READY que via
        if "escolha" not in self.quebras:
            self.escolha_enviada = self.escolha
            self.outro.pronto_local = False           # o convidado zera ao receber

    def _ordem_saves(self):
        return [x["slot"] for x in sorted(self.saves_disco, key=lambda x: -x["data"])] + [0]

    def _save_texto(self):
        e = self._escolha_vista()
        return {0: "NEW CAMPAIGN", 5: "AUTOSAVE", -1: ""}.get(e, "SLOT %d" % e)

    def _personagem(self):
        if not self.na_sala:
            return PERSONAGENS[0]                     # o host e sempre o WEI SHEN
        p = self.ini.get("personagem") or PERSONAGENS[0]
        return p if p in PERSONAGENS else PERSONAGENS[0]

    def _botao(self):
        if self.pagina != "LOBBY" or self._sem_linhas():
            return ""
        if self.na_sala:
            return "NOT READY" if self.pronto_local else "READY"
        return "START GAME"

    def _jogadores(self):
        lb = self._lobby()
        if not lb.get("aberto"):
            return []
        o = self.outro
        host, conv = (self, o) if self.anunciando else (o, self)
        js = [{"nome": host.ini["nome"], "host": True, "pronto": True, "ping": 0}]
        if conv.na_sala and conv.conectado:
            js.append({"nome": conv.ini["nome"], "host": False,
                       "pronto": conv.pronto_local if conv is self else conv.pronto_enviado, "ping": 1})
        return js

    def _com_convidado(self):
        o = self.outro
        return self.anunciando and o.na_sala and o.conectado

    def _todos_prontos(self):
        return not self._com_convidado() or self.outro.pronto_enviado

    def _escolha_vista(self):
        if self.anunciando:
            return self.escolha
        return self.outro.escolha_enviada if self.na_sala and self.conectado else -1

    def _historia_escolhida(self):
        e = self._escolha_vista()
        host = self if self.anunciando else self.outro
        if e == 0:
            return "NEW CAMPAIGN"
        return next((s["historia"] for s in host.saves_disco if s["slot"] == e), "")

    def _comecar(self):
        """Host: START GAME. Os dois carregam o Continue; o convidado so se o SALA_COMECAR chegar."""
        o = self.outro
        self.ultima_op = "coop_comecar"
        if (self.dl or o.dl) and "savecinza" not in self.quebras:
            return                       # START GAME cinza enquanto o amigo baixa o save
        if not self._todos_prontos():
            return                       # START GAME cinza ate todos READY
        self.slot_carregado = self.escolha if "slotsave" not in self.quebras else self._ordem_saves()[0]
        for g in ([self] + ([o] if o.na_sala and "comecar" not in self.quebras else [])):
            g.no_menu, g.pagina = False, None
        if self.conectado and not o.no_menu:
            for g in (self, o):
                g.fantoche_vivo_em = self.m.R.agora() + 5

    def _tela_real(self):
        """Options_Game empilhada pelo mod: a lista nativa entra com alfa 0->100 de 0,6 s a 1,1 s."""
        if not (self.pagina and self.no_menu):
            return {"aberta": False, "escondidos": False, "movidos": False, "entrada": 0.0}
        e = min(1.0, max(0.0, (self.m.R.agora() - self.tela_desde - 0.6) / 0.5))
        return {"aberta": True, "escondidos": "telacoop" not in self.quebras, "movidos": "telacoop" not in self.quebras, "entrada": e}

    def _sem_linhas(self):
        return self.pagina == "LOBBY" and "menutela" in self.quebras

    def _titulo(self):
        return "CO-OP MODE" if self.pagina and not self._sem_linhas() else ""

    def _linhas_coop(self):
        if not self.pagina or self._sem_linhas():
            return []
        if self.pagina == "LOBBY":
            if self.na_sala:
                return ["CHARACTER: " + self._personagem(), self._botao(), "LEAVE LOBBY"]
            return ["SAVE: " + self._save_texto(), "START GAME", "LEAVE LOBBY"]
        if self.pagina == "OPTIONS":
            return ["NAME: " + (self.texto + "_" if self.editando and self.campo == "nome" else self.ini["nome"])]
        if self.pagina == "INVITE FRIENDS":
            return ["YOUR IP: %s:%d" % (self.ips[-1], PORTA_JOGO),
                    "JOIN BY IP: " + (self.texto + "_" if self.editando and self.campo == "ip" else self.ip_digitado)]
        return self._partidas()

    def _voltar(self):
        if self.editando:
            self.editando = False             # Esc na edicao: cancela, a aba fica
        elif self.pagina != "LOBBY":
            self._abrir_aba("LOBBY")
        else:
            self._sair_sala()                 # Esc na LOBBY: sai da sala e fecha a tela
            self.pagina, self.editando, self.linha = None, False, 0

    def _aceitar(self):
        self.aviso = ""
        linhas = self._linhas_coop()
        linha = linhas[self.linha].split(": ")[0] if self.linha < len(linhas) else ""
        if self.pagina == "LOBBY":
            if linha == "SAVE" and self.anunciando:
                ordem = self._ordem_saves()
                self._escolher(ordem[(ordem.index(self.escolha) + 1) % len(ordem)] if self.escolha in ordem else ordem[0])
            elif linha == "CHARACTER":
                p = self._personagem()
                self.ini["personagem"] = PERSONAGENS[(PERSONAGENS.index(p) + 1) % len(PERSONAGENS)]
            elif linha == "START GAME":
                self._comecar()
            elif linha in ("READY", "NOT READY") and self.conectado:
                self.pronto_local = linha == "READY"
                if "pronto" not in self.quebras:
                    self.pronto_enviado = self.pronto_local
            elif linha == "LEAVE LOBBY":
                self.ultima_op = "coop_sair"
                self._sair_sala()
                self.pagina, self.editando, self.linha = None, False, 0
        elif self.pagina == "OPTIONS" and self.linha == 0:
            self.ultima_op, self.editando, self.texto, self.campo = "coop_nome", True, self.ini["nome"], "nome"
        elif self.pagina == "INVITE FRIENDS" and self.linha == 1:
            self.ultima_op, self.editando, self.texto, self.campo = "coop_ip", True, "", "ip"   # IP novo: comeca vazio
        elif self.pagina == "FRIEND LIST" and self._partidas() != SEM_PARTIDA:
            self._entrar_na_sala()

    def _entrar_na_sala(self):
        o = self.outro                           # entra na sala do host e volta para a aba LOBBY
        if not (self.na_sala and self.conectado):
            if self.anunciando:
                self._sair_sala()                # sai da propria sala antes de entrar na do amigo
            self.ultima_op, self.na_sala, self.modo = "coop_conectar", True, "convidado"
            self.andamento = not o.no_menu
            self.conectado = o.conectado = True
        self._abrir_aba("LOBBY")

    def _terminar_edicao(self):
        self.editando = False
        t = self.texto.strip()
        if self.campo == "nome":
            if t and "menunome" not in self.quebras:
                self.ini["nome"] = t
            return
        self.ip_digitado = t
        ip, _, porta = t.partition(":")
        porta = int(porta) if porta.isdigit() else PORTA_JOGO
        o = self.outro
        if "joinip" in self.quebras or not o.anunciando or porta != PORTA_JOGO or ip not in ["127.0.0.1"] + o.ips:
            return
        self._entrar_na_sala()

    def _lobby(self):
        if not (self.anunciando or (self.na_sala and self.conectado)) or "lobby" in self.quebras:
            return {"aberto": False}
        o = self.outro
        host, conv = (self, o) if self.anunciando else (o, self)
        cheia = conv.na_sala and conv.conectado
        return {"aberto": True, "sessao": "%s's Session" % host.ini["nome"], "jogadores": "2 / 2" if cheia else "1 / 2",
                "historia": "Pop Star",
                "vagas": ["%s \u2014 HOST" % host.ini["nome"], "%s \u2014 GUEST" % conv.ini["nome"] if cheia else "EMPTY SLOT"]}

    def ler_ini(self, chave):
        return self.ini.get(chave)

    def _partidas(self):
        o = self.outro
        pacotes = [] if not o.anunciando or "anuncio" in o.quebras else [(o.ini["nome"], PORTA_JOGO, ip) for ip in o.ips]
        lista = {}
        for nome, porta, ip in pacotes:
            chave = (nome, porta)
            if chave not in lista or not lista[chave].startswith("26."):
                lista[chave] = ip
        n = 2 if o.conectado else 1
        valor = "IN PROGRESS" if not o.no_menu else "LOBBY (%d/2)" % n
        linhas = ["%s'S SESSION \u2014 %s" % (nome.upper(), valor) for nome, _ in sorted(lista)]
        return linhas or list(SEM_PARTIDA)

    def _menu_itens(self):
        it = list(MENU_DO_JOGO)
        if "menuitem" not in self.quebras:
            it[1:1] = ["COOP"] * (1 + (self.voltas if self.coop_dup else 0))
        return it

    def _npcs(self):
        host = self.modo == "host" and self.conectado
        conv = self.modo == "convidado" and self.conectado
        d = dist(self.pos, self.outro.pos) if self.conectado else 0.0
        sep = (host or conv) and "regiao" not in self.quebras and d > min(self.separa, self.outro.separa)
        n = {"host": host, "convidado": conv, "enviados": 0, "doHost": [], "bonecos": [],
             "pedestresAtivos": 0 if conv and not sep and "pedestres" not in self.quebras else 6, "pedestresLigados": not conv or sep,
             "separados": sep, "distAmigo": d, "lodForcados": 0, "roupasEnviadas": 0, "roupasAplicadas": 0, "roupasSemSet": 0,
             "esticadosHost": 0, "esticadosBoneco": 0}
        if host:
            n["doHost"] = [dict(k, pos=self.m.npc_pos(k)) for k in self.m.npcs]
            if not sep:
                n["enviados"] = len(self.m.npcs)   # igual ao mod: com a quebra "npc" a contagem fica, so o envio some
                n["lodForcados"] = 0 if "lod" in self.quebras else len(self.m.npcs)
                n["roupasEnviadas"] = 0 if "roupa" in self.quebras else len(self.m.npcs)
        if conv and not sep and "npc" not in self.outro.quebras:
            for k in self.m.npcs:
                if k["uid"] not in self.bonecos_roupa:   # boneco novo: veste a do host ou sorteia outra
                    self.bonecos_roupa[k["uid"]] = k["roupa"] if "roupa" not in self.outro.quebras else k["roupa"] + 7
            n["bonecos"] = [{"uid": k["uid"], "pos": [self.m.npc_pos(k)[0] + 0.3, k["pos"][1], k["pos"][2]], "comPose": True,
                             "roupa": self.bonecos_roupa[k["uid"]], "roupaAplicada": True} for k in self.m.npcs]
            n["roupasAplicadas"] = len(self.bonecos_roupa)
        n["bonecosVivos"] = len(n["bonecos"])
        return n

    def eval(self, expr):
        sec, campo = expr.split(".", 1)
        v = self.state([sec])[sec][campo]
        return len(v) if isinstance(v, list) else v


def autoteste():
    log("== Autoteste do avaliador (tem que dar FALHOU nos casos ruins)")
    nomes = [n for n, _ in TESTES]
    casos = [
        ("sem resultados", [], "FALHOU"),
        ("um teste falhou", [{"teste": n, "estado": "PASSOU"} for n in nomes[:-1]] + [{"teste": nomes[-1], "estado": "FALHOU"}], "FALHOU"),
        ("um teste faltando", [{"teste": n, "estado": "PASSOU"} for n in nomes[:-1]], "FALHOU"),
        ("erro conta como falha", [{"teste": n, "estado": "PASSOU"} for n in nomes[:-1]] + [{"teste": nomes[-1], "estado": "ERRO"}], "FALHOU"),
        ("pulado conta como falha", [{"teste": n, "estado": "PASSOU"} for n in nomes[:-1]] + [{"teste": nomes[-1], "estado": "PULADO"}], "FALHOU"),
        ("tudo passou", [{"teste": n, "estado": "PASSOU"} for n in nomes], "PASSOU"),
    ]
    ruim = 0
    for rot, res, esp in casos:
        got = avaliar(nomes, res)
        ok = got == esp
        ruim += not ok
        log("  %-26s %s (esperado %s)%s" % (rot, got, esp, "" if ok else "  <-- ERRADO"))
    if avaliar([], []) != "FALHOU":
        ruim += 1
        log("  lista vazia de esperados deveria FALHAR  <-- ERRADO")

    log("== Mundo falso, sem quebra: tudo tem que passar (com os gemeos mutantes)")
    R = RelogioFalso()
    M = MundoFalso(R)
    res = rodar_suite(M.A, M.B, R, mutantes=True)
    esperados = nomes + ["mutante_" + q for q, _ in MUTANTES] + [n for n, _ in FINAIS]
    if avaliar(esperados, res) != "PASSOU":
        ruim += 1
        log("  <-- a suite deveria passar no mundo falso sem quebra")

    log("== Mundo falso no menu principal (modo --menu): tudo tem que passar (com os gemeos mutantes)")
    R = RelogioFalso()
    M = MundoFalso(R)
    for g in (M.A, M.B):
        g.no_menu = True
    res = rodar_suite(M.A, M.B, R, mutantes=True, testes=TESTES_MENU, lista_mutantes=MUTANTES_MENU)
    esp_menu = [n for n, _ in TESTES_MENU] + ["mutante_" + q for q, _ in MUTANTES_MENU] + [n for n, _ in FINAIS]
    if avaliar(esp_menu, res) != "PASSOU":
        ruim += 1
        log("  <-- a suite do menu deveria passar no mundo falso")

    log("== Mundo falso: o COOP duplica ao voltar ao menu: o teste do item tem que FALHAR")
    R = RelogioFalso()
    M = MundoFalso(R)
    for g in (M.A, M.B):
        g.no_menu = True
    M.A.coop_dup = True
    res = rodar_suite(M.A, M.B, R, so={"menu_coop_item"}, testes=TESTES_MENU, lista_mutantes=MUTANTES_MENU)
    if any(r["teste"] == "menu_coop_item" and r["estado"] == "PASSOU" for r in res):
        ruim += 1
        log("  <-- passou com o COOP duplicado")

    log("== Mundo falso sem NPCs perto: o teste de NPCs tem que FALHAR (nao pode passar vazio)")
    R = RelogioFalso()
    M = MundoFalso(R, sem_npcs=True)
    res = rodar_suite(M.A, M.B, R, so={"npcs"})
    if any(r["teste"] == "npcs" and r["estado"] == "PASSOU" for r in res):
        ruim += 1
        log("  <-- passou sem NPCs (passe oco)")

    log("== Mundo falso com todas as portas abertas: o teste tem que fechar uma e passar")
    R = RelogioFalso()
    M = MundoFalso(R)
    for g in (M.A, M.B):
        g.portas = {k: True for k in g.portas}
    res = rodar_suite(M.A, M.B, R, so={"portas"})
    if not any(r["teste"] == "portas" and r["estado"] == "PASSOU" for r in res):
        ruim += 1
        log("  <-- nao fechou uma porta para testar: %s" % [r.get("motivo") for r in res if r["teste"] == "portas"])

    log("== Mundo falso com o registrador de crash quebrado nos dois: o teste do crash tem que FALHAR")
    R = RelogioFalso()
    M = MundoFalso(R)
    M.B.crash_quebrado = True   # sem passar pelas quebras (o teste inicio exige zero quebras)
    res = rodar_suite(M.A, M.B, R, so={"crash_relatorio"})
    if any(r["teste"] == "crash_relatorio" and r["estado"] == "PASSOU" for r in res):
        ruim += 1
        log("  <-- passou sem relatorio de crash")

    log("== Mundo falso: o convidado mostra uma janela de erro no meio da suite: tem que parar com ERRO")
    R = RelogioFalso()
    M = MundoFalso(R)
    M.B.caixa_erro = "sdhdship.exe parou de funcionar"
    res = rodar_suite(M.A, M.B, R, so={"fantoche_segue"})
    parou = any(r["teste"] == "jogos_rodando" and r["estado"] == "ERRO" for r in res)
    if not parou or any(r["teste"] == "fantoche_segue" for r in res) or avaliar(["no_mapa", "fantoche_segue"], res) != "FALHOU":
        ruim += 1
        log("  <-- a suite seguiu com uma copia em erro: %s" % [(r["teste"], r["estado"]) for r in res])

    log("RESULTADO DO AUTOTESTE: %s" % ("PASSOU" if ruim == 0 else "FALHOU (%d problemas)" % ruim))
    return ruim == 0


# =====================================================================================================
# Rodada com o jogo
# =====================================================================================================
def entrar_no_mapa(jogos, limite_s, manual):
    """Leva os dois jogos ate o mapa: manda Enter para a propria janela (pula intro e escolhe Continuar)."""
    fim = time.monotonic() + limite_s
    avisou = False
    while time.monotonic() < fim:
        faltam = []
        for g in jogos:
            if not g.vivo():
                raise RuntimeError("copia%d fechou sozinha (crash?)" % g.n)
            try:
                if g.eval("jogo.noMapa"):
                    continue
            except Exception:
                pass
            faltam.append(g)
        if not faltam:
            return True
        for g in faltam:
            if not manual:
                try:
                    g.exec("teste tecla enter")
                except Exception:
                    pass
        if manual and not avisou:
            log("  >> carregue o save nas duas janelas de teste (Continuar). Esperando...")
            avisou = True
        time.sleep(3.0)
    return False


def entrar_no_menu(jogos, limite_s):
    """Leva os dois jogos ate o menu principal: Enter so enquanto nao esta no menu (Enter no menu carregaria o Continuar)."""
    fim = time.monotonic() + limite_s
    while time.monotonic() < fim:
        faltam, apertar = [], []
        for g in jogos:
            if not g.vivo():
                raise RuntimeError("copia%d fechou sozinha (crash?)" % g.n)
            tela = False
            try:
                st = g.state(["menu", "jogo"])
                if st.get("menu", {}).get("noMenuPrincipal"):
                    continue
                if st.get("jogo", {}).get("noMapa"):
                    raise RuntimeError("copia%d passou do menu e entrou no mapa" % g.n)
                tela = bool(st.get("menu", {}).get("tela"))
            except RuntimeError:
                raise
            except Exception:
                pass
            faltam.append(g)
            if not tela:
                apertar.append(g)   # com a tela do menu aberta, Enter escolheria o Continuar
        if not faltam:
            return True
        for g in apertar:
            try:
                g.exec("teste tecla enter")
            except Exception:
                pass
        time.sleep(3.0)
    return False


def rodar(args):
    jogo = Path(args.jogo)
    ignorar = {int(x) for x in args.ignorar_pid.split(",") if x.strip()}
    abertos = [(pid, cam) for pid, cam in jogos_rodando() if pid not in ignorar]
    for pid in ignorar:
        log("Jogo pid %d fica aberto (--ignorar-pid, autorizado pelo dono): o lancador nao mexe nele." % pid)
    if abertos:
        for pid, cam in abertos:
            log("Jogo ja aberto: pid %d em %s" % (pid, cam))
        log("Feche o jogo antes de rodar os testes (o lancador nunca fecha um jogo que ele nao abriu).")
        log("RESULTADO: FALHOU (jogo ja aberto)")
        return 2
    rc, out = gameslot("acquire", "--owner", DONO, "--slots", "2", "--ttl", "1800", "--wait", "60")
    if rc != 0:
        log("gameslot: " + out)
        log("RESULTADO: FALHOU (sem vaga para abrir duas copias)")
        return 2
    ligados = preparar(jogo, quieto=True)
    inicio = dt.datetime.now()
    pasta_res = RESULTADOS / inicio.strftime("%Y%m%d_%H%M%S")
    pasta_res.mkdir(parents=True, exist_ok=True)
    jogos = [Jogo(1), Jogo(2)]
    resultados = []
    try:
        for g in jogos:
            g.abrir()
            g.conectar_ponte(espera_s=150)
            v = g.b.version()
            log("copia%d: ponte ok (%s, build %s)." % (g.n, v.get("game"), v.get("build")))
        so = set(args.so.split(",")) if args.so else None
        if args.menu:
            log("Indo ao menu principal nas duas copias...")
            if not entrar_no_menu(jogos, args.limite_mapa):
                log("  nao chegou ao menu principal em %d s" % args.limite_mapa)
            log("Suite do menu:")
            resultados = rodar_suite(jogos[0], jogos[1], Relogio(), so=so, mutantes=args.mutantes,
                                     testes=TESTES_MENU, lista_mutantes=MUTANTES_MENU)
        else:
            log("Entrando no mapa nas duas copias...")
            if not entrar_no_mapa(jogos, args.limite_mapa, args.manual):
                log("  nao chegou ao mapa em %d s" % args.limite_mapa)
            log("Suite:")
            resultados = rodar_suite(jogos[0], jogos[1], Relogio(), so=so, mutantes=args.mutantes)
        for g in jogos:
            try:
                g.b.screenshot()
            except Exception:
                pass
    except Exception as e:
        resultados.append({"teste": "lancador", "estado": "ERRO", "motivo": "%s: %s" % (type(e).__name__, e), "s": 0})
        log("ERRO no lancador: %s: %s" % (type(e).__name__, e))
    finally:
        for g in jogos:
            g.fechar()
        gameslot("release", "--owner", DONO)
        time.sleep(1.0)
        for g in jogos:
            for arq in g.pasta.glob("sdcoop*"):
                if arq.suffix in (".log", ".csv", ".bmp", ".txt", ".dmp"):
                    shutil.copy2(arq, pasta_res / ("copia%d_%s" % (g.n, arq.name)))
    mudou = conferir_integridade(ligados)
    if mudou:
        resultados.append({"teste": "integridade", "estado": "FALHOU", "motivo": "arquivos da instalacao mudaram: " + ", ".join(mudou[:5]), "s": 0})
        log("ALERTA: a instalacao de jogar mudou durante o teste: %s" % ", ".join(mudou[:5]))
    so = set(args.so.split(",")) if args.so else None
    lista_t, lista_m = (TESTES_MENU, MUTANTES_MENU) if args.menu else (TESTES, MUTANTES)
    esperados = [n for n, _ in lista_t if not so or n in so or any(_precisa(s, n) for s in so)]
    if args.mutantes:
        so_m = [q for q in os.environ.get("SDCOOP_MUTANTES", "").split(",") if q]
        esperados += ["mutante_" + q for q, t in lista_m if t in esperados and (not so_m or q in so_m)]
    esperados += [n for n, _ in FINAIS if not so or n in so]
    if any(r["teste"] in ("lancador", "integridade") for r in resultados):
        esperados.append("lancador_ok")
    final = avaliar(esperados, resultados)
    (pasta_res / "resultado.json").write_text(json.dumps({"inicio": inicio.isoformat(), "resultado": final,
                                                          "testes": resultados}, ensure_ascii=False, indent=1), encoding="utf-8")
    log("Logs e prints: %s" % pasta_res)
    log("RESULTADO: %s" % final)
    return 0 if final == "PASSOU" else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("autoteste")
    p = sub.add_parser("preparar")
    p.add_argument("--jogo", default=str(JOGO_PADRAO))
    r = sub.add_parser("rodar")
    r.add_argument("--jogo", default=str(JOGO_PADRAO))
    r.add_argument("--mutantes", action="store_true", help="liga cada quebra e confere que o teste dela falha")
    r.add_argument("--so", default="", help="so estes testes (e os que eles precisam), separados por virgula")
    r.add_argument("--menu", action="store_true", help="para no menu principal e roda so os testes do menu")
    r.add_argument("--ignorar-pid", default="", help="pids de jogos ja abertos que o dono deixou ficar (o lancador nao mexe neles)")
    r.add_argument("--manual", action="store_true", help="nao manda Enter; espera alguem carregar o save")
    r.add_argument("--limite-mapa", type=int, default=240, help="segundos para chegar ao mapa")
    r.add_argument("--rede", default="", help="liga a rede ruim do mod no convidado durante a suite: lan, good_wifi, bad_wifi, mobile_tether, transatlantic, hell")
    a = ap.parse_args()
    if a.cmd == "autoteste":
        sys.exit(0 if autoteste() else 1)
    if a.cmd == "preparar":
        preparar(Path(a.jogo))
        return
    global REDE
    REDE = a.rede
    if REDE:
        log("Rede ruim no convidado: %s" % REDE)
    sys.exit(rodar(a))


if __name__ == "__main__":
    main()
