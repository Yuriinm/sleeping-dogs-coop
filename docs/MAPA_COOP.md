# Mapa do jogo para o coop (coop-reverse-engineer, 2026-11-25)

Exe analisado: `sdhdship.exe` DE 1.0, CL 492282, SHA-256 `2a33ec78…27da` (detalhes em `local/identity.md`).
Endereços são RVAs (somar à base do exe). As fontes são as notas de pesquisa do autor, fora deste repositório.
Nenhum código do jogo (descompilado ou não) é publicado aqui.

Como cada fato é conhecido:
- **jogo**: confirmado no jogo pelo mod ou pelos testes;
- **IDA**: lido no IDA ou no SDK, sem confirmar em tempo real.

## 1. Rede

| Pergunta | Resposta | Fonte |
|---|---|---|
| O motor tem netcode? | **Não.** Não há replicação, servidor nem modo multiplayer. O online é só placares (OSuite), Steam e Twitch | IDA, `PLANO.md` |
| O que isso obriga | Uma camada de sync própria (ENet, host com autoridade), já feita no mod | jogo |

## 2. Onde a lógica do jogo roda

| Parte | Onde | Endereços | Fonte |
|---|---|---|---|
| Missões | XML de metagame (`<gameslices>`, `<groups>`) + grafo de dependências | `ProgressionTracker::LoadGraph` 0x4AE750, `Update` 0x4C4430, `CompleteSlice` 0x4998D0 | IDA |
| Lógica de cada missão | VM SkookumScript; 2.078 classes decompiladas; 1.691 ligações C++ nomeadas | `sk_bindings_named.tsv`; `TSActor::SkookumObjFromSimObj` 0x510480 | IDA + jogo (o fantoche usa) |
| Começo e fim de missão | Camadas de cena e streaming da missão | `GameSlice::SetupSceneLayers` 0x4BDF80, `CleanupSceneLayers` 0x497270, `GameSliceStreamer::Update` 0x4C4070 | IDA |
| Checkpoint e reinício | `restorelocationmarker` no XML | `RestorePlayerLocation` 0x4B7BB0, `RestoreVehicle` 0x4B7F40 | IDA |
| IA (decisão) | ActionTree de IA por personagem | `InitActionTree` 0x3668E0, update 0x377CC0, alvo `UpdateCurrentAttackTarget` 0x3947C0 | IDA |
| IA (percepção) | Estímulos (116 tipos) | `StimulusReceiverComponent::CanPerceive` 0x34BDF0 | IDA |
| Quem ataca quem | Vagas de ataque, na tela e fora dela | `MakeAttackRequest` 0x36D1E0, `SortAttackSlots` 0x3882C0 | IDA |
| Pedestres | `PedSpawnManager`, liga/desliga ambiente | instância 0x23DC610, helper 0x413870, flag 0x207AE69 | jogo |
| Polícia e "heat" | `CopSystem` (26 tipos de crime) | ver `ia.md` A6 | IDA |
| Combate corpo a corpo | ActionTree do atacante → `HandleHitReaction` | 0x534680 (hook do mod) | jogo |
| Tiros | `BulletManager::FireBullet` 0x464C50, `ApplyDamage` 0x456DF0 | | IDA |
| Carros do jogador | Havok Vehicle Kit; `HumanDriverComponent::Update` 0x691180 | | IDA |
| Trânsito | `WheeledVehicleManager::Update` 0x65FC10 (gera em volta do jogador) | | IDA |
| Portas | `DoorComponent` (lista 0x2083528), `SetOpen` 0x48A150, `ActionController::Play` 0x26FFF0 | | jogo |

### O que é só do cliente (cada jogo roda o seu e o coop precisa espelhar)
- Interface, menus e mapa. Hoje o menu e o mapa não pausam (jogo).
- Câmera: `UFG::Director` 0x2173DF0, câmeras de script e de animação (`ScriptCameraComponent`, `AnimatedCameraComponent`) (IDA).
- Cutscenes: animações NIS em `AnimationNIS.big`, câmera animada. **Ainda não estudadas**: é o maior buraco para a campanha.
- Diálogos e celular: `PDATriggerTracker` (IDA). Ainda não estudados.

## 3. Save e carregamento

| Pergunta | Resposta | Fonte |
|---|---|---|
| Quem salva | `GameSaveLoad`, uma máquina de estados (LOAD, SAVE…); o conteúdo é um `GameSnapshot` (0x10F8 bytes, centenas de campos com nome nos enums do SDK) | IDA |
| Formato | Cabeçalho de 52 bytes `TC01`, versão 6.1; sem criptografia no caminho lido | IDA; leitor `sdsave.py` |
| Autosave | Disparado pelos checkpoints do XML (`SaveAutoGameSlot` 0x4B8330) | IDA |
| Como o mundo carrega | Por regiões e níveis de detalhe. O `SectionChooser` escolhe as seções pelos "pontos de vista" (`AddPOV` 0x230470: jogador, câmera, previsão) | IDA |
| Tela de carregamento | `LoadScreen_Begin` 0x4102A0 / `End` 0x410650 | jogo (o mod usa) |
| Como um amigo entraria no meio | Ainda não decidido. Caminho provável: o host manda o snapshot de progressão (`GameSnapshot`) e o convidado carrega a mesma fatia de missão. Não foi testado | — |

**Ideia que vem do mapa, não testada:** o mundo só carrega em volta dos pontos de vista do jogo. Longe do host, as
portas, os NPCs e as camadas de missão não existem no host. (A falha "porta … não está carregada aqui" da rodada 9 é
outra coisa: lá os dois estavam juntos e a porta estava na lista do convidado.) Se o host chamar `SectionChooser::AddPOV` com a posição do convidado, o host carregaria o mundo em volta dos dois. É o
próximo ponto a investigar quando os jogadores se separarem.

## 4. Instância única e duas cópias

- O WinMain (0xA40320) cria o mutex `UFG_GameMutex_SD2` e sai com `exit(1)` se ele já existe. O mod troca o
  `CreateMutexA` na IAT antes do WinMain (jogo).
- As cópias se acham pelos mutexes `Local\sdcoop_copia_N`. A 2ª grava `sdcoop_2.log` (jogo).

## 5. Assinaturas deste build

- `docs/assinaturas.tsv`: **59 de 59** endereços fixos do mod têm assinatura de bytes. Cada uma bate em exatamente 1
  lugar do `.text`. Funções usam os primeiros bytes; globais usam uma instrução que os lê por RIP-relativo.
- Os `call`/`jmp`/`jcc` rel32 e os deslocamentos RIP-relativos viram `??`, para a assinatura sobreviver a outro build.
- Ferramenta: `tools/assinaturas.py`, só lê o exe.
  - `gerar` refaz a tabela a partir de `src/*.cpp`.
  - `conferir [exe]` acha cada assinatura e compara com o RVA do código. Num exe novo, mostra quais endereços mudaram.
  - `autoteste` PASSOU: as 59 conferem; um RVA errado em 0x10 e um byte trocado são pegos.
- Hoje o mod só liga as partes com endereço fixo quando o SHA-256 é o conhecido. Para outro exe (Steam), o caminho é
  `conferir` nesse exe e, se tudo achar, usar os endereços resolvidos.

## 6. Buracos que o coop ainda vai precisar fechar

| Buraco | Para qual etapa | Primeiro passo |
|---|---|---|
| Cutscenes (NIS) e câmera de script | Campanha | Achar quem toca a NIS (ligações `Sk_*` de cutscene) e se dá para tocar a mesma no convidado |
| Estado da missão | Campanha | Listar as ligações Sk que mudam o progresso; o host manda os efeitos, não o script inteiro |
| Mundo longe do host | Jogadores separados | Testar `AddPOV` com a posição do convidado |
| Carro do jogador | Etapa 7 | Mandar o transform do `PhysicsWheeledVehicle` e criar o mesmo carro no outro jogo |
| Tiros e armas | Etapa 9 | Hook em `FireBullet` / `ApplyDamage`, como foi feito com `HandleHitReaction` |
| Polícia e heat por jogador | Etapa 9 | Ver se o `CopSystem` aceita um segundo alvo |
| Entrar no meio | Transições | Mandar o `GameSnapshot` do host |
