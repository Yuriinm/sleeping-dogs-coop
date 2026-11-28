// Testes automaticos: cada parte do mod publica aqui o proprio estado (no thread dela) e a ponte
// (ponte.cpp) le na hora de responder ao teste. Tambem guarda as "quebras" de proposito: o teste de
// cada correcao tem que FALHAR quando a correcao esta desligada (gemeo mutante).
#pragma once
#include <cstdint>
#include <vector>

namespace teste {

// ---------------------------------------------------------------- quebras de proposito (gemeos mutantes)
enum Quebra : uint64_t {
    Q_POSE  = 1u << 0,   // o fantoche ignora a pose que chega pela rede
    Q_POS   = 1u << 1,   // o fantoche nao anda pela rede
    Q_NPC   = 1u << 2,   // o host nao manda os NPCs
    Q_PORTA = 1u << 3,   // as portas nao vao para a rede
    Q_GOLPE = 1u << 4,   // o convidado nao manda o golpe dele no boneco para o host
    Q_DANO  = 1u << 5,   // o host nao manda o golpe do NPC no fantoche para o convidado
    Q_CRASH = 1u << 6,   // o registrador de crash nao grava o relatorio
    Q_MUNDO = 1u << 7,   // o host nao manda a hora e o clima
    Q_MARCADOR = 1u << 8, // o nome do amigo nao e calculado
    Q_VERSAO = 1u << 9,   // o host aceita um mod de outra versao
    Q_QUEDA  = 1u << 10,  // volta ao tempo limite padrao do ENet (uma queda de alguns segundos derruba a conexao)
    Q_REGIAO = 1u << 11,  // os jogadores contam sempre como juntos (o convidado longe do host fica sem NPCs)
    Q_LOD    = 1u << 12,  // o host nao forca o LOD de animacao (NPC longe da camera do host anima devagar)
    Q_ROUPA  = 1u << 13,  // o host nao manda a roupa dos NPCs
    Q_REACAO = 1u << 14,  // o golpe do convidado nao avisa a IA do NPC (o NPC apanha e nao reage ao convidado)
    Q_VEIC   = 1u << 16,  // o dono nao manda o estado dos veiculos
    Q_VEIC_FISICA = 1u << 17, // o seguidor nao corrige a fisica do veiculo (fica parado/solto)
    Q_VEIC_FANTASMA = 1u << 18, // o fantoche continua solido para veiculos (o carro bate nele como numa parede)
    Q_VEIC_ALIADO = 1u << 19, // a tecla E do jogo volta ao normal no carro do amigo (rouba ou tira o fantoche do volante)
    Q_VEIC_GARUPA = 1u << 20, // F na moto senta direto sem a animacao de subir
    Q_VEIC_QUEDA = 1u << 21, // o piloto cai da moto e a garupa continua sentada
    Q_VEIC_QUEDA_FANT = 1u << 22,   // o fantoche do piloto sai antes da garupa ser solta (a garupa fica presa)
    Q_VEIC_DESCER     = 1u << 23,   // saindo da garupa da moto, nao solta o banco de tras (a garupa fica presa a moto)
    Q_VEIC_ESQUECER   = 1u << 25,   // a descida/queda da garupa continua lendo a moto depois que ela foi apagada
    Q_MENU_LER        = 1u << 26,   // a ponte publica o menu principal sem os itens (o teste de leitura tem que pegar)
    Q_MENU_ITEM       = 1u << 27,   // o mod nao poe o item COOP no menu principal
    Q_MENU_TELA       = 1u << 28,   // a tela COOP abre com as linhas e o titulo das Opcoes (sem trocar)
    Q_MENU_NOME       = 1u << 29,   // Enter na edicao do nome nao grava (nem no mod nem no sdcoop.ini)
    Q_ANUNCIO         = 1u << 30,   // o host nao manda o anuncio da partida (a lista JOIN GAME fica vazia)
    Q_LOBBY           = 1u << 31,   // o painel YOUR LOBBY nao aparece na sala
    Q_COMECAR         = 1ull << 32, // START GAME do host nao manda SALA_COMECAR (o convidado fica no menu)
    Q_MENU_TEMPO      = 1ull << 33, // o mod nao zera o tempo parado do menu: 60 s no painel e o jogo volta para a Splash
    Q_SAVE_PORCIMA    = 1ull << 34, // o save baixado vai para o slot 1 mesmo com arquivo la
    Q_SAVE_CRC        = 1ull << 35, // o convidado aceita o save com CRC errado
    Q_SAVE_CINZA      = 1ull << 36, // START GAME liberado com o amigo baixando o save
    Q_HOST_SAIU       = 1ull << 37, // o convidado nao reage ao host saindo da sala
    Q_ANDAMENTO       = 1ull << 38, // o host no mapa nao avisa o convidado (ele fica parado na sala)
    Q_MINI_SAVE       = 1ull << 39, // miniatura do lobby como antes: print a cada 15 s, sem esperar o save
    Q_PLACAR_TRAVA    = 1ull << 44, // com o placar aberto o overlay engole teclado e mouse (o jogador nao anda)
    Q_PLACAR_TEXTURA  = 1ull << 45, // nao carrega as texturas do jogo (o quadro sai so com cores)
    Q_PLACAR_SOLTAR   = 1ull << 46, // soltar o TAB (ou perder o foco) nao fecha o placar
    Q_MAPA_M          = 1ull << 47, // a tecla M nao vira TAB em sessao (o mapa fica sem tecla)
    Q_PLACAR_ANIM     = 1ull << 48, // o placar abre sem a animacao (ja inteiro no 1o quadro)
    Q_DINHEIRO_HUD    = 1ull << 49, // o dinheiro abaixo do minimapa nao e desenhado
    Q_PAUSA_LAYOUT    = 1ull << 50, // o menu de pausa fica no formato do DE (lista no meio, dinheiro no canto)
    Q_PAUSA_EFEITO    = 1ull << 51, // o menu de pausa fica com o escuro e o desfoque
    Q_PRONTO          = 1ull << 52, // o READY do convidado nao vai ao host
    Q_ESCOLHA         = 1ull << 53, // o save escolhido pelo host nao vai ao convidado
    Q_TELACOOP        = 1ull << 54, // a tela CO-OP MODE deixa a lista, a moldura e o selo da Options_Game (e o titulo/BACK no lugar nativo)
    Q_JOIN_IP         = 1ull << 55, // Enter em JOIN BY IP nao conecta
    Q_SLOT_SAVE       = 1ull << 56, // START GAME ignora o save escolhido (carrega o mais recente)
    Q_PAINEL_PISCA    = 1ull << 57, // o painel aparece inteiro antes da tela do jogo abrir
    Q_PAUSA_ESCURO    = 1ull << 60, // a pausa fica sem o degrade escuro da esquerda
    Q_PAUSA_PORTA     = 1ull << 61, // as opcoes da pausa nao giram como porta (ficam retas)
    Q_PAUSA_ARTE      = 1ull << 59, // a fenix em tinta nao aparece atras da lista da pausa
    Q_FUNDO           = 1ull << 58, // o painel da tela CO-OP fica opaco e tampa a arte do menu
    Q_PLACAR_INFO     = 1ull << 43, // nao manda o PKT_INFO (o amigo nao ve o dinheiro)
    Q_CLIQUE_FORA     = 1ull << 42, // clique fora do painel CO-OP e Backspace fecham o painel (o bug antigo)
    Q_VOLTA_RAPIDO    = 1ull << 41, // volta ao menu no mesmo quadro em que o fantoche foi destruido
    Q_VOLTA_MENU      = 1ull << 40, // convidado conectado que volta ao menu com o host no mapa carrega sozinho
    Q_DANO_VEIC       = 1u << 24,   // o host manda ao convidado dano no fantoche que nao veio de personagem (batida de veiculo)
    Q_PEDESTRES = 1u << 15, // o convidado nao apaga os pedestres dele ao juntar com o host (ficam ao lado dos bonecos)
};
bool     Quebrado(uint64_t q);
uint64_t Quebras();
bool     Quebrar(const char* nome, bool ligar);   // false se o nome nao existe
const char* NomesQuebras();                       // "pose pos npc porta"

// A ponte de testes esta ligada (so nas copias de teste). Publicacoes caras so acontecem com ela ligada.
void SetAtivo(bool ativo);
bool Ativo();

// ---------------------------------------------------------------- estado publicado
struct Fantoche {
    bool     existe = false;
    bool     vivo = false;
    char     status[96] = "";
    bool     temPos = false;
    float    pos[3] = {};
    uint32_t posesRede = 0;      // quantas vezes a pose da rede foi escrita no fantoche
    uint32_t capturas = 0;       // quantas vezes a pose do jogador local foi capturada
    float alturaLocal = 0, alturaRede = 0, alturaAntes = 0, alturaFant = 0;   // altura da pose (z max - z min dos ossos): em pe ~1,7, sentado menos
    uint32_t estadosRx = 0;      // pacotes de estado do amigo recebidos
    uint32_t avaliacoes = 0;     // quantas vezes o jogo calculou a pose do fantoche (depende do FPS e da camera)
};
struct NpcHost { uint32_t uid; float p[3]; bool envia; uint32_t roupa; };
struct Boneco  { int slot; uint32_t uid; int estado; bool temBoneco; float p[3]; float rx[3]; uint32_t idadeMs; bool comPose; uint32_t roupa; bool roupaAplicada; };
struct Npcs {
    uint32_t quandoMs = 0;       // GetTickCount da publicacao
    bool     host = false, convidado = false;
    int      pedestresAtivos = -1;
    bool     pedestresLigados = true;
    int      enviados = 0;
    bool     separados = false;  // os jogadores longe: cada jogo simula os proprios NPCs
    float    distAmigo = -1;
    uint32_t lodForcados = 0;    // host: NPCs com o LOD de animacao forcado agora
    uint32_t roupasEnviadas = 0, roupasAplicadas = 0, roupasSemSet = 0;
    uint32_t esticadosHost = 0, esticadosBoneco = 0;
    std::vector<NpcHost> doHost;
    std::vector<Boneco>  bonecos;
};
struct Porta { uint32_t nome; float p[3]; float d; bool aberta, fechaSozinha, esq, dir; };
struct Portas {
    uint32_t quandoMs = 0;
    uint32_t enviadas = 0, recebidas = 0, aplicadas = 0, naoCarregadas = 0;
    std::vector<Porta> perto;    // ate 40 portas, as mais perto do jogador
};

struct Combate {
    uint32_t golpesEnviados = 0, golpesRecebidos = 0, golpesAplicados = 0;   // golpe do convidado num NPC
    uint32_t danosEnviados = 0, danosRecebidos = 0, danosAplicados = 0;      // golpe de NPC no convidado
    uint32_t semAlvo = 0;
    uint32_t danosIgnorados = 0;   // host: dano no fantoche sem personagem (veiculo, queda) que nao foi ao convidado          // chegou golpe para um NPC que nao esta carregado aqui
    bool     temVida = false;
    float    vida = 0;             // vida do jogador local
    uint32_t alvoUid = 0;          // host: ultimo NPC que levou golpe do convidado
    float    alvoVidaAntes = -1, alvoVida = -1;
    float    vidaAntesDano = -1;   // convidado: vida antes do ultimo golpe de NPC aplicado
    uint32_t estimulos = 0;        // host: golpes do convidado que avisaram a IA (MELEE_ATTACK...)
    int      faccaoFantoche = -1, faccaoJogador = -1;
    int      iaAtacante = 0, iaProdutor = 0, iaAmeaca = 0;   // alvos da IA do ultimo NPC: 0 nada, 1 fantoche, 2 jogador, 3 outro
    bool     temAlvoPos = false;
    float    alvoPos[3] = {};      // host: onde esta o ultimo NPC que levou golpe do convidado (fugiu? revidou?)
};
struct Mundo {
    bool     tem = false;          // TimeOfDayManager lido
    float    segundos = 0, velocidade = 0, clima = 0, climaAlvo = 0;
    uint32_t enviados = 0, recebidos = 0, corrHora = 0, corrClima = 0;
};
struct Marcador {
    bool  camera = false, temAmigo = false;
    float amigo[3] = {};           // x, y (-1..1 na tela) e w (<= 0: atras da camera)
    float eu[3] = {};              // o jogador local, 1 m acima dos pes
    float dist = 0;
};
void PublicarMarcador(const Marcador& m);
Marcador LerMarcador();
void PublicarMundo(const Mundo& m);
Mundo LerMundo();
void PublicarCombate(const Combate& c);
Combate LerCombate();
void PublicarFantoche(const Fantoche& f);
void PublicarNpcs(Npcs&& n);
void PublicarPortas(Portas&& p);
Fantoche LerFantoche();
Npcs     LerNpcs();
Portas   LerPortas();

} // namespace teste
