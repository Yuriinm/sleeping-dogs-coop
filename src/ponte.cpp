// Ponte de controle dos testes. Ver ponte.h e testes/LEIA.md.
// O servidor (coopbridge) recebe os pedidos numa thread propria e roda tudo o que mexe no mod dentro
// do Pump(), chamado no hook do Present, que e onde o console ja roda os comandos.
#include "common.h"
#include <coopbridge/server.h>
#include "ponte.h"
#include "game.h"
#include "net.h"
#include "teste.h"
#include "overlay.h"
#include "caos.h"
#include "veiculo.h"
#include "menu.h"
#include "placar.h"
#include "pausamenu.h"
#include "saves.h"
#include "painel.h"

#include <cmath>
#include <cstdlib>

using coopbridge::json::Value;

namespace {

coopbridge::Server* s_server = nullptr;

Value Vec(const float* p) { Value a = Value::array(); a.push(p[0]); a.push(p[1]); a.push(p[2]); return a; }

char* Hex(uint32_t v, char (&buf)[16]) { sprintf_s(buf, "%08X", v); return buf; }

Value SecaoMod()
{
    Value v = Value::object();
    v.set("versao", SDCOOP_VERSION).set("fase", SDCOOP_PHASE).set("copia", g_copia);
    v.set("buildConhecido", game::IsKnownBuild()).set("build", game::BuildHash());
    v.set("quebras", static_cast<double>(teste::Quebras()));
    return v;
}

Value SecaoJogo()
{
    Value v = Value::object();
    Vec3 p{};
    bool tem = game::LocalPlayerPos(p);
    v.set("noMapa", tem);
    if (tem) { float a[3] = { p.x, p.y, p.z }; v.set("pos", Vec(a)); }
    int32_t din = 0;
    if (game::LerDinheiro(din)) v.set("dinheiro", static_cast<double>(din));
    else v.set("dinheiro", Value());
    return v;
}

Value SecaoRede()
{
    Value v = Value::object();
    const net::Mode m = net::GetMode();
    v.set("modo", m == net::Mode::Host ? "host" : m == net::Mode::Client ? "convidado" : "desligado");
    const net::RemoteInfo& r = net::Remote();
    v.set("conectado", r.connected).set("status", net::StatusText());
    if (r.connected) {
        v.set("amigo", r.name).set("pingMs", r.pingMs);
        v.set("amigoNoMapa", r.hasPos);
        if (r.hasPos) { float a[3] = { r.pos.x, r.pos.y, r.pos.z }; v.set("amigoPos", Vec(a)); }
        v.set("msSemPacote", static_cast<double>(GetTickCount() - r.lastRecv));
    }
    return v;
}

Value SecaoFantoche()
{
    const teste::Fantoche f = teste::LerFantoche();
    Value v = Value::object();
    v.set("existe", f.existe).set("vivo", f.vivo).set("status", f.status);
    if (f.temPos) v.set("pos", Vec(f.pos));
    v.set("posesRede", static_cast<double>(f.posesRede)).set("estadosRx", static_cast<double>(f.estadosRx))
     .set("avaliacoes", static_cast<double>(f.avaliacoes)).set("capturas", static_cast<double>(f.capturas))
     .set("alturaLocal", f.alturaLocal).set("alturaRede", f.alturaRede).set("alturaAntes", f.alturaAntes).set("alturaFant", f.alturaFant);
    return v;
}

Value SecaoNpcs()
{
    const teste::Npcs n = teste::LerNpcs();
    Value v = Value::object();
    char hx[16];
    v.set("idadeMs", n.quandoMs ? static_cast<double>(GetTickCount() - n.quandoMs) : -1.0);
    v.set("host", n.host).set("convidado", n.convidado);
    v.set("pedestresAtivos", n.pedestresAtivos).set("pedestresLigados", n.pedestresLigados).set("enviados", n.enviados);
    v.set("separados", n.separados).set("distAmigo", static_cast<double>(n.distAmigo)).set("lodForcados", static_cast<double>(n.lodForcados));
    v.set("roupasEnviadas", static_cast<double>(n.roupasEnviadas)).set("roupasAplicadas", static_cast<double>(n.roupasAplicadas));
    v.set("roupasSemSet", static_cast<double>(n.roupasSemSet));
    v.set("esticadosHost", static_cast<double>(n.esticadosHost)).set("esticadosBoneco", static_cast<double>(n.esticadosBoneco));
    Value h = Value::array();
    for (const auto& k : n.doHost) h.push(Value::object().set("uid", Hex(k.uid, hx)).set("pos", Vec(k.p)).set("envia", k.envia).set("roupa", static_cast<double>(k.roupa)));
    v.set("doHost", h);
    Value b = Value::array();
    int vivos = 0;
    static const char* nomes[] = { "livre", "carregando", "vivo", "falhou" };
    for (const auto& k : n.bonecos) {
        Value o = Value::object();
        o.set("slot", k.slot).set("uid", Hex(k.uid, hx)).set("estado", nomes[k.estado & 3]);
        o.set("recebido", Vec(k.rx)).set("idadeMs", static_cast<double>(k.idadeMs)).set("comPose", k.comPose);
        o.set("roupa", static_cast<double>(k.roupa)).set("roupaAplicada", k.roupaAplicada);
        if (k.temBoneco) { o.set("pos", Vec(k.p)); ++vivos; }
        b.push(o);
    }
    v.set("bonecos", b).set("bonecosVivos", vivos);
    return v;
}

Value SecaoPortas()
{
    const teste::Portas p = teste::LerPortas();
    Value v = Value::object();
    char hx[16];
    v.set("idadeMs", p.quandoMs ? static_cast<double>(GetTickCount() - p.quandoMs) : -1.0);
    v.set("enviadas", static_cast<double>(p.enviadas)).set("recebidas", static_cast<double>(p.recebidas));
    v.set("aplicadas", static_cast<double>(p.aplicadas)).set("naoCarregadas", static_cast<double>(p.naoCarregadas));
    Value a = Value::array();
    for (const auto& k : p.perto) {
        a.push(Value::object().set("nome", Hex(k.nome, hx)).set("pos", Vec(k.p)).set("dist", k.d).set("aberta", k.aberta)
                              .set("fechaSozinha", k.fechaSozinha).set("esq", k.esq).set("dir", k.dir));
    }
    v.set("perto", a);
    return v;
}

Value SecaoCombate()
{
    const teste::Combate c = teste::LerCombate();
    Value v = Value::object();
    char hx[16];
    v.set("golpesEnviados", static_cast<double>(c.golpesEnviados)).set("golpesRecebidos", static_cast<double>(c.golpesRecebidos))
     .set("golpesAplicados", static_cast<double>(c.golpesAplicados)).set("danosEnviados", static_cast<double>(c.danosEnviados))
     .set("danosRecebidos", static_cast<double>(c.danosRecebidos)).set("danosAplicados", static_cast<double>(c.danosAplicados))
     .set("semAlvo", static_cast<double>(c.semAlvo)).set("danosIgnorados", static_cast<double>(c.danosIgnorados));
    if (c.temVida) v.set("vida", c.vida);
    v.set("alvoUid", Hex(c.alvoUid, hx)).set("alvoVidaAntes", c.alvoVidaAntes).set("alvoVida", c.alvoVida)
     .set("vidaAntesDano", c.vidaAntesDano);
    v.set("estimulos", static_cast<double>(c.estimulos)).set("faccaoFantoche", c.faccaoFantoche).set("faccaoJogador", c.faccaoJogador);
    if (c.temAlvoPos) v.set("alvoPos", Vec(c.alvoPos));
    v.set("iaAtacante", c.iaAtacante).set("iaProdutor", c.iaProdutor).set("iaAmeaca", c.iaAmeaca);
    return v;
}

Value SecaoMundo()
{
    const teste::Mundo m = teste::LerMundo();
    Value v = Value::object();
    v.set("tem", m.tem);
    if (m.tem) v.set("segundos", m.segundos).set("velocidade", m.velocidade).set("clima", m.clima).set("climaAlvo", m.climaAlvo);
    v.set("enviados", static_cast<double>(m.enviados)).set("recebidos", static_cast<double>(m.recebidos))
     .set("corrHora", static_cast<double>(m.corrHora)).set("corrClima", static_cast<double>(m.corrClima));
    return v;
}

Value SecaoMarcador()
{
    const teste::Marcador m = teste::LerMarcador();
    Value v = Value::object();
    v.set("camera", m.camera).set("temAmigo", m.temAmigo).set("dist", m.dist);
    v.set("amigo", Vec(m.amigo)).set("eu", Vec(m.eu));
    return v;
}

Value SecaoCaos()
{
    const caos::Contadores c = caos::Ler();
    Value v = Value::object();
    v.set("ativo", caos::Ativo()).set("perfil", caos::Perfil()).set("emQueda", caos::EmQueda());
    v.set("envVistos", static_cast<double>(c.envVistos)).set("envPerdidos", static_cast<double>(c.envPerdidos))
     .set("recVistos", static_cast<double>(c.recVistos)).set("recPerdidos", static_cast<double>(c.recPerdidos))
     .set("naFila", static_cast<double>(c.naFila));
    return v;
}

Value Lista(const std::vector<std::string>& l) { Value a = Value::array(); for (const auto& x : l) a.push(x); return a; }

Value SecaoMenu()
{
    const menu::Foto f = menu::LerParaTeste();
    Value v = Value::object();
    v.set("tela", f.tela).set("noMenuPrincipal", f.noMenuPrincipal).set("estado", static_cast<double>(f.estado))
     .set("itens", Lista(f.itens)).set("textos", Lista(f.textos)).set("selecionado", static_cast<double>(f.selecionado))
     .set("telaCoop", f.telaCoop).set("editandoNome", f.editandoNome).set("nome", f.nome).set("console", overlay::ConsoleAberto()).set("subitens", Lista(f.subitens)).set("titulo", f.titulo)
     .set("anunciando", f.anunciando).set("telaLista", f.telaLista).set("partidas", Lista(f.partidas))
     .set("lobby", Value::object().set("aberto", f.lobby).set("sessao", f.lobbySessao).set("jogadores", f.lobbyJogadores)
                                  .set("historia", f.lobbyHistoria).set("vagas", Lista(f.lobbyVagas)))
     .set("aviso", f.aviso).set("progresso", static_cast<double>(f.progresso)).set("barraVisivel", f.barraVisivel).set("podeComecar", f.podeComecar)
     .set("saveFalhas", f.saveFalhas).set("saveSlot", f.saveSlot).set("saveContinuar", f.saveContinuar)
     .set("modo", static_cast<double>(f.modo)).set("ultimaOp", f.ultimaOp)
     .set("pronto", f.pronto).set("prontoRemoto", f.prontoRemoto).set("escolha", static_cast<double>(f.escolha)).set("historiaEscolhida", f.historiaEscolhida)
     .set("quadrosNoJogo", static_cast<double>(f.quadrosNoJogo))
     .set("telaReal", Value::object().set("aberta", f.telaRealAberta).set("escondidos", f.telaRealEscondidos)
                                     .set("movidos", f.telaRealMovidos).set("entrada", static_cast<double>(f.telaRealEntrada)))
     .set("slotCarregado", static_cast<double>(f.slotCarregado));
    Value sv = Value::array();
    for (const auto& s : saves::Listar()) {
        const double seg = s.data ? static_cast<double>(s.data / 10000000ull) - 11644473600.0 : 0.0;   // FILETIME -> unix
        sv.push(Value::object().set("slot", static_cast<double>(s.slot)).set("historia", s.chaveHistoria).set("data", seg));
    }
    sv.push(Value::object().set("slot", 0.0).set("historia", std::string("NEW CAMPAIGN")).set("data", 0.0));
    v.set("saves", sv);
    // tela CO-OP MODE com abas (Task 5)
    const painel::Foto p = painel::Ler();
    Value js = Value::array();
    for (const auto& j : p.jogadoresLista)
        js.push(Value::object().set("nome", j.nome).set("host", j.host).set("pronto", j.pronto).set("ping", static_cast<double>(j.ping)));
    auto ret = [](const float* r) { Value a = Value::array(); for (int i = 0; i < 4; ++i) a.push(static_cast<double>(r[i])); return a; };
    Value rets = Value::object();
    if (p.aberto) rets.set("painel", ret(p.retPainel)).set("botoes", Value::array().push(ret(p.retBotoes[0])).push(ret(p.retBotoes[1])));
    v.set("aba", p.aba).set("jogadores", js).set("coroa", static_cast<double>(p.coroa)).set("botao", p.botao)
     .set("saveTexto", p.saveTexto).set("personagem", p.personagem).set("ret", rets)
     .set("alfaPainel", static_cast<double>(p.alfa)).set("fundoPainel", static_cast<double>(p.fundoPainel));
    return v;
}

Value SecaoVeiculos()
{
    const veiculo::Foto f = veiculo::LerParaTeste();
    Value v = Value::object();
    char hx[16];
    v.set("noVeiculo", f.noVeiculo).set("papel", static_cast<double>(f.papel)).set("id", Hex(f.idLocal, hx));
    v.set("caronaDisp", f.caronaDisp);
    v.set("motosFeitas", static_cast<double>(f.motosFeitas)).set("motosBoas", static_cast<double>(f.motosBoas)).set("motosCriando", f.motosCriando);
    v.set("arq", Hex(f.arqLocal, hx)).set("pos", Vec(f.posLocal)).set("vel", Vec(f.velLocal));
    v.set("caido", f.caido).set("vida", static_cast<double>(f.vidaLocal));
    v.set("ragPeso", static_cast<double>(f.ragPeso)).set("ragEstado", static_cast<double>(f.ragEstado)).set("ragTem", f.ragTem);
    v.set("enviados", static_cast<double>(f.enviados)).set("recebidos", static_cast<double>(f.recebidos))
     .set("criados", static_cast<double>(f.criados)).set("teleportes", static_cast<double>(f.teleportes))
     .set("trocasDono", static_cast<double>(f.trocasDono)).set("atropelamentos", static_cast<double>(f.atropelamentos));
    Value a = Value::array();
    for (const auto& i : f.lista) {
        a.push(Value::object().set("id", Hex(i.id, hx)).set("arq", Hex(i.arq, hx)).set("epoca", static_cast<double>(i.epoca))
            .set("dono", i.souDono).set("replica", i.replica).set("amigoMotorista", i.amigoMotorista).set("amigoPassageiro", i.amigoPassageiro)
            .set("fantocheDentro", i.fantocheDentro).set("euDentro", i.euDentro).set("pos", Vec(i.pos)).set("vel", Vec(i.vel))
            .set("erro", i.erro).set("erroAng", i.erroAng).set("alvo", Vec(i.alvo))
            .set("lado", Vec(i.lado)).set("frente", Vec(i.frente)).set("tipo", i.tipo));
    }
    v.set("lista", a);
    return v;
}

Value SecaoPlacar()
{
    Value v = Value::object();
    Value a = Value::array();
    for (const auto& l : placar::Linhas()) {
        Value x = Value::object();
        x.set("pos", static_cast<double>(l.pos)).set("nome", l.nome).set("local", l.local)
         .set("ping", static_cast<double>(l.ping)).set("status", placar::TextoStatus(l.status));
        if (l.temDinheiro) x.set("dinheiro", static_cast<double>(l.dinheiro)); else x.set("dinheiro", Value());
        a.push(x);
    }
    v.set("linhas", a);
    const placar::Foto f = placar::Ler();
    v.set("aberto", f.aberto).set("quadros", static_cast<double>(f.quadros)).set("texturas", static_cast<double>(f.texturas))
     .set("titulo", f.titulo).set("linhasNaTela", Lista(f.linhasNaTela)).set("teclasPassadas", static_cast<double>(f.teclasPassadas));
    Value r = Value::array();
    for (float x : f.retangulo) r.push(static_cast<double>(x));
    v.set("retangulo", r);
    Value tl = Value::array();
    for (float x : f.tamanhosLetra) tl.push(static_cast<double>(x));
    v.set("tamanhosLetra", tl).set("fotos", static_cast<double>(f.fotos)).set("mParaMapa", static_cast<double>(f.mParaMapa))
     .set("animInicio", static_cast<double>(f.animInicio)).set("anim", static_cast<double>(f.anim));
    Value dh = Value::object(), dr = Value::array();
    for (float x : f.dinRet) dr.push(static_cast<double>(x));
    dh.set("visivel", f.dinVisivel).set("texto", f.dinTexto).set("ret", dr);
    v.set("dinheiroHud", dh);
    return v;
}

Value SecaoPausaMenu()
{
    const pausamenu::Foto f = pausamenu::Ler();
    Value v = Value::object(), l = Value::array(), t = Value::array();
    l.push(f.lista[0]); l.push(f.lista[1]);
    t.push(f.titulo[0]); t.push(f.titulo[1]);
    Value cc = Value::array();
    cc.push(f.cchar[0]); cc.push(f.cchar[1]);
    v.set("aberto", f.aberto).set("aplicado", f.aplicado).set("quadros", static_cast<double>(f.quadros))
     .set("lista", l).set("titulo", t).set("infoY", f.infoY).set("passesEfeito", static_cast<double>(f.passesEfeito))
     .set("filtroLigado", f.filtroLigado).set("efeitosBloqueados", static_cast<double>(f.efeitosBloqueados)).set("cchar", cc);
    Value ar = Value::array();
    for (float x : f.arteRet) ar.push(static_cast<double>(x));
    v.set("arte", Value::object().set("texturas", static_cast<double>(f.arteTexturas)).set("quadro", static_cast<double>(f.arteQuadro))
                                 .set("visivel", f.arteVisivel).set("ret", ar).set("opacidade", static_cast<double>(f.arteOpacidade)));
    v.set("escuro", Value::object().set("visivel", f.escuroVisivel).set("alfaBorda", static_cast<double>(f.escuroBorda))
                                   .set("ate", static_cast<double>(f.escuroAte)));
    Value ps = Value::array();
    for (int i = 0; i < f.portaN; ++i)
        ps.push(Value::object().set("y", static_cast<double>(f.portaY[i])).set("centro", static_cast<double>(f.portaCentro[i]))
                               .set("f", static_cast<double>(f.portaF[i])).set("rot", static_cast<double>(f.portaRot[i])));
    v.set("porta", Value::object().set("visivel", f.portaVisivel).set("abertura", static_cast<double>(f.portaAbertura))
                                  .set("perspectiva", static_cast<double>(f.portaPerspectiva))
                                  .set("selecionado", static_cast<double>(f.portaSel))
                                  .set("maiorPasso", static_cast<double>(f.portaMaiorPasso)).set("slots", ps));
    return v;
}

typedef Value (*Secao)();
struct NomeSecao { const char* nome; Secao fn; };
const NomeSecao kSecoes[] = {
    { "mod", SecaoMod }, { "jogo", SecaoJogo }, { "rede", SecaoRede }, { "fantoche", SecaoFantoche },
    { "npcs", SecaoNpcs }, { "portas", SecaoPortas }, { "combate", SecaoCombate }, { "mundo", SecaoMundo }, { "marcador", SecaoMarcador }, { "caos", SecaoCaos }, { "veiculos", SecaoVeiculos }, { "menu", SecaoMenu }, { "placar", SecaoPlacar }, { "pausaMenu", SecaoPausaMenu },
};

Value Estado(const std::vector<std::string>& secoes)
{
    Value v = Value::object();
    for (const auto& s : kSecoes) {
        bool quer = secoes.empty();
        for (const auto& q : secoes) if (q == s.nome) quer = true;
        if (quer) v.set(s.nome, s.fn());
    }
    return v;
}

class Adaptador : public coopbridge::Adapter {
public:
    coopbridge::Capabilities capabilities() const override
    {
        coopbridge::Capabilities c;
        c.exec = c.eval = c.state = c.screenshot = true;
        return c;
    }

    coopbridge::ExecResult Exec(const std::string& linha, const std::string&) override
    {
        const uint64_t antes = LogSeq();
        overlay::Executar(linha.c_str());
        std::string saida = LogDesde(antes);
        // A primeira linha e o eco "> comando".
        if (saida.rfind("> ", 0) == 0) { size_t nl = saida.find('\n'); saida = nl == std::string::npos ? "" : saida.substr(nl + 1); }
        coopbridge::ExecResult r;
        r.ok = saida.find("Comando desconhecido") == std::string::npos && saida.rfind("Uso:", 0) != 0;
        r.output = saida;
        return r;
    }

    // "secao.campo" (ex.: jogo.noMapa, rede.conectado, npcs.bonecosVivos).
    Value Eval(const std::string& expr, const std::string&) override
    {
        size_t ponto = expr.find('.');
        std::string sec = expr.substr(0, ponto);
        Value v = Estado({ sec });
        const Value* cur = v.find(sec);
        if (!cur) throw coopbridge::Error(-32010, "secao desconhecida: " + sec);
        while (ponto != std::string::npos) {
            size_t prox = expr.find('.', ponto + 1);
            std::string campo = expr.substr(ponto + 1, prox == std::string::npos ? std::string::npos : prox - ponto - 1);
            cur = cur->find(campo);
            if (!cur) throw coopbridge::Error(-32011, "campo desconhecido: " + expr);
            ponto = prox;
        }
        if (cur->isArray()) return Value(static_cast<double>(cur->items().size()));
        return *cur;
    }

    Value State(const std::vector<std::string>& secoes) override { return Estado(secoes); }

    std::string Screenshot(const std::string&) override
    {
        overlay::PedirPrint();   // feito ainda neste quadro, depois do Pump
        char dir[MAX_PATH];
        WideCharToMultiByte(CP_UTF8, 0, g_modDir.c_str(), -1, dir, MAX_PATH, nullptr, nullptr);
        return std::string(dir) + "\\sdcoop_print_" + std::to_string(g_copia) + ".bmp";
    }
};

Adaptador s_adaptador;

void AoLogar(const char* linha)
{
    if (s_server) s_server->PushEvent("log", Value::object().set("texto", linha));
}

} // namespace

namespace ponte {

void Iniciar()
{
    if (!g_cfg.ponte) return;
    coopbridge::Options o;
    o.game = "sleeping-dogs-de";
    o.build = std::string(SDCOOP_VERSION) + "+" + std::string(game::BuildHash()).substr(0, 12);
    o.tcpPort = g_cfg.pontePorta > 0 ? g_cfg.pontePorta : 27990 + g_copia;
    char dir[MAX_PATH];
    WideCharToMultiByte(CP_UTF8, 0, g_modDir.c_str(), -1, dir, MAX_PATH, nullptr, nullptr);
    o.endpointFile = std::string(dir) + "\\sdcoop_ponte.json";
    s_server = new coopbridge::Server();
    if (!s_server->Start(o, s_adaptador)) {
        Log("[ponte] nao abriu: %s", s_server->lastError().c_str());
        delete s_server;
        s_server = nullptr;
        return;
    }
    s_server->SetReady(true);
    teste::SetAtivo(true);
    LogSetHook(AoLogar);
    Log("[ponte] testes automaticos: ponte ligada em tcp://127.0.0.1:%d (so este PC).", s_server->tcpPort());
}

void Pump()
{
    if (s_server) s_server->Pump();
}

void Parar()
{
    if (!s_server) return;
    LogSetHook(nullptr);
    s_server->Stop();
}

} // namespace ponte
