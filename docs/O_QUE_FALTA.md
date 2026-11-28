# O que falta implementar (revisão pelos 9 passos do coop-build-from-zero, 2026-11-25)

Base: o código em `src/` (v0.4.0, ~5.300 linhas), `docs/ETAPAS.md`, `local/TRIAGEM.md` e o playbook do coop-anything
(`how-coop-mods-work.md`, `shipping-to-players.md`). "Novo" = não estava em nenhuma lista nossa até agora.

## Resumo por passo

| # | Passo | Já tem | Falta implementar | % |
|---|---|---|---|---|
| 1 | Ponto de entrada | DLL `dinput8` + MinHook + console ImGui | nada | 100% |
| 2 | Rede | ENet, IP direto, Radmin, aviso de versão/exe diferente | teste em 2 PCs; recusar a conexão quando a versão do mod é diferente (hoje só avisa); hoje só cabe **1 convidado** (2 jogadores) | 75% |
| 3 | Segundo jogador visível | fantoche com 116 ossos, interpolação, volta após carregamento | roupa completa (10 de 16 modelos); carro do fantoche (hoje "senta no ar"); **novo:** marcador do amigo no mapa/tela (não existe) | 80% |
| 4 | Autoridade | host manda nos NPCs a pé; pedestres do convidado desligados | trânsito e carros; polícia; roupa dos NPCs; mundo longe do host (`AddPOV`); **novo:** hora do dia e clima iguais (nada sincroniza isso hoje) | 50% |
| 5 | Interações | portas; golpes nos dois sentidos (só em teste automático) | objetos (geladeira); **novo:** pegar itens (armas no chão, dinheiro, kits); tiros (`FireBullet`/`ApplyDamage`); **novo:** morte e volta do jogador; **novo:** quem ganha XP/pontos quando o convidado mata um NPC | 40% |
| 6 | História | nada (base: decompilador SkookumScript) | missões, flags, diálogos, celular, cutscenes; decidir o que é compartilhado e o que é de cada um | 0% |
| 7 | Transições | fantoche volta após tela de carregamento | save só no host (convidado não salva); levar o amigo junto em teleporte/carregamento; entrar no meio (snapshot); reconectar sem reiniciar | 15% |
| 8 | Testes com jogos reais | 2 cópias, ponte, mutantes, crash logger | rede ruim (chaos box); 2 PCs; suíte ainda falha às vezes (parado a pedido) | 70% |
| 9 | Distribuição | `install.ps1` / `uninstall.ps1` | **refazer**: hoje o caminho do jogo é fixo do seu PC, não confere o SHA-256 do exe e são 2 scripts soltos. Precisa ser 1 arquivo `.bat` que acha o jogo, confere o exe, instala/atualiza/desinstala, faz backup e mostra "como hospedar / como entrar" | 25% |

**Total até "campanha coop jogável": cerca de 20%** (igual à triagem; os itens novos aumentam o que falta).

## Itens novos, explicados

1. **Hora do dia e clima.** Cada jogo roda o próprio relógio. Um jogador pode estar de dia e o outro de noite, ou
   um com chuva e o outro sem. O jogo tem o `TimeOfDayManager` (notas de pesquisa fora do repositório).
   O host mandaria a hora e o clima de tempos em tempos. Dificuldade: baixa/média. Muda muito a sensação de "mesmo mundo".
2. **Morte do jogador.** Hoje nada trata isso. Se um jogador morre, o jogo dele faz o que faria sozinho (tela de
   carregamento, hospital ou recomeço de missão), e o outro não sabe. Precisa decidir: o morto volta perto do amigo?
   Dificuldade: média.
3. **Marcador do amigo.** Nos mods coop conhecidos (Nitrox, Skyrim Together) há um ícone ou nome do outro jogador. Sem
   isso, numa cidade grande vocês se perdem. Dificuldade: média (ícone no mapa) ou baixa (nome flutuando).
4. **Pegar itens.** Uma arma no chão ou dinheiro pode ser pego pelos dois (duplica) ou sumir só num jogo. O host
   decide quem pegou. Dificuldade: média.
5. **XP e pontos de rosto.** Quando o convidado derruba um NPC, o golpe é aplicado no jogo do host, e quem roda a
   lógica de morte é o host. Pela regra do playbook ("copiar resultados, não eventos"), precisamos ver quem ganha
   a recompensa e não deixar contar duas vezes. Dificuldade: média (precisa de RE).
6. **Recusar versão diferente.** Hoje dois mods de versões diferentes conectam e só aparece um aviso no log. Isso
   gera bugs estranhos. Melhor recusar com uma mensagem clara. Dificuldade: muito baixa.
7. **Mais de 2 jogadores.** O host aceita 1 convidado (`enet_host_create(..., 1, ...)` em `src/net.cpp`). Para 4,
   os pacotes precisam dizer de qual jogador vêm e o fantoche vira uma lista. Dificuldade: média. Melhor depois do teste em 2 PCs.

## Feito na v0.4.1 (2026-11-25)
- Versão diferente do mod: recusada, com o motivo na tela (item 6).
- Hora do dia e clima iguais: o host manda, o convidado copia (item 1).
- Nome do amigo flutuando em cima dele, com a distância; na borda da tela quando ele está fora de vista (item 3).

## Feito na v0.4.2 (2026-11-25)
- Rede ruim simulada dentro do mod (F8 ou `caos`), com perfis do coop-anything; teste `queda` e `rodar --rede <perfil>`.
- Corrigido: uma queda de internet de ~6 s derrubava a conexão (tempo limite do ENet agora 15-30 s).

## Feito na v0.5.0 (2026-11-25): Player 2 igual ao host
- Os jogadores podem se separar: longe (90 m) cada jogo simula os NPCs em volta do próprio jogador; perto (60 m) o host volta a mandar.
- NPCs animam todo quadro mesmo longe da câmera do host (antes deslizavam); NPC em carro não aparece mais sentado no ar.
- Roupa dos NPCs igual nos dois jogos (etapa 6).
- Fantoche com a facção do jogador e golpe do convidado avisa a IA dos NPCs (falta confirmar no jogo).
- Corpo do NPC: ragdoll local solto no boneco e detector de corpo esticado (teste `morte_npc` passa; falta ver no jogo).
- Ainda não: carros e trânsito (etapas 7 e 8), polícia, XP/pontos de rosto.

## Ordem sugerida

1. Coisas rápidas que já ajudam a jogar: recusar versão diferente, hora/clima, nome do amigo flutuando.
2. Teste em 2 PCs pelo Radmin (precisa do amigo) e uma rodada com rede ruim.
3. Instalador de 1 arquivo (para o amigo conseguir instalar sozinho).
4. Morte do jogador e pegar itens.
5. Carros, trânsito e polícia (etapas 7 e 8).
6. Inimigos com armas (etapa 9), depois campanha (etapa 10).
