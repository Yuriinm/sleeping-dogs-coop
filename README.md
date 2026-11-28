# Sleeping Dogs Co-op

Mod que está sendo feito para jogar a **campanha de Sleeping Dogs: Definitive Edition em co-op**, com um amigo, pela internet (Radmin VPN ou qualquer rede em que um PC enxergue o IP do outro).

> **Projeto em andamento.** Ainda **não dá para jogar a campanha em co-op**. Hoje o mod já conecta dois jogos, mostra o amigo andando e lutando no seu jogo e tem um menu co-op próprio. A história (missões, cutscenes) ainda não foi feita. Veja o estado completo abaixo.

<p align="center"><img src="media/pausa_portas.gif" alt="Menu da pausa com o efeito de porta" width="420"></p>

## Feito com o Claude Code

Este mod está sendo feito **inteiramente com a ajuda do [Claude Code](https://claude.com/claude-code)**, o assistente de programação da Anthropic. O autor descreve o que quer e testa no jogo. O Claude faz o resto:
- a engenharia reversa do jogo;
- o código em C++;
- os testes automáticos;
- o instalador;
- a documentação.

## Estado do projeto (versão 0.6.0, novembro de 2026)

Total até a "campanha co-op jogável": **cerca de 20%**.

| # | Parte | O que já funciona | O que falta | % |
|---|---|---|---|---|
| 1 | Entrar no jogo | o mod é um `dinput8.dll` que o jogo carrega sozinho; console próprio (F8) | nada | 100% |
| 2 | Rede | conexão por IP (ENet), Radmin VPN, aviso de versão diferente | teste em 2 PCs; hoje só 2 jogadores | 75% |
| 3 | Ver o amigo | o amigo aparece no seu jogo e anda, corre, pula e luta (116 ossos de animação pela rede) | roupa completa; o amigo dentro de carros | 80% |
| 4 | Mundo igual | o host manda os pedestres perto dos dois | trânsito, polícia, hora do dia e clima | 50% |
| 5 | Interações | portas; golpes nos dois sentidos | tiros, itens, morte do jogador, XP | ~30% |
| 6 | História | nada ainda | missões, diálogos, celular, cutscenes | 0% |
| 7 | Transições | o amigo volta depois de uma tela de carregamento | save só no host, teleporte junto, entrar no meio | 15% |
| 8 | Testes | duas cópias do jogo controladas por testes automáticos; cada correção tem um teste que falha sem ela | rede ruim; 2 PCs | 70% |
| 9 | Instalador | instalador `.exe` que acha o jogo na Steam e gera os arquivos visuais a partir do seu jogo | suporte ao exe da versão Steam | 80% |

### Pronto recentemente (menu co-op, 27/11)
- **Tela CO-OP MODE** dentro do menu principal do jogo: abas LOBBY / OPTIONS / INVITE FRIENDS / FRIEND LIST, lista de jogadores com ping, READY e START GAME, e o host escolhe o save.
- **Placar no TAB** com nome, ping e status dos jogadores.
- **Menu da pausa** com outra cara:
  - fênix em tinta atrás da lista;
  - degradê escuro;
  - cada opção é uma "porta" entreaberta que fica reta quando o mouse passa por cima (vídeo abaixo).
- **Instalador** com Inno Setup.

Detalhes item por item: [`docs/PROGRESSO.md`](docs/PROGRESSO.md). O que falta, explicado: [`docs/O_QUE_FALTA.md`](docs/O_QUE_FALTA.md).

## Fotos e vídeos

| | |
|---|---|
| ![Lobby co-op](docs/prints/menu_coop_lobby.png) | ![Placar do TAB](docs/prints/placar_tab.png) |
| ![Tela co-op do host](docs/prints/mock_tela_coop_host.png) | ![Tela co-op do convidado](docs/prints/mock_tela_coop_convidado.png) |
| ![Fênix na pausa](docs/prints/mock_pausa_fenix.png) | ![Instalador](docs/prints/instalador_telas.png) |

Vídeos (clique para baixar ou assistir):
- [`media/pausa_portas.mp4`](media/pausa_portas.mp4): o efeito de porta no menu da pausa, com o mouse de verdade.
- [`media/pausa_portas_comparacao.mp4`](media/pausa_portas_comparacao.mp4): os dois lados de giro que foram testados (ficou o da direita).

As imagens mostram o jogo rodando com o mod. Algumas são prévias (mockups) feitas antes de a tela existir no jogo.

## Como instalar (para testar)

**Precisa de:**
- Sleeping Dogs: **Definitive Edition** original no PC. A versão antiga (sem "Definitive") não é suportada.
- Windows 10 ou 11.

> **Atenção:** hoje o mod só reconhece um build específico do `sdhdship.exe` (SHA-256 `2a33ec78…0527da`). O suporte ao exe atual da Steam está sendo feito. Com outro exe, o instalador avisa.

**Passos:**
1. Baixe o instalador na página de [Releases](../../releases).
2. Rode o instalador. Ele acha o jogo na Steam sozinho; se não achar, você escolhe a pasta.
3. Abra o jogo. **F8** abre o console do mod.

O instalador **não tem assinatura digital** (por isso o Windows pode avisar).

> 🛡️ **VirusTotal:** em breve vou colocar aqui e no release o link da análise do instalador no VirusTotal, para todo mundo ficar mais tranquilo. Se você preferir esperar o link, ou não quiser baixar, tudo bem: o código está todo aqui no repositório para quem quiser olhar.

**Desinstalar:** pelo "Aplicativos" do Windows. Os arquivos do jogo ficam intactos.

### Jogar com um amigo (Radmin VPN)
- Os dois entram na mesma rede do Radmin VPN.
- Um hospeda pelo menu CO-OP MODE e passa o IP do Radmin (26.x.x.x).
- O outro entra pela FRIEND LIST ou por JOIN BY IP.
- Na primeira vez, libere o `sdhdship.exe` no Firewall do Windows (o instalador oferece fazer isso).

## O que este repositório tem e o que não tem

**Tem:**
- o código do mod (`src/`, C++);
- os testes (`testes/`);
- as ferramentas (`tools/`);
- o script do instalador (`instalador/`);
- a documentação (`docs/`).

**Não tem e nunca vai ter:**
- nenhum arquivo do jogo: nem texturas, nem fontes, nem o exe, nem saves;
- nenhum código do jogo, descompilado ou não.

O diário técnico da engenharia reversa (`MODLOG.md`, citado em comentários do código) fica privado.

As texturas e fontes do jogo que o menu usa são **geradas no seu PC**, a partir da sua própria cópia, pelo `sdcoop_gerar.exe` que o instalador roda.

## Compilar o código

Precisa do Visual Studio 2022 (C++), Python 3.12 e Inno Setup 6. As bibliotecas MinHook, Dear ImGui e ENet não vêm junto. Clone cada uma na pasta `third_party/`, no commit indicado em [`third_party/VERSOES.txt`](third_party/VERSOES.txt). Depois:

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
powershell -ExecutionPolicy Bypass -File instalador\criar_instalador.ps1
python -I testes/sdcoop_testes.py autoteste
```

- Mais sobre o instalador: [`docs/INSTALADOR.md`](docs/INSTALADOR.md).
- Como testar sozinho com duas cópias do jogo: [`docs/TESTE_SOZINHO.md`](docs/TESTE_SOZINHO.md).
- Mapa técnico do co-op: [`docs/MAPA_COOP.md`](docs/MAPA_COOP.md).

## Aviso

Projeto de fã, sem ligação com a Square Enix nem com a United Front Games. Sleeping Dogs é marca dos seus donos. Para usar o mod, você precisa ter o jogo original.

---

### English summary

Work-in-progress mod to play the **Sleeping Dogs: Definitive Edition campaign in co-op**.
- **Works today:** two games connect, each player sees the other moving and fighting, and there is an in-game co-op menu, a TAB scoreboard and a restyled pause menu.
- **Not done yet:** story missions. The project is about 20% of the way to a playable co-op campaign.
- **How it is made:** built entirely with the help of **Claude Code**.
- **Files:** no game files or game code are distributed. The game assets the mod uses are generated from your own copy.
