// Sala coop: START GAME e o save do host para quem nao tem. Ver sala.h.
// Travas: nunca chamar o painel com s_mx preso (o painel chama a sala com a trava dele presa).
#include "common.h"
#include "sala.h"
#include "proto.h"
#include "net.h"
#include "menu.h"
#include "painel.h"
#include "saves.h"
#include "teste.h"
#include <mutex>
#include <string>

namespace sala {

namespace {
std::mutex s_mx;
std::vector<std::vector<uint8_t>> s_saida;

// convidado
enum Conv { C_NADA, C_PEDIU, C_BAIXANDO, C_PRONTO };
Conv s_conv = C_NADA;
std::vector<uint8_t> s_rx;
uint32_t s_rxTam = 0;
int s_falhas = 0, s_tentativas = 0, s_slot = 0;
bool s_naSala = false;          // conectado (com HELLO) na sala do host, no menu
uint32_t s_quedasVistas = 0;    // net::QuedasRemotas() quando entrou na sala: mudou = o host saiu (nao foi a gente)
std::string s_sair;             // aviso para sair da sala no proximo Tick (nao da para desconectar dentro do net::Tick)
bool s_andamento = false;       // o host disse que ja esta no mapa (SALA_ANDAMENTO)
bool s_carregou = false;        // ja mandou carregar o jogo nesta conexao (START GAME ou partida em andamento)

// READY e save escolhido
bool s_pronto = false;          // convidado: READY deste jogo
bool s_prontoRemoto = false;    // host: o convidado esta READY
int  s_escolha = -1;            // host: save escolhido (1..5; 0 = NEW CAMPAIGN; -1 = ainda nao escolheu = o mais recente)
int  s_escolhaHost = -1;        // convidado: a escolha que o host mandou
std::string s_historiaHost;     // convidado: titulo da escolha do host
bool s_escolhaMandada = false;  // host: SALA_ESCOLHA ja foi para o convidado desta conexao

// host
bool s_andamentoMandado = false;   // SALA_ANDAMENTO ja foi para o convidado desta conexao
bool s_enviando = false, s_amigoBaixando = false, s_fimMandado = false, s_corromper = false, s_txCorromper = false;
std::vector<uint8_t> s_tx;
uint32_t s_txFeito = 0;
int s_kbps = 32;
ULONGLONG s_ultTick = 0;
double s_credito = 0;

constexpr uint32_t kPedaco = 1024;
constexpr int kTentativas = 3;

// com s_mx preso
void Mandar(uint8_t sub, uint32_t v, const uint8_t* dados = nullptr, uint32_t n = 0)
{
    proto::PktSave h{ proto::PKT_SAVE, sub, static_cast<uint16_t>(n), v };
    std::vector<uint8_t> b(sizeof(h) + n);
    memcpy(b.data(), &h, sizeof(h));
    if (n) memcpy(b.data() + sizeof(h), dados, n);
    s_saida.push_back(std::move(b));
}

int EscolhaAtual()
{
    if (s_escolha >= 0) return s_escolha;
    const auto l = saves::Listar();
    return l.empty() ? 0 : l.front().slot;
}

std::string HistoriaDe(int slot)
{
    if (slot == 0) return "NEW CAMPAIGN";
    for (const auto& s : saves::Listar()) if (s.slot == slot) return s.chaveHistoria;
    return "";
}

std::wstring ArquivoDe(int slot)
{
    for (const auto& s : saves::Listar()) if (s.slot == slot) return s.caminho;
    return saves::MaisRecente();
}

// com s_mx preso
void MandarEscolha()
{
    const int slot = EscolhaAtual();
    if (teste::Quebrado(teste::Q_ESCOLHA)) { Log("[sala] (quebra escolha) SALA_ESCOLHA nao mandado."); return; }
    proto::PktSalaEscolha p{};
    p.type = proto::PKT_SALA;
    p.sub = proto::SALA_ESCOLHA;
    p.slot = static_cast<uint8_t>(slot);
    strncpy_s(p.historia, HistoriaDe(slot).c_str(), _TRUNCATE);
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&p);
    s_saida.emplace_back(b, b + sizeof(p));
}

struct Depois { std::string aviso; bool lista = false, carregar = false; };   // o que fazer no painel/menu depois de soltar s_mx
void Aplicar(const Depois& d)
{
    if (!d.aviso.empty()) painel::Avisar(d.aviso.c_str(), d.lista);
    if (d.carregar) { painel::Fechar(); menu::CarregarJogo(); }
}

// Convidado, com s_mx preso: o FIM chegou. Confere, grava num slot vazio e avisa o host.
Depois Terminar(uint32_t crcHost)
{
    Depois d;
    const bool completo = s_rx.size() == s_rxTam && s_rxTam > 0;
    bool ok = completo && saves::Crc(s_rx.data(), s_rx.size()) == crcHost && saves::Valido(s_rx);
    if (completo && !ok && teste::Quebrado(teste::Q_SAVE_CRC)) { Log("[sala] (quebra savecrc) save com CRC errado aceito."); ok = true; }
    if (!ok) {
        ++s_falhas;
        ++s_tentativas;
        Log("[sala] save do host chegou errado (%u de %u bytes, CRC ou formato).", static_cast<unsigned>(s_rx.size()), s_rxTam);
        s_rx.clear();
        if (s_tentativas < kTentativas) {
            Log("[sala] pedindo o save de novo (%d/%d).", s_tentativas, kTentativas);
            Mandar(proto::SAVE_FALHOU, 0);
            Mandar(proto::SAVE_PEDIR, 0);
            s_conv = C_PEDIU;
            d.aviso = "SAVE DOWNLOAD FAILED - RETRYING";
        } else {
            Log("[sala] save do host chegou errado %d vezes: desistindo.", s_tentativas);
            Mandar(proto::SAVE_FALHOU, 1);
            s_conv = C_PRONTO;
            s_sair = "COULD NOT DOWNLOAD THE HOST'S SAVE";
        }
        return d;
    }
    const int slot = teste::Quebrado(teste::Q_SAVE_PORCIMA) ? 1 : saves::SlotVazio();
    if (slot == 0) {
        Mandar(proto::SAVE_FALHOU, 1);
        s_conv = C_PRONTO;
        s_sair = "NO ROOM FOR YOUR FRIEND'S SAVE";
    } else if (!saves::Gravar(slot, s_rx)) {
        Mandar(proto::SAVE_FALHOU, 1);
        s_conv = C_PRONTO;
        s_sair = "COULD NOT WRITE YOUR FRIEND'S SAVE";
    } else {
        s_slot = slot;
        saves::Recarregar();
        Mandar(proto::SAVE_OK, 0);
        s_conv = C_PRONTO;
        Log("[sala] save do host baixado (%u bytes) e gravado no slot %d.", s_rxTam, slot);
    }
    s_rx.clear();
    return d;
}

float ProgressoTravado()
{
    const net::Mode m = net::GetMode();
    if (m == net::Mode::Client) {
        if (s_conv == C_PEDIU) return 0.0f;
        if (s_conv == C_BAIXANDO) return s_rxTam ? static_cast<float>(s_rx.size()) / s_rxTam : 0.0f;
    } else if (m == net::Mode::Host && s_amigoBaixando) {
        return s_tx.empty() ? 0.0f : static_cast<float>(s_txFeito) / s_tx.size();
    }
    return -1.0f;
}
} // namespace

void Comecar()
{
    if (net::GetMode() != net::Mode::Host) { Log("[sala] START GAME sem ser host: ignorado."); return; }
    if (Baixando()) {
        if (!teste::Quebrado(teste::Q_SAVE_CINZA)) { Log("[sala] START GAME cinza: o amigo ainda esta baixando o save."); return; }
        Log("[sala] (quebra savecinza) START GAME com o amigo baixando o save.");
    }
    if (!TodosProntos()) { Log("[sala] START GAME cinza: o convidado ainda nao esta READY."); return; }
    if (net::Remote().connected) {
        if (teste::Quebrado(teste::Q_COMECAR)) Log("[sala] (quebra comecar) SALA_COMECAR nao mandado.");
        else {
            proto::PktSala p{ proto::PKT_SALA, proto::SALA_COMECAR };
            const uint8_t* b = reinterpret_cast<const uint8_t*>(&p);
            std::lock_guard<std::mutex> g(s_mx);
            s_saida.emplace_back(b, b + sizeof(p));
        }
    }
    Log("[sala] START GAME (host%s).", net::Remote().connected ? ", com convidado" : ", sozinho");
    painel::Fechar();
    if (teste::Quebrado(teste::Q_SLOT_SAVE)) menu::CarregarJogo();
    else { const int e = sala::Escolhido(); menu::CarregarSlot(e < 0 ? -1 : e); }   // o save escolhido na linha SAVE (0 = NEW CAMPAIGN; com s_mx)
}

void Receber(const uint8_t* data, size_t len)
{
    if (len >= sizeof(proto::PktSala) && data[0] == proto::PKT_SALA) {
        if (net::GetMode() == net::Mode::Host) {
            if (data[1] == proto::SALA_PRONTO && len >= sizeof(proto::PktSalaPronto)) {
                proto::PktSalaPronto p;
                memcpy(&p, data, sizeof(p));
                std::lock_guard<std::mutex> g(s_mx);
                s_prontoRemoto = p.pronto != 0;
                Log("[sala] o convidado esta %s.", s_prontoRemoto ? "READY" : "NOT READY");
            }
            return;
        }
        if (net::GetMode() != net::Mode::Client) return;
        if (data[1] == proto::SALA_ESCOLHA && len >= sizeof(proto::PktSalaEscolha)) {
            proto::PktSalaEscolha p;
            memcpy(&p, data, sizeof(p));
            std::lock_guard<std::mutex> g(s_mx);
            s_escolhaHost = p.slot;
            s_historiaHost.assign(p.historia, strnlen(p.historia, sizeof(p.historia)));
            s_pronto = false;   // escolha nova: READY de novo
            Log("[sala] o host escolheu %s (slot %d).", s_historiaHost.c_str(), s_escolhaHost);
            return;
        }
        proto::PktSala p;
        memcpy(&p, data, sizeof(p));
        if (p.sub == proto::SALA_ANDAMENTO) {
            std::lock_guard<std::mutex> g(s_mx);
            if (!s_andamento) Log("[sala] a partida do host ja esta em andamento: carrega direto quando o save resolver.");
            s_andamento = true;
            return;
        }
        if (p.sub != proto::SALA_COMECAR) return;
        if (!menu::NaTelaDoMenu()) { Log("[sala] o host comecou, mas este jogo nao esta no menu principal."); return; }
        {
            std::lock_guard<std::mutex> g(s_mx);
            s_carregou = true;
        }
        const int escolha = sala::Escolhido();
        Log("[sala] o host comecou: carregando o jogo%s.", escolha == 0 ? " (NEW CAMPAIGN)" : "");
        painel::Fechar();
        if (escolha == 0) menu::CarregarSlot(0);   // campanha nova nos dois
        else menu::CarregarJogo();                 // o save deste jogo (ou o baixado do host, que e o mais recente)
        return;
    }
    if (len < sizeof(proto::PktSave) || data[0] != proto::PKT_SAVE) return;
    proto::PktSave h;
    memcpy(&h, data, sizeof(h));
    const uint8_t* dados = data + sizeof(h);
    const uint32_t n = static_cast<uint32_t>(std::min<size_t>(h.n, len - sizeof(h)));
    Depois depois;
    {
        std::lock_guard<std::mutex> g(s_mx);
        if (net::GetMode() == net::Mode::Host) {
            switch (h.sub) {
            case proto::SAVE_PEDIR: {
                if (EscolhaAtual() == 0) {
                    Log("[sala] o amigo pediu o save, mas o host escolheu NEW CAMPAIGN: os dois comecam do zero.");
                    Mandar(proto::SAVE_NENHUM, 0);
                    s_amigoBaixando = false;
                    break;
                }
                const std::wstring arq = ArquivoDe(EscolhaAtual());
                if (!saves::Ler(arq, s_tx)) {
                    Log("[sala] o amigo pediu o save, mas este jogo nao tem save: ele comeca do zero.");
                    Mandar(proto::SAVE_NENHUM, 0);
                    s_amigoBaixando = false;
                    break;
                }
                s_txFeito = 0;
                s_enviando = s_amigoBaixando = true;
                s_fimMandado = false;
                s_txCorromper = s_corromper;
                s_corromper = false;
                s_credito = 0;
                s_ultTick = GetTickCount64();
                Mandar(proto::SAVE_INICIO, static_cast<uint32_t>(s_tx.size()));
                Log("[sala] mandando o save %ls (%zu bytes) a %d KB/s%s.", arq.c_str(), s_tx.size(), s_kbps, s_txCorromper ? " (teste: com 1 byte trocado)" : "");
                break;
            }
            case proto::SAVE_OK: s_amigoBaixando = s_enviando = false; s_tx.clear(); Log("[sala] o amigo gravou o save."); break;
            case proto::SAVE_FALHOU:
                if (h.v) { s_amigoBaixando = s_enviando = false; s_tx.clear(); Log("[sala] o amigo desistiu do save."); }
                else Log("[sala] o save chegou errado no amigo: ele vai pedir de novo.");
                break;
            default: break;
            }
        } else if (net::GetMode() == net::Mode::Client) {
            switch (h.sub) {
            case proto::SAVE_INICIO:
                if (h.v == 0 || h.v > 4u * 1024 * 1024) { Log("[sala] tamanho de save invalido (%u).", h.v); break; }
                s_rxTam = h.v;
                s_rx.clear();
                s_rx.reserve(h.v);
                s_conv = C_BAIXANDO;
                Log("[sala] baixando o save do host (%u bytes).", h.v);
                break;
            case proto::SAVE_PEDACO:
                if (s_conv == C_BAIXANDO && h.v == s_rx.size() && s_rx.size() + n <= s_rxTam) s_rx.insert(s_rx.end(), dados, dados + n);
                break;
            case proto::SAVE_FIM:
                if (s_conv == C_BAIXANDO) depois = Terminar(h.v);
                break;
            case proto::SAVE_NENHUM:
                s_conv = C_PRONTO;
                Log("[sala] o host nao tem save: os dois comecam do zero.");
                break;
            default: break;
            }
        }
    }
    Aplicar(depois);
}

void Tick()
{
    const net::Mode m = net::GetMode();
    const auto& r = net::Remote();
    Depois depois;
    bool desconectar = false;
    {
        std::lock_guard<std::mutex> g(s_mx);
        // --- convidado
        const uint32_t quedas = net::QuedasRemotas();
        if (m == net::Mode::Client && r.connected && r.name[0] && menu::NaTelaDoMenu()) {
            if (!s_naSala) s_quedasVistas = quedas;
            s_naSala = true;
            if (s_conv == C_NADA) {
                if (saves::TemSave()) s_conv = C_PRONTO;
                else if (saves::SlotVazio() == 0 && !teste::Quebrado(teste::Q_SAVE_PORCIMA)) { s_conv = C_PRONTO; s_sair = "NO ROOM FOR YOUR FRIEND'S SAVE"; }
                else {
                    s_conv = C_PEDIU;
                    s_tentativas = 0;
                    s_slot = 0;
                    Mandar(proto::SAVE_PEDIR, 0);
                    Log("[sala] sem save: pedindo o do host.");
                }
            }
            // Partida em andamento: sem sala nem START GAME. Cada um aparece onde o proprio save esta.
            if (s_andamento && s_conv == C_PRONTO && s_sair.empty() && !s_carregou) {
                s_carregou = true;
                depois.carregar = true;
                Log("[sala] partida em andamento: carregando o jogo direto%s.", s_slot ? " (com o save baixado do host)" : "");
            }
        } else if (s_naSala && !(m == net::Mode::Client && r.connected)) {
            // Caiu pelo outro lado = o host saiu. Se fomos nos (LEAVE LOBBY, entrar em outra partida), so limpa.
            const bool hostSaiu = quedas != s_quedasVistas;
            s_naSala = false;
            if (hostSaiu && teste::Quebrado(teste::Q_HOST_SAIU)) {
                Log("[sala] (quebra hostsaiu) o host saiu e o convidado nao reage.");
            } else {
                const bool baixava = s_conv == C_PEDIU || s_conv == C_BAIXANDO;
                s_conv = C_NADA;
                s_rx.clear();
                if (hostSaiu && m == net::Mode::Client && menu::NaTelaDoMenu()) {
                    Log("[sala] o host saiu da sala%s.", baixava ? " no meio do download (nada gravado)" : "");
                    depois.aviso = "THE HOST LEFT THE LOBBY";
                    depois.lista = true;
                    desconectar = true;
                }
            }
        }
        if (m == net::Mode::Off) { s_naSala = false; s_conv = C_NADA; s_rx.clear(); }
        if (!(m == net::Mode::Client && r.connected)) s_andamento = s_carregou = false;   // vale so para esta conexao
        else if (!menu::NaTelaDoMenu() && !teste::Quebrado(teste::Q_VOLTA_MENU)) s_carregou = true;   // ja esta no jogo: voltar ao menu conectado nao recarrega sozinho
        if (!s_sair.empty()) {
            depois.aviso = s_sair;
            depois.lista = true;
            desconectar = true;
            s_sair.clear();
            s_naSala = false;
        }
        // --- host: manda os pedacos a s_kbps
        const ULONGLONG agora = GetTickCount64();
        if (m == net::Mode::Host && r.connected) {
            // Host no mapa com convidado que entrou depois (nao veio da sala): avisa que a partida ja esta em
            // andamento (ele carrega direto). Quem conectou com o host no menu veio da sala e carrega pelo START GAME.
            if (menu::NaTelaDoMenu()) s_andamentoMandado = true;
            else if (r.name[0] && !s_andamentoMandado) {
                s_andamentoMandado = true;
                if (teste::Quebrado(teste::Q_ANDAMENTO)) Log("[sala] (quebra andamento) SALA_ANDAMENTO nao mandado.");
                else {
                    proto::PktSala p{ proto::PKT_SALA, proto::SALA_ANDAMENTO };
                    const uint8_t* b = reinterpret_cast<const uint8_t*>(&p);
                    s_saida.emplace_back(b, b + sizeof(p));
                    Log("[sala] convidado entrou com a partida em andamento: avisado.");
                }
            }
            if (s_enviando) {
                s_credito = std::min(s_credito + (agora - s_ultTick) / 1000.0 * s_kbps * 1024.0, 4.0 * kPedaco);
                while (s_txFeito < s_tx.size()) {
                    const uint32_t n = std::min<uint32_t>(kPedaco, static_cast<uint32_t>(s_tx.size()) - s_txFeito);
                    if (s_credito < n) break;
                    uint8_t buf[kPedaco];
                    memcpy(buf, s_tx.data() + s_txFeito, n);
                    if (s_txCorromper && s_txFeito <= 100 && 100 < s_txFeito + n) { buf[100 - s_txFeito] ^= 0xFF; s_txCorromper = false; }
                    Mandar(proto::SAVE_PEDACO, s_txFeito, buf, n);
                    s_txFeito += n;
                    s_credito -= n;
                }
                if (s_txFeito == s_tx.size() && !s_fimMandado) {
                    Mandar(proto::SAVE_FIM, saves::Crc(s_tx.data(), s_tx.size()));
                    s_fimMandado = true;
                    s_enviando = false;
                }
            }
        } else {
            s_enviando = s_amigoBaixando = false;
            s_tx.clear();
        }
        if (!(m == net::Mode::Host && r.connected)) s_andamentoMandado = false;
        // READY e escolha: valem so para esta conexao
        if (m == net::Mode::Host && r.connected && r.name[0] && menu::NaTelaDoMenu() && !s_escolhaMandada) {
            s_escolhaMandada = true;
            MandarEscolha();
        }
        if (!(m == net::Mode::Host && r.connected)) { s_escolhaMandada = false; s_prontoRemoto = false; }
        if (!(m == net::Mode::Client && r.connected)) { s_pronto = false; s_escolhaHost = -1; s_historiaHost.clear(); }
        s_ultTick = agora;
    }
    if (desconectar) net::Disconnect();
    Aplicar(depois);
}

void DefinirPronto(bool pronto)
{
    if (net::GetMode() != net::Mode::Client || !net::Remote().connected) return;
    std::lock_guard<std::mutex> g(s_mx);
    s_pronto = pronto;
    if (teste::Quebrado(teste::Q_PRONTO)) { Log("[sala] (quebra pronto) SALA_PRONTO nao mandado."); return; }
    proto::PktSalaPronto p{ proto::PKT_SALA, proto::SALA_PRONTO, static_cast<uint8_t>(pronto ? 1 : 0) };
    const uint8_t* b = reinterpret_cast<const uint8_t*>(&p);
    s_saida.emplace_back(b, b + sizeof(p));
    Log("[sala] %s.", pronto ? "READY" : "NOT READY");
}

bool ProntoLocal() { std::lock_guard<std::mutex> g(s_mx); return s_pronto; }
bool ProntoRemoto() { std::lock_guard<std::mutex> g(s_mx); return s_prontoRemoto; }

bool TodosProntos()
{
    if (net::GetMode() != net::Mode::Host || !net::Remote().connected) return true;
    std::lock_guard<std::mutex> g(s_mx);
    return s_prontoRemoto;
}

void Escolher(int slot)
{
    if (net::GetMode() != net::Mode::Host || slot < 0 || slot > saves::kSlots + 1) return;
    std::lock_guard<std::mutex> g(s_mx);
    s_escolha = slot;
    s_prontoRemoto = false;
    if (net::Remote().connected) MandarEscolha();
    Log("[sala] save escolhido: %s (slot %d).", HistoriaDe(slot).c_str(), slot);
}

int Escolhido()
{
    std::lock_guard<std::mutex> g(s_mx);
    if (net::GetMode() == net::Mode::Host) return EscolhaAtual();
    if (net::GetMode() == net::Mode::Client && net::Remote().connected) return s_escolhaHost;
    return -1;
}

std::string HistoriaEscolhida()
{
    std::lock_guard<std::mutex> g(s_mx);
    if (net::GetMode() == net::Mode::Host) return HistoriaDe(EscolhaAtual());
    if (net::GetMode() == net::Mode::Client && net::Remote().connected) return s_historiaHost;
    return "";
}

void PegarSaida(std::vector<std::vector<uint8_t>>& out)
{
    std::lock_guard<std::mutex> g(s_mx);
    for (auto& b : s_saida) out.push_back(std::move(b));
    s_saida.clear();
}

float Progresso() { std::lock_guard<std::mutex> g(s_mx); return ProgressoTravado(); }
bool  Baixando() { return Progresso() >= 0.0f; }
int   Falhas() { std::lock_guard<std::mutex> g(s_mx); return s_falhas; }
int   SlotGravado() { std::lock_guard<std::mutex> g(s_mx); return s_slot; }
void  DefinirTaxa(int kbps) { std::lock_guard<std::mutex> g(s_mx); s_kbps = kbps < 1 ? 1 : kbps > 1024 ? 1024 : kbps; Log("[sala] taxa do save: %d KB/s.", s_kbps); }
void  CorromperProximo(bool sim) { std::lock_guard<std::mutex> g(s_mx); s_corromper = sim; }

} // namespace sala
