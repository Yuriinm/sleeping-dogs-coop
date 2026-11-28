; Instalador do Sleeping Dogs Co-op (Inno Setup 6). Compile com instalador\criar_instalador.ps1.
; Acha o jogo na Steam sozinho (registro + libraryfolders.vdf + appmanifest_307690.acf); se nao achar, a pessoa
; escolhe a pasta. Instala em qualquer pasta que tenha sdhdship.exe + UI.bix + UI.big (Steam ou nao).
; Nao leva arquivo do jogo: o sdcoop_gerar.exe gera as texturas e fontes a partir do jogo de quem instala.
; Parametro escondido para o teste: /SDCOOP_STEAM=<pasta> usa essa pasta como se fosse a da Steam.

#ifndef AppVersao
  #define AppVersao "0.0.0"
#endif
#define Raiz ".."
#define Img "..\build\instalador_img"

[Setup]
AppId={{8E4C2A61-3B7D-4F5E-9C1A-5D2B7E9F0A13}
AppName=Sleeping Dogs Co-op
AppVersion={#AppVersao}
AppVerName=Sleeping Dogs Co-op {#AppVersao}
AppPublisher=Sleeping Dogs Co-op (mod de fã)
VersionInfoVersion={#AppVersao}
DefaultDirName={code:PastaInicial}
DisableDirPage=no
DirExistsWarning=no
AppendDefaultDirName=no
DisableProgramGroupPage=yes
DisableWelcomePage=no
UninstallFilesDir={app}\sdcoop_instalador
UninstallDisplayName=Sleeping Dogs Co-op {#AppVersao}
PrivilegesRequired=admin
PrivilegesRequiredOverridesAllowed=commandline
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#Raiz}\build\instalador
OutputBaseFilename=SleepingDogsCoop_Instalador_v{#AppVersao}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
WizardImageFile={#Img}\lateral.bmp
WizardSmallImageFile={#Img}\pequena.bmp
InfoAfterFile=depois_de_instalar.txt
ShowLanguageDialog=no
CloseApplications=no
SetupLogging=yes

[Languages]
Name: "pt"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Messages]
WelcomeLabel2=Este assistente instala o mod Sleeping Dogs Co-op {#AppVersao} no seu jogo.%n%nO instalador procura o jogo sozinho. Ele não copia arquivos do jogo: as texturas e fontes que o mod usa são geradas a partir do seu próprio jogo.%n%nMod de fã, não oficial.
SelectDirDesc=Onde está o Sleeping Dogs: Definitive Edition?
SelectDirLabel3=Confira a pasta do jogo abaixo. É a pasta que tem o arquivo sdhdship.exe.
SelectDirBrowseLabel=Se a pasta estiver errada, clique em Procurar e escolha a pasta onde está o sdhdship.exe.

[Tasks]
Name: "firewall"; Description: "Liberar o jogo no Firewall do Windows (recomendado para jogar online)"

[Files]
Source: "{#Raiz}\build\dinput8.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Raiz}\build\sdcoop_gerar.exe"; DestDir: "{app}\sdcoop_instalador"; Flags: ignoreversion

[Run]
Filename: "https://www.radmin-vpn.com/"; Description: "Abrir o site do Radmin VPN (para jogar com um amigo pela internet)"; Flags: postinstall shellexec unchecked nowait skipifsilent

[UninstallDelete]
Type: filesandordirs; Name: "{app}\sdcoop_ui"
Type: filesandordirs; Name: "{app}\sdcoop_fontes"
Type: files; Name: "{app}\sdcoop.ini"
Type: files; Name: "{app}\sdcoop_imgui.ini"
Type: files; Name: "{app}\sdcoop*.log"
Type: files; Name: "{app}\sdcoop_crash*.txt"
Type: files; Name: "{app}\sdcoop_lobby.bmp"
Type: files; Name: "{app}\sdcoop_print_*.bmp"
Type: files; Name: "{app}\sdcoop_sync_*.csv"
Type: files; Name: "{app}\sdcoop_instalador\sdcoop_gerar.log"
Type: dirifempty; Name: "{app}\sdcoop_instalador"

[Code]
const
  SteamAppId = '307690';
  ExeJogo = 'sdhdship.exe';
  HashConhecido = '2a33ec787ac6fd4c86fec2b6f778feea881a3f35ea56c680121f53571c0527da';
  RegraFirewall = 'Sleeping Dogs Co-op';
  Backup = 'dinput8.dll.antes_sdcoop';

var
  PastaAchada: String;
  ProcurouSteam: Boolean;
  AvisoPasta: TNewStaticText;

function NaPasta(Pasta, Nome: String): String;
begin
  Result := AddBackslash(Pasta) + Nome;
end;

function PastaDoJogoValida(Pasta: String): Boolean;
begin
  Result := (Trim(Pasta) <> '') and FileExists(NaPasta(Pasta, ExeJogo)) and
            FileExists(NaPasta(Pasta, 'UI.bix')) and FileExists(NaPasta(Pasta, 'UI.big'));
end;

{ Uma linha  "chave"   "valor"  de um .vdf/.acf da Steam. }
function ChaveValorVdf(Linha: String; var Chave, Valor: String): Boolean;
var
  s: String;
  p: Integer;
begin
  Result := False;
  Chave := '';
  Valor := '';
  s := Trim(Linha);
  if (Length(s) < 2) or (s[1] <> '"') then Exit;
  Delete(s, 1, 1);
  p := Pos('"', s);
  if p = 0 then Exit;
  Chave := Copy(s, 1, p - 1);
  Delete(s, 1, p);
  s := Trim(s);
  if (Length(s) < 2) or (s[1] <> '"') then Exit;
  Delete(s, 1, 1);
  p := Pos('"', s);
  if p = 0 then Exit;
  Valor := Copy(s, 1, p - 1);
  StringChangeEx(Valor, '\\', '\', True);
  StringChangeEx(Valor, '/', '\', True);
  Result := True;
end;

function SoDigitos(s: String): Boolean;
var
  i: Integer;
begin
  Result := s <> '';
  for i := 1 to Length(s) do
    if (s[i] < '0') or (s[i] > '9') then Result := False;
end;

procedure AdicionarBiblioteca(var Libs: TArrayOfString; Pasta: String);
var
  i: Integer;
begin
  Pasta := Trim(Pasta);
  StringChangeEx(Pasta, '/', '\', True);
  if Pasta = '' then Exit;
  Pasta := RemoveBackslashUnlessRoot(Pasta);
  for i := 0 to GetArrayLength(Libs) - 1 do
    if CompareText(Libs[i], Pasta) = 0 then Exit;
  SetArrayLength(Libs, GetArrayLength(Libs) + 1);
  Libs[GetArrayLength(Libs) - 1] := Pasta;
end;

function PastaDaSteam(): String;
begin
  Result := ExpandConstant('{param:SDCOOP_STEAM|}');
  if Result <> '' then Exit;
  if not RegQueryStringValue(HKCU, 'Software\Valve\Steam', 'SteamPath', Result) then
    if not RegQueryStringValue(HKLM32, 'SOFTWARE\Valve\Steam', 'InstallPath', Result) then
      if not RegQueryStringValue(HKLM64, 'SOFTWARE\Valve\Steam', 'InstallPath', Result) then
        Result := '';
end;

function BibliotecasSteam(): TArrayOfString;
var
  Steam, Chave, Valor: String;
  Linhas: TArrayOfString;
  i: Integer;
begin
  SetArrayLength(Result, 0);
  Steam := PastaDaSteam();
  AdicionarBiblioteca(Result, Steam);
  if Steam = '' then Exit;
#ifdef QUEBRA_STEAM
  Exit; { mutante do teste: ignora as outras bibliotecas da Steam }
#endif
  if LoadStringsFromFile(NaPasta(Steam, 'steamapps\libraryfolders.vdf'), Linhas) then
    for i := 0 to GetArrayLength(Linhas) - 1 do
      if ChaveValorVdf(Linhas[i], Chave, Valor) then
        { formato novo: "path" "D:\\SteamLibrary"; formato antigo: "1" "D:\\SteamLibrary" }
        if (CompareText(Chave, 'path') = 0) or (SoDigitos(Chave) and (Pos(':\', Valor) = 2)) then
          AdicionarBiblioteca(Result, Valor);
end;

function AcharNaSteam(): String;
var
  Libs, Linhas: TArrayOfString;
  i, j: Integer;
  Dir, Chave, Valor, Loc, ChaveDesinst: String;
begin
  Result := '';
  Libs := BibliotecasSteam();
  for i := 0 to GetArrayLength(Libs) - 1 do begin
    Dir := '';
    if LoadStringsFromFile(NaPasta(Libs[i], 'steamapps\appmanifest_' + SteamAppId + '.acf'), Linhas) then
      for j := 0 to GetArrayLength(Linhas) - 1 do
        if ChaveValorVdf(Linhas[j], Chave, Valor) then
          if CompareText(Chave, 'installdir') = 0 then Dir := Valor;
    if Dir <> '' then begin
      Loc := NaPasta(Libs[i], 'steamapps\common\' + Dir);
      if PastaDoJogoValida(Loc) then begin
        Result := Loc;
        Exit;
      end;
    end;
    Loc := NaPasta(Libs[i], 'steamapps\common\SleepingDogsDefinitiveEdition');
    if PastaDoJogoValida(Loc) then begin
      Result := Loc;
      Exit;
    end;
  end;
  if ExpandConstant('{param:SDCOOP_STEAM|}') <> '' then Exit;
  ChaveDesinst := 'SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App ' + SteamAppId;
  if RegQueryStringValue(HKLM64, ChaveDesinst, 'InstallLocation', Loc) then
    if PastaDoJogoValida(Loc) then Result := Loc;
  if Result = '' then
    if RegQueryStringValue(HKLM32, ChaveDesinst, 'InstallLocation', Loc) then
      if PastaDoJogoValida(Loc) then Result := Loc;
end;

function PastaInicial(Param: String): String;
begin
  if not ProcurouSteam then begin
    PastaAchada := AcharNaSteam();
    ProcurouSteam := True;
    if PastaAchada <> '' then Log('Jogo achado na Steam: ' + PastaAchada)
    else Log('Jogo nao achado na Steam');
  end;
  if PastaAchada <> '' then Result := PastaAchada
  else Result := ExpandConstant('{commonpf32}\Steam\steamapps\common\SleepingDogsDefinitiveEdition');
end;

function JogoAberto(): Boolean;
var
  Loc, Svc, Lista: Variant;
begin
  Result := False;
  try
    Loc := CreateOleObject('WbemScripting.SWbemLocator');
    Svc := Loc.ConnectServer('.', 'root\CIMV2');
    Lista := Svc.ExecQuery('SELECT ProcessId FROM Win32_Process WHERE Name = ''' + ExeJogo + '''');
    Result := Lista.Count > 0;
  except
    Log('Nao consegui ver se o jogo esta aberto: ' + GetExceptionMessage);
  end;
end;

function HashDoExe(Pasta: String): String;
begin
  Result := '';
  try
    Result := Lowercase(GetSHA256OfFile(NaPasta(Pasta, ExeJogo)));
  except
    Log('Nao consegui ler o hash do exe: ' + GetExceptionMessage);
  end;
end;

{ ---------------------------------------------------------------- pagina da pasta }
procedure AtualizarAviso();
begin
  if AvisoPasta = nil then Exit;
  if PastaDoJogoValida(WizardDirValue) then begin
    if (PastaAchada <> '') and (CompareText(RemoveBackslashUnlessRoot(WizardDirValue), RemoveBackslashUnlessRoot(PastaAchada)) = 0) then
      AvisoPasta.Caption := '✔ Jogo encontrado na Steam.'
    else
      AvisoPasta.Caption := '✔ Jogo encontrado nesta pasta.';
    AvisoPasta.Font.Color := $00207A20;
  end else begin
    if PastaAchada = '' then
      AvisoPasta.Caption := '✖ Não encontrei o jogo sozinho. Clique em Procurar e escolha a pasta onde está o sdhdship.exe.'
    else
      AvisoPasta.Caption := '✖ Esta pasta não tem o sdhdship.exe. Escolha a pasta do jogo.';
    AvisoPasta.Font.Color := $002020C0;
  end;
end;

procedure DirMudou(Sender: TObject);
begin
  AtualizarAviso();
end;

procedure InitializeWizard();
begin
  AvisoPasta := TNewStaticText.Create(WizardForm);
  AvisoPasta.Parent := WizardForm.SelectDirPage;
  AvisoPasta.Left := WizardForm.DirEdit.Left;
  AvisoPasta.Top := WizardForm.DirEdit.Top + WizardForm.DirEdit.Height + ScaleY(14);
  AvisoPasta.Width := WizardForm.SelectDirPage.ClientWidth - AvisoPasta.Left;
  AvisoPasta.AutoSize := False;
  AvisoPasta.WordWrap := True;
  AvisoPasta.Height := ScaleY(40);
  AvisoPasta.Font.Style := [fsBold];
  WizardForm.DirEdit.OnChange := @DirMudou;
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpSelectDir then AtualizarAviso();
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Hash: String;
begin
  Result := True;
  { em modo silencioso nao da para voltar a pagina: quem recusa a pasta errada e o PrepareToInstall }
  if (CurPageID <> wpSelectDir) or WizardSilent then Exit;
  if not PastaDoJogoValida(WizardDirValue) then begin
    MsgBox('Esta pasta não é a do Sleeping Dogs: Definitive Edition.' + #13#10#13#10 +
           'Escolha a pasta que tem o sdhdship.exe (e os arquivos UI.bix e UI.big).', mbError, MB_OK);
    Result := False;
    Exit;
  end;
  Hash := HashDoExe(WizardDirValue);
  Log('SHA-256 do exe: ' + Hash);
  if (Hash <> HashConhecido) and not WizardSilent then
    Result := MsgBox('Esta versão do jogo ainda não foi testada com o mod.' + #13#10#13#10 +
                     'O mod vai ser instalado, mas o co-op pode não funcionar direito nela.' + #13#10#13#10 +
                     'Instalar mesmo assim?', mbConfirmation, MB_YESNO) = IDYES;
end;

{ ---------------------------------------------------------------- instalacao }
function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if not PastaDoJogoValida(ExpandConstant('{app}')) then
    Result := 'A pasta escolhida não é a do Sleeping Dogs: Definitive Edition (falta o sdhdship.exe, o UI.bix ou o UI.big).'
  else if JogoAberto() then
    Result := 'Feche o Sleeping Dogs antes de instalar o mod e tente de novo.';
end;

function ArgumentoPasta(Pasta: String): String;
begin
  { "D:\" vira "D:\." para a barra nao escapar a aspa no fim }
  if (Length(Pasta) > 0) and (Pasta[Length(Pasta)] = '\') then Pasta := Pasta + '.';
  Result := '"' + Pasta + '"';
end;

function ModJaInstalado(App: String): Boolean;
begin
  { o dinput8.dll que esta la e do proprio mod (instalado antes por este instalador ou a mao) }
  Result := DirExists(NaPasta(App, 'sdcoop_instalador')) or DirExists(NaPasta(App, 'sdcoop_ui')) or
            FileExists(NaPasta(App, 'sdcoop.ini'));
end;

procedure GuardarDllDeOutroMod();
var
  App: String;
begin
  App := ExpandConstant('{app}');
#ifdef QUEBRA_BACKUP
  Exit; { mutante do teste: nao guarda o dinput8.dll de outro mod }
#endif
  if FileExists(NaPasta(App, 'dinput8.dll')) and not FileExists(NaPasta(App, Backup)) and not ModJaInstalado(App) then begin
    if RenameFile(NaPasta(App, 'dinput8.dll'), NaPasta(App, Backup)) then
      Log('dinput8.dll de outro mod guardado como ' + Backup)
    else
      Log('Nao consegui guardar o dinput8.dll que ja existia');
  end;
end;

procedure GerarArquivosDoJogo();
var
  App, Msg: String;
  Codigo: Integer;
begin
  App := ExpandConstant('{app}');
  WizardForm.StatusLabel.Caption := 'Gerando as texturas e fontes a partir do seu jogo...';
  WizardForm.ProgressGauge.Style := npbstMarquee;
  try
    if not Exec(NaPasta(App, 'sdcoop_instalador\sdcoop_gerar.exe'), ArgumentoPasta(App) + ' ' + ArgumentoPasta(App),
                App, SW_HIDE, ewWaitUntilTerminated, Codigo) then
      Codigo := -1;
  finally
    WizardForm.ProgressGauge.Style := npbstNormal;
  end;
  Log('sdcoop_gerar terminou com ' + IntToStr(Codigo));
  if Codigo <> 0 then begin
    case Codigo of
      3: Msg := 'a pasta não tem o UI.bix/UI.big da Definitive Edition';
      4: Msg := 'não achei as texturas no UI.big (versão diferente do jogo?)';
      5: Msg := 'não consegui ler as fontes do jogo';
      6: Msg := 'não consegui gravar na pasta do jogo (permissão ou disco cheio)';
    else
      Msg := 'erro ' + IntToStr(Codigo);
    end;
    if not WizardSilent then
      MsgBox('O mod foi instalado, mas não consegui gerar as texturas e fontes do jogo (' + Msg + ').' + #13#10#13#10 +
             'O co-op funciona, mas partes do visual do menu podem faltar. Detalhes no arquivo sdcoop_gerar.log, na pasta do jogo.',
             mbError, MB_OK);
  end;
end;

procedure LiberarFirewall();
var
  App: String;
  Codigo: Integer;
begin
  App := ExpandConstant('{app}');
  Exec(ExpandConstant('{sys}\netsh.exe'), 'advfirewall firewall delete rule name="' + RegraFirewall + '"', '', SW_HIDE, ewWaitUntilTerminated, Codigo);
  Exec(ExpandConstant('{sys}\netsh.exe'), 'advfirewall firewall add rule name="' + RegraFirewall + '" dir=in action=allow enable=yes profile=any program="' +
       NaPasta(App, ExeJogo) + '"', '', SW_HIDE, ewWaitUntilTerminated, Codigo);
  Log('Firewall: netsh terminou com ' + IntToStr(Codigo));
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then
    GuardarDllDeOutroMod()
  else if CurStep = ssPostInstall then begin
    GerarArquivosDoJogo();
    if WizardIsTaskSelected('firewall') then LiberarFirewall();
  end;
end;

{ ---------------------------------------------------------------- desinstalacao }
function InitializeUninstall(): Boolean;
begin
  Result := True;
  if JogoAberto() then begin
    if not UninstallSilent then
      MsgBox('Feche o Sleeping Dogs antes de desinstalar o mod.', mbError, MB_OK);
    Result := False;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  App: String;
  Codigo: Integer;
begin
  App := ExpandConstant('{app}');
  if CurUninstallStep = usUninstall then
    Exec(ExpandConstant('{sys}\netsh.exe'), 'advfirewall firewall delete rule name="' + RegraFirewall + '"', '', SW_HIDE, ewWaitUntilTerminated, Codigo)
  else if CurUninstallStep = usPostUninstall then
    if FileExists(NaPasta(App, Backup)) and not FileExists(NaPasta(App, 'dinput8.dll')) then
      RenameFile(NaPasta(App, Backup), NaPasta(App, 'dinput8.dll'));
end;
