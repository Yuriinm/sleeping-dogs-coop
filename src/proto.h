// Protocolo de rede do sdcoop (compartilhado entre o mod e as ferramentas de teste).
#pragma once
#include <cstdint>
#include <cmath>

namespace proto {

constexpr uint32_t kMagic    = 0x4F434453; // "SDCO"
constexpr uint16_t kProtocol = 13;  // 13: SALA_PRONTO/SALA_ESCOLHA (tela CO-OP MODE); 12: PKT_INFO (placar do TAB); 9: PKT_SALA (START GAME do menu coop); 10: PKT_SAVE (save do host); 11: SALA_ANDAMENTO
constexpr int      kSendHz   = 30;
constexpr int      kMaxOssosRede = 128;    // o Wei tem 116; acima disso a pose nao vai

// Canal 0: confiavel (HELLO, eventos). Canal 1: nao confiavel (estado do jogador). Canal 2: NPCs do host.
// Canal 3: veiculos (estado do dono, nao confiavel).
constexpr int kCanais = 4;
enum : uint8_t { PKT_HELLO = 1, PKT_STATE = 2, PKT_NPC = 3, PKT_OBJ = 4, PKT_GOLPE = 5, PKT_MUNDO = 6, PKT_NPC_ROUPA = 7, PKT_VEIC = 8, PKT_VEIC_EVT = 9, PKT_SALA = 10, PKT_SAVE = 11, PKT_INFO = 12 };
enum : uint8_t { SALA_COMECAR = 1,     // PktSala.sub: o host apertou START GAME
                 SALA_ANDAMENTO = 2,    // o host ja esta no mapa: o convidado carrega direto quando o save resolver
                 SALA_PRONTO = 3,       // convidado -> host: READY / NOT READY (PktSalaPronto)
                 SALA_ESCOLHA = 4 };    // host -> convidado: save escolhido (PktSalaEscolha)
// PktSave.sub. Convidado -> host: PEDIR, OK, FALHOU (v=1: desistiu). Host -> convidado: INICIO (v=tamanho),
// PEDACO (v=offset, n bytes depois do cabecalho, ate 1024), FIM (v=CRC-32/MPEG-2 do arquivo), NENHUM (host sem save).
enum : uint8_t { SAVE_PEDIR = 1, SAVE_INICIO = 2, SAVE_PEDACO = 3, SAVE_FIM = 4, SAVE_NENHUM = 5, SAVE_OK = 6, SAVE_FALHOU = 7 };

// Veiculos (Fase 4). Dono = quem dirige (ou o ultimo que dirigiu); epoca sobe a cada troca de dono.
constexpr int kVeicHz = 30;
enum : uint8_t { VF_MOTORISTA = 1, VF_PASSAGEIRO = 2, VF_RE = 4, VF_FREIO_MAO = 8 };   // flags do PktVeic (papel do dono)
enum : uint8_t { VE_SOLTAR = 1, VE_PASSAGEIRO = 2, VE_QUEDA = 3 };   // PktVeicEvt: dono largou o veiculo | amigo entrou(1)/saiu(0) de passageiro | piloto caiu da moto (arg = m/s antes da batida)

// Combate, confiavel no canal 0. O host decide: o golpe do convidado num boneco vai para o NPC de verdade no host;
// o golpe de um NPC no fantoche (o convidado, visto no host) vai para o jogador do convidado.
enum : uint8_t { GOLPE_NO_NPC = 1, GOLPE_NO_CONVIDADO = 2 };

// Objetos do mundo (Fase 3), confiavel no canal 0, nos dois sentidos.
enum : uint8_t { OBJ_PORTA = 1 };   // arg: 0 abre pela esquerda, 1 pela direita, 2 fecha

// NPCs (Fase 2): o host manda os pedestres perto dos dois jogadores.
constexpr int kNpcHz      = 12;   // pacotes de NPC por segundo
constexpr int kNpcMax     = 24;   // quantos NPCs no maximo
constexpr int kNpcComPose = 10;   // os mais perto do convidado levam a animacao em todo pacote
constexpr int kNpcPoseLonge = 3;  // os outros levam a animacao 1 pacote a cada 3 (antes: nunca, e deslizavam)
constexpr float kNpcRaio  = 70.0f; // metros em volta do convidado (quem ve os bonecos e ele)
constexpr int kNpcRoupaMs = 1000; // roupa (TrueCrowd) de cada NPC mandado, 1 vez por segundo

// Distancia entre os jogadores (com folga para nao ficar trocando na fronteira).
// Juntos: o host simula os NPCs e o convidado ve bonecos. Separados: cada jogo simula os NPCs em volta do proprio
// jogador (o host nem carrega a regiao do convidado, entao nao tem NPCs la para mandar).
constexpr float kSeparaM = 90.0f;  // acima disto: separados
constexpr float kJuntaM  = 60.0f;  // abaixo disto: juntos de novo

// Flags do PktState.
enum : uint8_t { ST_POS = 1, ST_ROT = 2, ST_POSE = 4 };

#pragma pack(push, 1)
// Placar do TAB: cada jogo manda o proprio nome, dinheiro e ping (RTT do ENet) a cada 1 s, nao confiavel, canal 1.
struct PktInfo {
    uint8_t  type;
    char     nome[17];
    int32_t  dinheiro;   // INT32_MIN = nao sabe (menu, carregando)
    uint16_t pingMs;
};
struct PktHello {
    uint8_t  type;
    uint32_t magic;
    uint16_t protocol;
    char     name[32];
    char     exeHash[17]; // 16 primeiros caracteres do SHA-256 + '\0'
};
// Estado do personagem. Depois do cabecalho vem nOssos * OssoRede (se ST_POSE).
struct PktState {
    uint8_t  type;
    uint32_t seq;
    uint32_t timeMs;   // GetTickCount de quem mandou (para a interpolacao)
    uint8_t  flags;
    float    x, y, z;  // posicao no mundo (linha 3 da matriz)
    uint32_t rot;      // rotacao do corpo (quaternion compactado, ver PackQuat)
    uint8_t  nOssos;
};
// Um NPC do host. Depois do cabecalho vem nOssos * OssoRede (se ST_POSE).
struct PktNpc {
    uint8_t  type;
    uint32_t seq;
    uint32_t timeMs;
    uint32_t uid;      // id do SimObject no jogo do host (identifica o NPC)
    uint32_t prop;     // qSymbol do archetype (mArchetypePropSetSymbol): que tipo de pessoa
    uint32_t prop2;    // qSymbol do propset (mPropSetSymbol), plano B
    uint8_t  flags;
    float    x, y, z;
    uint32_t rot;
    uint8_t  nOssos;
};
// Um evento de objeto: name = qSymbol do SimObject (o mesmo nos dois jogos).
struct PktObj {
    uint8_t  type;
    uint8_t  kind;
    uint8_t  arg;
    uint32_t name;
    uint32_t a, b;     // reservado
};
// Um golpe (os campos do HitRecord do jogo que importam para a reacao e o dano).
struct PktGolpe {
    uint8_t  type;
    uint8_t  kind;        // GOLPE_*
    uint32_t uid;         // NO_NPC: o NPC do host que apanhou. NO_CONVIDADO: o NPC do host que bateu (0 = outro)
    int32_t  tipo;        // mAttackTypeID (indice em AttackType: 8 Light, 11 Heavy...)
    int32_t  dano;        // mDamage
    int32_t  lateral, altura;
    uint8_t  costas;      // mAttackFromBehind
    uint32_t material, audio, intensidade;   // qSymbol
    float    pos[3], dir[3], normal[3];
    int32_t  osso;
    float    offset[3];
};
// Hora do dia e clima do host (1 por segundo, canal 1).
struct PktMundo {
    uint8_t  type;
    uint32_t seq;
    float    segundos;    // m_SecondsSinceMidnight
    float    velocidade;  // m_GameSecondsPerRealSecond
    float    clima;       // m_WeatherState (0..2)
    float    climaAlvo;   // m_WeatherTarget
};
// Roupa de um NPC do host (TrueCrowdSet::Instance). Depois do cabecalho vem nPartes * PecaRede.
// O TrueCrowdSet e achado no convidado pelo arquivo + entidade + chave (os ponteiros mudam entre os jogos).
struct PktNpcRoupa {
    uint8_t  type;
    uint32_t uid;
    uint32_t arquivo;     // TrueCrowdSet::mResourceFilename (qSymbol)
    uint32_t entidade;    // TrueCrowdSet::mEntityIndex
    uint8_t  chave[16];   // TrueCrowdSet::mKey (BitFlags128)
    float    morph[2];    // Instance::mMorphWeights
    uint8_t  nPartes;     // Instance::mNumParts (ate 16)
};
struct PecaRede {
    uint16_t modelo;      // ModelTextureCombination::mModelIndex
    uint16_t textura;     // mTextureSetIndex
    uint8_t  temTint;     // mColourTint != nullptr
    float    tint[4];     // *mColourTint (r, g, b, a)
};
// Estado de um veiculo, mandado pelo dono a kVeicHz (canal 3).
struct PktVeic {
    uint8_t  type;
    uint32_t seq;
    uint32_t timeMs;
    uint32_t id;       // id de rede (bit 31 = criado pelo host)
    uint32_t arq;      // qSymbol do arquetipo ("object-physical-vehicle-...")
    uint32_t epoca;
    uint8_t  flags;    // VF_*
    float    pos[3];
    float    q[4];     // rotacao (x, y, z, w)
    float    vel[3];   // m/s (mundo)
    float    ang[3];   // rad/s (mundo)
    int8_t   direcao;  // input do dono x127
    int8_t   acel;     // acelerador/freio x127
};
// Save do host para o convidado sem save (confiavel, canal 0). Os bytes do PEDACO vem logo depois.
struct PktSave {
    uint8_t  type;
    uint8_t  sub;      // SAVE_*
    uint16_t n;        // bytes depois do cabecalho (PEDACO)
    uint32_t v;        // tamanho / offset / CRC / desistiu
};
// Sala do menu coop (confiavel, canal 0).
struct PktSala {
    uint8_t  type;
    uint8_t  sub;      // SALA_*
};
struct PktSalaPronto {
    uint8_t  type;
    uint8_t  sub;      // SALA_PRONTO
    uint8_t  pronto;   // 1 READY, 0 NOT READY
};
struct PktSalaEscolha {
    uint8_t  type;
    uint8_t  sub;      // SALA_ESCOLHA
    uint8_t  slot;     // 1..4 GameSlot, 5 autosave, 0 NEW CAMPAIGN
    char     historia[32];   // chave do titulo do save ("$SGTITLE_..."), ou "NEW CAMPAIGN"
};
// Evento de veiculo (confiavel, canal 0).
struct PktVeicEvt {
    uint8_t  type;
    uint8_t  kind;     // VE_*
    uint8_t  arg;
    uint32_t id;
    uint32_t epoca;
};
// Um osso em espaco de modelo (relativo ao corpo): rotacao compactada + posicao em milimetros.
struct OssoRede {
    uint32_t rot;
    int16_t  t[3];
};
#pragma pack(pop)

constexpr size_t kMaxState = sizeof(PktState) + kMaxOssosRede * sizeof(OssoRede);
constexpr size_t kMaxNpc   = sizeof(PktNpc) + kMaxOssosRede * sizeof(OssoRede);

// Quaternion (x, y, z, w) em 32 bits, "smallest three": 2 bits dizem qual componente e o maior
// (reconstruido pela norma) e os outros tres usam 10 bits cada. Erro < 0,2 grau.
inline uint32_t PackQuat(const float q[4])
{
    int maior = 0;
    for (int i = 1; i < 4; ++i) if (fabsf(q[i]) > fabsf(q[maior])) maior = i;
    float s = q[maior] < 0 ? -1.0f : 1.0f;
    float n = sqrtf(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (n < 1e-6f) n = 1.0f;
    uint32_t r = static_cast<uint32_t>(maior) << 30;
    int sh = 20;
    for (int i = 0; i < 4; ++i) {
        if (i == maior) continue;
        float v = q[i] * s / n * 0.70710678f + 0.5f;  // [-1/raiz2, 1/raiz2] -> [0, 1]
        int iv = static_cast<int>(v * 1023.0f + 0.5f);
        iv = iv < 0 ? 0 : (iv > 1023 ? 1023 : iv);
        r |= static_cast<uint32_t>(iv) << sh;
        sh -= 10;
    }
    return r;
}

inline void UnpackQuat(uint32_t r, float q[4])
{
    int maior = static_cast<int>(r >> 30);
    int sh = 20;
    float soma = 0;
    for (int i = 0; i < 4; ++i) {
        if (i == maior) continue;
        float v = ((r >> sh) & 1023u) / 1023.0f;
        q[i] = (v - 0.5f) * 1.41421356f;
        soma += q[i] * q[i];
        sh -= 10;
    }
    q[maior] = soma < 1.0f ? sqrtf(1.0f - soma) : 0.0f;
}

inline int16_t PackMm(float metros)
{
    float v = metros * 1000.0f;
    v = v > 32767.0f ? 32767.0f : (v < -32767.0f ? -32767.0f : v);
    return static_cast<int16_t>(lrintf(v));
}

} // namespace proto
