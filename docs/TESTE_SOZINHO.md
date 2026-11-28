# Como testar o coop sozinho (sem amigo)

Há dois jeitos de testar. Comece pelo primeiro, que é mais leve.

## Jeito 1: modo eco (um jogo só)

Um programinha, o `netprobe.exe`, faz o papel do amigo. Ele recebe pela rede o que o seu jogo manda (posição, direção e os 116 ossos do personagem) e devolve tudo. O seu jogo trata isso como se fosse o amigo, e o fantoche aparece 1,5 m ao seu lado repetindo você. É o mesmo caminho que os dados vão fazer com o amigo de verdade, com uma diferença: aqui a origem é você.

1. Abra o jogo e carregue o save.
2. Aperte **F8** e digite `host`.
3. Na pasta `sleeping dogs coop`, dê dois cliques em **`teste_eco.bat`**.
4. O fantoche aparece sozinho em uns 4 segundos. Ande, corra e lute para ver se ele repete com um pequeno atraso.
5. Para parar, feche a janela preta do `teste_eco.bat`. O fantoche some sozinho.

O `teste_eco.bat` já simula uma internet ruim: **100 ms de atraso e 5% dos pacotes perdidos**. Para mudar, abra o arquivo no Bloco de Notas e troque os números da linha `netprobe.exe 127.0.0.1 7777 0 eco 100 5`:
- `100` = atraso em milissegundos. O Radmin entre cidades costuma ficar entre 30 e 80 ms.
- `5` = porcentagem de pacotes perdidos.
- Para ver o pior caso, use `250 15`.

## Jeito 2: duas cópias do jogo no mesmo PC

O jogo normalmente não deixa abrir duas vezes: ao abrir, ele cria uma trava chamada "UFG_GameMutex_SD2" e, se ela já existir, a segunda cópia fecha na hora. O mod desfaz essa trava antes de o jogo começar, então agora duas cópias abrem.

**Antes:** deixe o jogo em **modo janela** nas opções de vídeo, com uma resolução menor (por exemplo, 1280x720), para caber duas janelas na tela. Duas cópias pesam o dobro no PC; se ficar lento, baixe a qualidade gráfica.

1. Abra o jogo normalmente e carregue o save. Esta é a **cópia 1**.
2. Abra o jogo de novo, pelo mesmo atalho ou pelo `sdhdship.exe`. Esta é a **cópia 2**. No canto da tela aparece em vermelho "COPIA 2 DO JOGO - nao salve aqui".
3. Na cópia 2, carregue o mesmo save (ou outro).
4. Na **cópia 1**: F8, digite `host`.
5. Na **cópia 2**: F8, digite `conectar 127.0.0.1`.
6. Em poucos segundos, cada jogo cria o fantoche do outro. Clique numa janela e jogue: o seu personagem aparece como fantoche na outra janela.

Só a janela que está em foco recebe o teclado. A outra continua rodando sem pausar.

**Cuidado:** as duas cópias usam a mesma pasta de saves. **Não salve na cópia 2**, ou ela pode sobrescrever o progresso da cópia 1. A cópia 2 grava o log dela em `sdcoop_2.log`.

Para desligar a liberação de duas cópias, troque `varias_copias=1` para `varias_copias=0` no `sdcoop.ini`, na pasta do jogo.

## O que olhar no log (`DE\sdcoop.log`)

- `teste solo (eco)`: o netprobe se identificou.
- `o amigo esta no mapa: criando o fantoche dele`: a criação automática funcionou.
- `rede: recebendo o estado do amigo (116 ossos, 1187 bytes)`: a pose está chegando.
- `pose: aplicando no fantoche (116 ossos, vinda da rede)`: a animação vinda da rede está sendo aplicada.

## Fase 2: NPCs (v0.2.0)

Com duas cópias, do mesmo jeito do Jeito 2 (cópia 1 = `host`, cópia 2 = `conectar 127.0.0.1`):

- Na **cópia 2** (convidado), os pedestres dela somem e no lugar aparecem os pedestres da cópia 1, andando igual.
- Bata em alguém na cópia 1: na cópia 2 você vê o NPC correr ou bater no host.
- `npcs` no console mostra o estado: pedestres ligados ou desligados, quantos NPCs o host manda e quantos bonecos existem.
- Para testar só o desligar dos pedestres, com um jogo só: `npcs pedestres 0` (e `npcs pedestres 1` para voltar).

No log:
- host (`sdcoop.log`): `host: mandando N NPCs para o amigo`;
- convidado (`sdcoop_2.log`): `pedestres deste jogo desligados`, `recebendo NPCs do host` e `boneco N criado para o NPC ... (modelo via archetype|propset|npcPlayer)`.

Ainda não estão prontos:
- a roupa exata de cada NPC: vem o mesmo tipo de pessoa, mas a roupa pode ser outra;
- o convidado bater nos NPCs e os NPCs atacarem o convidado;
- carros e NPCs de missão.
