# Progresso

## Fase 0: base (2026-11-23)

| Item | Estado | Como foi verificado |
|---|---|---|
| DLL carrega com o jogo (proxy dinput8) | ✅ | log: "iniciando", sem crash |
| Reconhece o build do exe (SHA-256) | ✅ | log: "Build conhecido" |
| Hook D3D11 + overlay ImGui | ✅ | log: "Overlay pronto (1600x900)" |
| Mensagem "sdcoop carregado" na tela | ⏳ falta ver | precisa olhar a tela |
| Console abre com F8 | ✅ | o usuário testou no jogo |
| Console bloqueia o input do jogo | ✅ | o usuário testou: com F8 aberto, o personagem não se mexe |
| Leitura da posição do jogador | ✅ | o usuário testou: `pos` mostrou 888.51 -125.63 22.34 com o save carregado |
| Não pausar ao perder o foco | ✅ | o usuário testou: clicou fora da janela e o jogo continuou rodando, sem abrir o menu |
| Menu (Esc) sem pausar o jogo (v0.0.2) | ✅ | o usuário testou: o mundo continua rodando com o menu aberto |
| Sem o zoom contínuo da pausa | ✅ | o usuário testou |
| Câmera parada com o menu aberto (inclusive depois do mapa) | ✅ | o usuário testou: comandos do gameplay travados com o menu aberto, mouse livre no mapa |
| Sem o zoom fixo ao abrir o menu | ⏸ deixado de lado | causa achada (efeito de pausa, FOV -5°) e correção instalada; o usuário pediu para não focar nisso |
| Mapa abre sem pausar (sem tela preta) | ✅ | o usuário testou; Frida: tela do mapa a 60 quadros/s, mundo a 1.0x |
| Host / conectar por IP (ENet) | ✅ | netprobe: conectou, ping 6 ms |
| Troca de HELLO e posições a 20 Hz | ✅ | netprobe: 1 HELLO, 100 STATE em 5 s |
| Aviso de exe ou versão diferente | ✅ | log: "AVISO: o exe do jogo do amigo e diferente" |
| Teste com 2 PCs pelo Radmin | ⏳ | precisa de um amigo ou segundo PC |

## Fase 1: fantoche do amigo (em andamento)

| Item | Estado | Como foi verificado |
|---|---|---|
| Criar o fantoche (NPC com o visual do Wei, IA em controle por script) | ✅ | log: "criado ... IA em controle por script"; o usuário viu no jogo |
| Mover o fantoche (TeleportEvent a cada quadro, `fantoche espelhar`) | ✅ | Frida: segue a 1,50 m; o usuário viu no jogo |
| Corpo inteiro (pernas) | ✅ | o usuário testou; `fantoche diag`: 10 modelos carregados (estado 3) |
| Mesma roupa do jogador (calça, sapato, acessórios) | ⏳ parcial | o fantoche pega só 10 dos 16 modelos do jogador: aparece com a base do corpo, sem calça, sapato e colar |
| Mover pela posição recebida da rede | ✅ | duas cópias do jogo (2026-11-23): o usuário viu o outro jogador andar | agora com interpolação (100 ms no passado) |
| Animação (copiar o esqueleto) | ✅ local | `fantoche espelhar`: log "pose: aplicando no fantoche (116 ossos)"; o usuário viu o fantoche repetir andar, correr, pular e lutar |
| Animação pela rede (enviar a pose) | ✅ | logs das duas cópias: "pose: aplicando no fantoche (116 ossos, vinda da rede)"; o usuário viu até as animações de apanhar | protocolo 2: 30 Hz, posição + direção + 116 ossos em 1187 bytes; `netprobe teste`: erro máx. 0,24° e 0,5 mm |
| Fantoche criado/apagado sozinho ao conectar/desconectar | ✅ | log: "o amigo esta no mapa: criando o fantoche dele" nas duas cópias; depois de um carregamento agora volta sozinho (v0.1.1, falta testar) |
| Teste sozinho: modo eco (`teste_eco.bat`) e duas cópias do jogo | ✅ duas cópias / ⏳ eco | guia em `docs/TESTE_SOZINHO.md` |
| Rotação pela rede e interpolação | ✅ | duas cópias | rotação do corpo em quaternion; mistura dos 2 pacotes vizinhos |

## Fase 2: mundo igual nos dois jogos (em andamento, v0.2.0)

| Item | Estado | Como foi verificado |
|---|---|---|
| Achar no DE a lista de pedestres e o liga/desliga | ✅ | IDA: instância `0x23DC610`, helper `0x413870`, flag `0x207AE69`; campos do `PedSpawningInfo` conferidos pelo construtor `0x40D860` e pelo `CollectInfoForOne` `0x409800` |
| Convidado desliga os próprios pedestres | ⏳ falta testar no jogo | log: "pedestres deste jogo desligados"; teste solo: `npcs pedestres 0` |
| Host manda os NPCs perto dos dois (até 16; 8 com animação; 12 Hz) | ⏳ falta testar no jogo | log do host: "mandando N NPCs para o amigo" |
| Convidado cria um boneco para cada NPC do host e move/anima | ⏳ falta testar no jogo | log do convidado: "boneco N criado para o NPC ... (modelo via ...)" |
| Mesmo tipo de pessoa (archetype do host) | ⏳ | se o archetype não servir, usa o propset; plano C: cara do Wei |
| Mesma roupa exata de cada NPC (assinatura TrueCrowd) | ❌ ainda não | a assinatura tem ponteiros; precisa converter para índices |
| Combate: golpe do convidado vale no host; NPC do host enxerga o convidado | ❌ ainda não | |
| NPCs de missão, carros e trânsito | ❌ ainda não | |

## Testes automaticos (v0.3.3, 2026-11-25)

| Item | Estado | Como foi verificado |
|---|---|---|
| Ponte de controle no mod (coopbridge) | ✅ | as duas copias responderam ping/state/screenshot |
| Duas copias de teste sem mexer na instalacao | ✅ | hard links + copia do que o jogo grava; checagem no fim de cada rodada sem alerta |
| Entrar no mapa sem ninguem (Enter pelo mod) | ✅ | `no_mapa` PASSOU nas rodadas 02:11 e 02:16 |
| Suite: conexao, fantoche (aparece, segue, pose), NPCs, portas | ✅ | rodada 02:16: os 8 PASSOU |
| Cada correcao desligada faz o teste dela falhar (mutantes) | ✅ | pos, pose, npc e porta pegos |
| Rede ruim (lag/perda com o chaos box) | ❌ ainda nao | |
| Teste em 2 PCs pelo Radmin | ❌ ainda nao | |

## Menu CO-OP MODE refeito, placar do TAB e pausa (2026-11-27, branch menu-coop)

| Item | Estado | Como foi verificado |
|---|---|---|
| Placar do TAB (nome, ping, status) com texturas do jogo | ⏳ falta testar no jogo | autoteste (mundo falso) PASSOU |
| Pausa sem tela vermelha/movimento + frase chinesa ao lado do PAUSED | ✅ | o usuário testou: "funcionou" |
| Dinheiro no HUD | ⏳ falta testar no jogo | autoteste PASSOU |
| Tela CO-OP MODE de verdade (Options_Game do jogo com a animação dela) | ✅ abre | o usuário viu no jogo (print) |
| Abas LOBBY / OPTIONS / INVITE FRIENDS / FRIEND LIST, lista PLAYERS com coroa e PING | ⏳ falta testar tudo | autoteste PASSOU; mockups em docs/prints/mock_tela_coop_*.png |
| Sala criada ao abrir a tela; LEAVE LOBBY / Esc saem da sala | ⏳ | autoteste PASSOU |
| READY / NOT READY do convidado; START GAME só com todos prontos | ⏳ | autoteste PASSOU (mutante pronto pego) |
| Host escolhe o save (slot, autosave ou NEW CAMPAIGN) e o START GAME carrega ele | ⏳ | autoteste PASSOU (mutantes escolha e slotsave pegos) |
| CHARACTER do convidado (só seleção, sdcoop.ini `personagem=`) | ⏳ | autoteste PASSOU |
| Entrar por FRIEND LIST ou JOIN BY IP | ⏳ | autoteste PASSOU (mutante joinip pego) |
| SAVE colado no START GAME | ✅ corrigido | pedido do usuário pelo print; falta ver de novo no jogo |
| Menu piscava 1 s ao clicar no CO-OP MODE | ✅ corrigido | teste novo + mutante painelpisca; falta ver no jogo |
| Título CO-OP MODE e BACK na posição da referência | ⏳ | só confirmo com print do usuário |
| Portas na pausa: opções entreabertas (−30°, perspectiva 80); só a opção sob o mouse gira até ficar reta (~0,2 s) | ✅ no jogo (cópia de teste) | vídeo com o mouse de verdade (`testes/resultados/video_pausa_porta.mp4`); o usuário escolheu o lado no `comparacao_portas.mp4`; autoteste PASSOU (mutante pausaporta pego) |
| Mouse seleciona todas as opções com as portas giradas | ✅ corrigido | na cópia: MAP/UPGRADES/SOCIAL HUB não selecionavam; depois da correção, as 7 opções testadas selecionam |

Detalhes técnicos: docs/MODLOG.md ("Tela CO-OP MODE: RE" e "Tela CO-OP MODE: abas..."). DLL instalada (portas na pausa, 27/11): SHA-256 bab13b56...fa1c5.

## Instalador (2026-11-27, branch menu-coop)
- [x] `SleepingDogsCoop_Instalador_v0.6.0.exe` (Inno Setup 6): acha o jogo na Steam sozinho, escolha manual da pasta, instala em qualquer pasta com o jogo, backup do dinput8.dll de outro mod, firewall, desinstalador. Detalhes: `docs/INSTALADOR.md`.
- [x] `sdcoop_gerar.exe`: texturas e fontes geradas do jogo de quem instala (sem Python), iguais byte a byte as dos scripts.
- [x] `testes/instalador_testes.py tudo`: PASSOU (com 4 mutantes pegos).
- [ ] Suporte ao exe da Steam (esperando o dono instalar pela Steam para comparar o exe).
- [ ] Versao de instalacao manual.
