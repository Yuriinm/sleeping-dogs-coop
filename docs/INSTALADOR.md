# Instalador do Sleeping Dogs Co-op

Um único `.exe` (Inno Setup 6) que acha o jogo, instala o mod, gera os arquivos do jogo que o mod usa e tem desinstalador.

## Como gerar

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1
powershell -ExecutionPolicy Bypass -File instalador\criar_instalador.ps1
```

Saída:
- `build\instalador\SleepingDogsCoop_Instalador_v<versão>.exe`;
- `<mesmo nome>.sha256`, para publicar junto com o link do VirusTotal.

A versão vem de `SDCOOP_VERSION` em `src/common.h`. Precisa do Inno Setup 6: `winget install JRSoftware.InnoSetup`.

## Arquivos

| Arquivo | O que é |
|---|---|
| `instalador/sdcoop.iss` | Script do instalador: telas, detecção do jogo, cópia, backup, firewall, desinstalação |
| `instalador/criar_instalador.ps1` | Lê a versão, desenha as imagens, chama o ISCC e grava o SHA-256 |
| `instalador/imagens.ps1` | Desenha `lateral.bmp` e `pequena.bmp` (arte própria, nada do jogo) em `build\instalador_img` |
| `instalador/depois_de_instalar.txt` | Texto "como jogar", mostrado no fim da instalação |
| `tools/gerador/sdcoop_gerar.cpp` | `sdcoop_gerar.exe`: tira as texturas e fontes do `UI.big` de quem instala |
| `testes/instalador_testes.py` | Testes do gerador e do instalador |

## O que o instalador faz

1. **Acha o jogo na Steam:**
   - lê `SteamPath` no registro;
   - lê todas as bibliotecas em `steamapps\libraryfolders.vdf` (formato novo `"path"` e formato antigo `"1"`);
   - em cada uma, procura `appmanifest_307690.acf` e pega o `installdir`;
   - reservas: `steamapps\common\SleepingDogsDefinitiveEdition` e a chave de desinstalar `Steam App 307690`.
2. **Se não achar,** a tela mostra "✖ Não encontrei o jogo sozinho" e a pessoa escolhe a pasta com **Procurar**. Vale qualquer pasta com `sdhdship.exe` + `UI.bix` + `UI.big`, da Steam ou não.
3. **Exe com hash diferente** do conhecido (`2a33ec78…`): avisa que a versão não foi testada e instala se a pessoa quiser.
4. **Recusa instalar com o jogo aberto.**
5. **Se já houver um `dinput8.dll` de outro mod,** guarda como `dinput8.dll.antes_sdcoop`. Se a pasta já tem `sdcoop.ini` ou `sdcoop_ui`, o dll é do próprio mod e não é guardado.
6. **Copia** `dinput8.dll` e `sdcoop_instalador\sdcoop_gerar.exe`. O desinstalador também fica em `sdcoop_instalador`.
7. **Roda o gerador,** que cria `sdcoop_ui\` (67 texturas) e `sdcoop_fontes\` (3 fontes) a partir do jogo da própria pessoa. O mod não distribui nenhum arquivo do jogo.
8. **Opção marcada:** regra no Firewall do Windows para o `sdhdship.exe`.
9. **No fim:** mostra "como jogar" e oferece abrir o site do Radmin VPN (desmarcado).

O `sdcoop.ini` não vai no instalador: o mod cria esse arquivo sozinho quando abre.

## Desinstalar

Em "Aplicativos" do Windows. O desinstalador:
- apaga o `dinput8.dll`, `sdcoop_ui`, `sdcoop_fontes`, `sdcoop_instalador` e todos os arquivos `sdcoop*` (ini, logs, prints);
- tira a regra do firewall;
- devolve o `dinput8.dll` do outro mod, se havia um.

Os arquivos do jogo ficam intactos.

## Gerador (`sdcoop_gerar.exe`)

- É o porte em C++ de `tools/graficos_do_jogo.py` e `tools/fontes_do_jogo.py`. Não precisa de Python.
- A saída é byte a byte igual à dos scripts.
- O `FontsEnglish` é a entrada `0x119ADA9D` do `UI.big`:
  - chunk `0x442A39D9`;
  - nome em +0x44;
  - tamanho do SWF em +0x68;
  - SWF ("CFX" + zlib) em +0x78.
  - Se o uid não existir, ele procura pelo nome.
- Uso: `sdcoop_gerar.exe <pasta do jogo> <pasta de saída>`. Grava `sdcoop_gerar.log` na pasta de saída.
- Códigos de saída:

| Código | Significado |
|---|---|
| 0 | ok |
| 2 | uso errado |
| 3 | pasta sem `UI.bix`/`UI.big`, ou não é a DE |
| 4 | textura |
| 5 | fonte |
| 6 | erro de escrita (permissão ou disco cheio) |

Se falhar, o mod fica instalado e o instalador avisa com o motivo.

## Testes

```powershell
python -I testes/instalador_testes.py tudo
```

- **gerador:** compara byte a byte com os scripts Python, testa pasta sem jogo e sem argumentos. Mutantes `tinta` e `fonte` (variável `SDCOOP_GERAR_QUEBRA`).
- **instalador:** instala em modo silencioso numa Steam falsa em `teste_copias\instalador`, com `/CURRENTUSER /SDCOOP_STEAM=<pasta>`. Casos cobertos:
  - biblioteca em outra pasta;
  - vdf no formato antigo;
  - reinstalar por cima;
  - desinstalar;
  - fora da Steam com o mod já instalado à mão;
  - pasta sem o jogo.
  - Mutantes compilados com `/DQUEBRA_STEAM` e `/DQUEBRA_BACKUP`.
- **Proteção:** confere que a instalação do dono não foi tocada.

`/SDCOOP_STEAM=<pasta>` é um parâmetro escondido, só para teste: usa a pasta dada como se fosse a da Steam.

## Armadilhas já resolvidas

- **Modo silencioso travado:** o Inno chama o `NextButtonClick` também no modo silencioso. Devolver False ali deixava o instalador parado e invisível. No silencioso, quem recusa a pasta errada é o `PrepareToInstall`, que sai com código 7.
- **Aspas:** `"D:\"` no fim de um argumento escapa a aspa. O instalador passa `"D:\."`.
- **Tela de boas-vindas:** o Inno 6 a esconde por padrão (`DisableWelcomePage=no` liga). A arte lateral só aparece nela.

## O que falta

- **Suporte ao exe da Steam:** hoje só o build `2a33ec78…` tem os endereços fixos.
  - O exe do dono não tem a proteção da Steam (sem seção `.bind`) e é de 14/10/2014.
  - O exe da Steam pode ser igual ou de um patch mais novo.
  - O dono vai instalar o jogo pela Steam para comparar.
  - Ideia pronta: num exe desconhecido, achar os endereços pelas assinaturas de `docs/assinaturas.tsv`.
- **Assinatura digital:** decidido não fazer. A publicação vai com o link do VirusTotal.
- **Versão de instalação manual:** fica para depois.
