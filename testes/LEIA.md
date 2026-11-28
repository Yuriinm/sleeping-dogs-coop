# Testes automáticos do coop

Os testes abrem duas cópias do jogo, conectam uma na outra, conferem o que tem que estar igual nos dois jogos e mostram uma linha no fim:

```
RESULTADO: PASSOU
```

ou `RESULTADO: FALHOU`. Ninguém precisa jogar: o lançador abre os jogos, fecha o aviso de salvamento e entra no save sozinho (tecla Enter mandada pelo mod), conecta um no outro e testa.

Primeira rodada completa no jogo (25/11/2026 02:16, v0.3.3): os 8 testes PASSOU e as 4 quebras pegas, em cerca de 3 minutos.

## Como rodar

Na pasta `sleeping dogs coop`:

| Comando | O que faz | Precisa do jogo? |
|---|---|---|
| `python -I testes/sdcoop_testes.py autoteste` | Testa os próprios testes com um mundo falso: o avaliador e as 7 quebras de propósito | Não |
| `python -I testes/sdcoop_testes.py preparar` | Cria ou atualiza as cópias de teste em `teste_copias\` | Não |
| `python -I testes/sdcoop_testes.py rodar` | Abre os dois jogos e roda a suite | Sim |
| `python -I testes/sdcoop_testes.py rodar --mutantes` | Faz o mesmo e, depois, confere que cada teste falha quando a correção dele está desligada | Sim |
| `python -I testes/sdcoop_testes.py rodar --so portas` | Roda só alguns testes, mais os que eles precisam | Sim |

Feche o jogo antes de rodar `rodar`. O lançador nunca fecha um jogo que ele não abriu.

## A sua instalação não é tocada

- As cópias ficam em `teste_copias\copia1` e `copia2`. Os arquivos grandes (`.big`, áudio, vídeos) são *hard links*: não ocupam espaço e o jogo só os lê.
- O que o jogo pode gravar é **copiado**: saves, opções, `DisplaySettings.xml`, e os `.ini`.
  Cada cópia guarda o próprio progresso.
- No fim de cada rodada, o lançador confere tamanho e data de todos os arquivos ligados. Se algum mudou, o resultado é FALHOU, com um alerta.
- A ponte de controle (TCP só em `127.0.0.1`) só liga com `ponte=1` no `sdcoop.ini`. O lançador escreve isso apenas nas cópias de teste. A instalação de jogar continua com a ponte desligada.

## Os testes

| Teste | Confere | Quebra que ele tem que pegar |
|---|---|---|
| `inicio` | A mesma versão do mod nas duas cópias, o exe conhecido e nenhuma quebra ligada | |
| `no_mapa` | Os dois jogadores no mapa | |
| `conexao` | `host` e `conectar`: as duas cópias conectadas, cada uma no modo certo | |
| `fantoche_aparece` | Cada jogo mostra o boneco do outro | |
| `fantoche_segue` | Um jogador é teleportado 3 m e o boneco dele no outro jogo vai junto (a menos de 0,75 m), nos dois sentidos | `pos` |
| `fantoche_pose` | A pose que chega pela rede é escrita no boneco em pelo menos 80% das vezes que o jogo anima o boneco (contar poses por segundo mediria o FPS, não o mod) | `pose` |
| `npcs` | O host manda NPCs, o convidado cria os bonecos, 70% das amostras ficam a menos de 2,5 m do NPC do host e o convidado fica sem pedestres próprios | `npc` |
| `portas` | Uma porta fechada nos dois jogos é aberta no host e abre também no convidado. Sem porta fechada a menos de 40 m, o host fecha uma porta aberta que os dois veem. Se nem assim houver porta, os dois jogadores são levados até as portas mais perto (até 150 m, até 3 tentativas) | `porta` |
| `golpe` | `teste golpe 30` no convidado: o jogador "bate" no boneco de NPC mais perto pelo mesmo HandleHitReaction do jogo. O golpe tem que chegar ao host, ser aplicado no NPC de verdade e tirar vida dele | `golpe` |
| `apanhar` | `teste apanhar 20` no host: o NPC mais perto do fantoche "bate" no fantoche. O golpe tem que chegar ao convidado e tirar vida do jogador dele | `dano` |
| `crash_relatorio` | Roda por último e fecha os dois jogos. `teste crash agora` derruba as duas cópias de propósito. O convidado tem que gravar `sdcoop_crash_2.txt` (dizendo que caiu no mod) e um minidump. O host, com o registrador quebrado, não pode gravar nada | `crash` (no host) |

Regras que evitam um "passou" falso:
- Cada teste confere que o que ele mede aconteceu. Por exemplo, que o jogador andou de verdade (um teleporte para dentro da parede é tentado em outra direção) e que a porta abriu no host.
- Sem NPCs perto, ou sem porta carregada nos dois jogos, o resultado é FALHOU com o motivo "inconclusivo", nunca PASSOU.
- ERRO, PULADO e teste que não rodou contam como falha.

## O que fica de cada rodada

Em `testes\resultados\<data_hora>\`:
- `resultado.json`: cada teste, o estado, o motivo e o tempo;
- os logs das duas cópias (`copiaN_sdcoop*.log`);
- o CSV do sync;
- um print de cada jogo, tirado pelo próprio mod;
- se algum jogo caiu: `copiaN_sdcoop_crash*.txt` (onde caiu, pilha, últimas exceções) e o `.dmp` (minidump para o IDA ou o WinDbg).

## Peças

- `src\ponte.cpp`: a ponte, que usa o `coopbridge` do coop-anything (`third_party\coopbridge`).
  Métodos `exec` (comando do console), `state` (seções `mod`, `jogo`, `rede`, `fantoche`, `npcs` e `portas`), `eval` (por exemplo `rede.conectado`), `events` (as linhas do log) e `screenshot`.
- `src\teste.cpp`: o estado publicado pelas partes do mod e as quebras de propósito.
- Comandos novos do console, usados pelos testes:
  - `teste quebrar <pose|pos|npc|porta>`;
  - `teste consertar tudo`;
  - `teste mover dx dy dz`;
  - `teste tecla enter`;
  - `porta abrir <nome> [e|d]`;
  - `porta fechar <nome>`.
- `testes\vendor\`: `bridge_client.py` e `gameslot.py`, do coop-anything, sem mudanças (commit `e83fc57`).
