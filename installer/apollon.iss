; Instalator apollona (M10.3) dla bieżącego użytkownika, bez uprawnień administratora.
;
; Kompiluje go tools/make_installer.py: podaje /DGenerated=<plik>, w którym są wersja, ścieżki
; i nazwy (dist\installer\version.iss). Wariant próbny (tools/test_installer.ps1) to ten sam
; skrypt z innymi nazwami, więc próba usuwania danych nie dotyka prawdziwych danych.
; Pełna lista kroków: docs/RELEASE.md. Sprawdzone na Inno Setup 7.1.1.

#if Ver < EncodeVer(6, 7, 0)
  #error Potrzebny Inno Setup 6.7 albo nowszy
#endif
#ifndef Generated
  #error Uruchom tools/make_installer.py (brak /DGenerated)
#endif
#include Generated

; Nazwy wydania. AppId jest stały na zawsze: po nim Windows poznaje aktualizację.
#ifndef TestVariant
  #define AppGuid "A00A102D-295F-4BF4-BD0B-9D8F76021ECE"
  #define AppTitle "apollon"
  ; Katalogi danych: %APPDATA%\<DataName> i %LOCALAPPDATA%\<DataName>.
  #define DataName "apollon"
  ; = APOLLON_APP_ID (client-gtk/app.h)
  #define AppModelId "io.github.sp3c_trum.Apollon"
  ; Początek nazw wpisów w Menedżerze poświadczeń (daemon/keys.h).
  #define CredentialPrefix "apollon/"
  ; Skojarzenia: ProgId „apollon.flac”… i klucz Applications (nazwa pliku programu).
  #define ProgIdPrefix "apollon"
  #define AppExeKey "apollon.exe"
  #define CtlArgs ""
#endif
#define Repo "https://github.com/sp3c-trum/apollon"

[Setup]
AppId={{{#AppGuid}}
AppName={#AppTitle}
AppVersion={#AppVersion}
AppVerName={#AppTitle} {#AppVersion}
AppPublisher=Mikołaj Koper
AppPublisherURL={#Repo}
AppSupportURL={#Repo}/issues
AppUpdatesURL={#Repo}/releases
VersionInfoVersion={#AppVersion}
DefaultDirName={localappdata}\Programs\{#AppTitle}
PrivilegesRequired=lowest
; Fonty użytkownika są od Windows 10 1803; 1809 to najstarsza wersja z obsługą GTK 4.
MinVersion=10.0.17763
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableProgramGroupPage=yes
LicenseFile={#LicenseFile}
SetupIconFile={#Dist}\bin\apollon.ico
UninstallDisplayIcon={app}\bin\apollon.exe
UninstallDisplayName={#AppTitle}
WizardStyle=modern
ShowLanguageDialog=auto
LanguageDetectionMethod=uilanguage
CloseApplications=yes
; „Otwórz za pomocą”: po zmianach w rejestrze Eksplorator czyta skojarzenia od nowa.
ChangesAssociations=yes
RestartApplications=no
; Blokada dowiązań przeszłaby na apollona uruchomionego z ostatniej strony i nie otworzyłby
; muzyki w folderach podpiętych dowiązaniem. Bez uprawnień administratora nic nie chroni.
RedirectionGuard=no
OutputDir={#OutputDir}
OutputBaseFilename={#OutputName}
Compression={#Method}
SolidCompression=yes
#ifdef Sign
; Podpisuje instalator i deinstalator; polecenie podaje make_installer.py (SIGN_COMMAND).
SignTool=apollon
#endif

[Languages]
; Pierwszy jest zapasowy: system w innym języku dostaje angielski, jak sam apollon.
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "pl"; MessagesFile: "compiler:Languages\Polish.isl"

[CustomMessages]
en.DeleteData=Do you also want to delete your data (library, playlists, liked songs, listening history, settings, themes)?%n%nYour music files and the .lrc files next to them stay untouched either way.
pl.DeleteData=Usunąć także Twoje dane (bibliotekę, playlisty, polubione, historię słuchania, ustawienia, motywy)?%n%nPliki z muzyką i pliki .lrc obok nich zostają w każdym przypadku.
en.DataLeft=Some of your data could not be deleted because it is in use. You can delete these folders yourself:%n%n%1
pl.DataLeft=Części danych nie udało się usunąć, bo są używane. Możesz usunąć te foldery samodzielnie:%n%n%1
en.StillRunning=apollon is still running. Close it and try again.
pl.StillRunning=apollon nadal działa. Zamknij go i spróbuj ponownie.
en.Closing=Closing apollon...
pl.Closing=Zamykanie apollona...

en.FileFlac=FLAC audio
pl.FileFlac=Muzyka FLAC
en.FileMp3=MP3 audio
pl.FileMp3=Muzyka MP3
en.FileM3u=Playlist
pl.FileM3u=Playlista
en.OpenWith=Add apollon to the "Open with" menu for .flac, .mp3, .m3u and .m3u8 files
pl.OpenWith=Dodaj apollona do „Otwórz za pomocą” dla plików .flac, .mp3, .m3u i .m3u8

[Tasks]
Name: "openwith"; Description: "{cm:OpenWith}"
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked

[Files]
; Cała paczka i nic poza nią (pilnuje tego tools/check_installer.py).
Source: "{#Dist}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
; Inter dla użytkownika, tylko gdy go nie ma. Pominięte pliki nie trafiają do dziennika
; deinstalatora, więc cudzego Inter deinstalator nie usunie.
Source: "{#Dist}\share\apollon\fonts\Inter-Regular.ttf"; DestDir: "{userfonts}"; FontInstall: "Inter Regular"; Check: InstallInter; Flags: onlyifdoesntexist
Source: "{#Dist}\share\apollon\fonts\Inter-SemiBold.ttf"; DestDir: "{userfonts}"; FontInstall: "Inter SemiBold"; Check: InstallInter; Flags: onlyifdoesntexist
Source: "{#Dist}\share\apollon\fonts\Inter-Bold.ttf"; DestDir: "{userfonts}"; FontInstall: "Inter Bold"; Check: InstallInter; Flags: onlyifdoesntexist

[Icons]
; AppUserModelID ten sam co w programie: przypięta ikona i okno to jedna pozycja na pasku,
; a powiadomienia mają nazwę i ikonę ze skrótu.
Name: "{autoprograms}\{#AppTitle}"; Filename: "{app}\bin\apollon.exe"; WorkingDir: "{app}\bin"; AppUserModelID: "{#AppModelId}"
Name: "{autodesktop}\{#AppTitle}"; Filename: "{app}\bin\apollon.exe"; WorkingDir: "{app}\bin"; AppUserModelID: "{#AppModelId}"; Tasks: desktopicon

[Registry]
; „Otwórz za pomocą” (zadanie openwith). Nic tu nie zmienia domyślnej aplikacji: Windows
; pozwala na to tylko użytkownikowi. Usuwa je RemoveAssociations.
#define Association(str Ext, str Type) \
  "Root: HKCU; Subkey: ""Software\Classes\" + ProgIdPrefix + "." + Ext + """; ValueType: string; ValueData: ""{cm:" + Type + "}""; Tasks: openwith" + NewLine + \
  "Root: HKCU; Subkey: ""Software\Classes\" + ProgIdPrefix + "." + Ext + "\DefaultIcon""; ValueType: string; ValueData: ""{app}\bin\apollon.exe,0""; Tasks: openwith" + NewLine + \
  "Root: HKCU; Subkey: ""Software\Classes\" + ProgIdPrefix + "." + Ext + "\shell\open\command""; ValueType: string; ValueData: """"""{app}\bin\apollon.exe"""" """"%1""""""; Tasks: openwith" + NewLine + \
  "Root: HKCU; Subkey: ""Software\Classes\." + Ext + "\OpenWithProgids""; ValueType: string; ValueName: """ + ProgIdPrefix + "." + Ext + """; ValueData: """"; Tasks: openwith" + NewLine + \
  "Root: HKCU; Subkey: ""Software\Classes\Applications\" + AppExeKey + "\SupportedTypes""; ValueType: string; ValueName: ""." + Ext + """; ValueData: """"; Tasks: openwith"
#emit Association("flac", "FileFlac")
#emit Association("mp3", "FileMp3")
#emit Association("m3u", "FileM3u")
#emit Association("m3u8", "FileM3u")
Root: HKCU; Subkey: "Software\Classes\Applications\{#AppExeKey}"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "{#AppTitle}"; Tasks: openwith
Root: HKCU; Subkey: "Software\Classes\Applications\{#AppExeKey}\shell\open\command"; ValueType: string; ValueData: """{app}\bin\apollon.exe"" ""%1"""; Tasks: openwith

[Run]
Filename: "{app}\bin\apollon.exe"; Description: "{cm:LaunchProgram,{#AppTitle}}"; Flags: nowait postinstall skipifsilent

[Code]
const
  WM_CLOSE = $0010;
  PROCESS_QUERY_LIMITED_INFORMATION = $1000;
  CRED_TYPE_GENERIC = 1;
  CloseTimeoutMs = 15000;
  CLSID_DestinationList = '{77F10CF0-3DB5-4966-B520-B7C54FD35ED6}';

type
  { Tylko DeleteList jest używane; reszta trzyma kolejność metod. }
  ICustomDestinationList = interface(IUnknown)
    '{6332DEBF-87B5-4670-90C0-5E57B408A49E}'
    procedure SetAppIDDummy;
    procedure BeginListDummy;
    procedure AppendCategoryDummy;
    procedure AppendKnownCategoryDummy;
    procedure AddUserTasksDummy;
    procedure CommitListDummy;
    procedure GetRemovedDestinationsDummy;
    function DeleteList(AppId: String): HResult;
  end;

function EnumWindows(Callback, Param: NativeInt): BOOL;
external 'EnumWindows@user32.dll stdcall';
function IsWindowVisible(Wnd: HWND): BOOL;
external 'IsWindowVisible@user32.dll stdcall';
function GetWindowThreadProcessId(Wnd: HWND; var ProcessId: DWORD): DWORD;
external 'GetWindowThreadProcessId@user32.dll stdcall';
function OpenProcess(Access: DWORD; Inherit: BOOL; ProcessId: DWORD): THandle;
external 'OpenProcess@kernel32.dll stdcall';
function CloseHandle(Handle: THandle): BOOL;
external 'CloseHandle@kernel32.dll stdcall';
function QueryFullProcessImageName(Process: THandle; Flags: DWORD; Name: String;
  var Size: DWORD): BOOL;
external 'QueryFullProcessImageNameW@kernel32.dll stdcall';
function CredDelete(Target: String; CredType, Flags: DWORD): BOOL;
external 'CredDeleteW@advapi32.dll stdcall';

var
  InterDecided, InterNeeded, InterOurs: Boolean;
  OldDlls: TArrayOfString;

{ ---- zamykanie działającego apollona -------------------------------------- }

function ProcessPath(ProcessId: DWORD): String;
var
  Process: THandle;
  Size: DWORD;
begin
  Result := '';
  Process := OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, False, ProcessId);
  if Process = 0 then
    exit;
  Size := 1024;
  Result := StringOfChar(' ', Size);
  if QueryFullProcessImageName(Process, 0, Result, Size) then
    SetLength(Result, Size)
  else
    Result := '';
  CloseHandle(Process);
end;

function CloseIfOurs(Wnd: HWND; Param: NativeInt): BOOL;
var
  ProcessId: DWORD;
begin
  Result := True;
  if not IsWindowVisible(Wnd) then
    exit;
  GetWindowThreadProcessId(Wnd, ProcessId);
  if CompareText(ProcessPath(ProcessId), ExpandConstant('{app}\bin\apollon.exe')) = 0 then
    PostMessage(Wnd, WM_CLOSE, 0, 0);
end;

{ Pliku działającego programu nie da się otworzyć do zapisu. }
function InUse(const Name: String): Boolean;
var
  Path: String;
  Stream: TFileStream;
begin
  Result := False;
  Path := ExpandConstant('{app}\bin\') + Name;
  if not FileExists(Path) then
    exit;
  try
    Stream := TFileStream.Create(Path, fmOpenReadWrite or fmShareDenyNone);
    Stream.Free;
  except
    Result := True;
  end;
end;

function AnyInUse: Boolean;
begin
  Result := InUse('apollon.exe') or InUse('apollond.exe') or InUse('apollonctl.exe');
end;

{ Najpierw okna, potem demon: w odwrotnej kolejności otwarte okno uruchomiłoby demona
  jeszcze raz. True = nic już nie działa. }
function CloseApollon: Boolean;
var
  Waited, Code: Integer;
begin
  Waited := 0;
  if InUse('apollon.exe') then begin
    Log('apollon działa: zamykam okna');
    EnumWindows(CreateCallback(@CloseIfOurs), 0);
    while InUse('apollon.exe') and (Waited < CloseTimeoutMs) do begin
      Sleep(200);
      Waited := Waited + 200;
    end;
  end;
  if InUse('apollond.exe') then begin
    Log('apollond działa: apollonctl quit');
    if Exec(ExpandConstant('{app}\bin\apollonctl.exe'), '{#CtlArgs} quit', '', SW_HIDE,
      ewWaitUntilTerminated, Code) then
      Log('apollonctl quit: kod ' + IntToStr(Code));
  end;
  while AnyInUse and (Waited < CloseTimeoutMs) do begin
    Sleep(200);
    Waited := Waited + 200;
  end;
  Result := not AnyInUse;
end;

// Ostateczność w cichej deinstalacji: kończy tylko programy z katalogu instalacji.
procedure KillApollon;
var
  Locator, Service, Processes, Process: Variant;
  I: Integer;
begin
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Processes := Service.ExecQuery('SELECT * FROM Win32_Process WHERE Name LIKE ''apollon%''');
    for I := 0 to Processes.Count - 1 do begin
      Process := Processes.ItemIndex(I);
      if not VarIsNull(Process.ExecutablePath) then
        if Pos(Lowercase(ExpandConstant('{app}\bin\')), Lowercase(Process.ExecutablePath)) = 1 then begin
          Log('kończę: ' + Process.ExecutablePath);
          Process.Terminate;
        end;
    end;
    Sleep(1000);
  except
    Log('kończenie procesów: ' + GetExceptionMessage);
  end;
end;

{ ---- Inter ---------------------------------------------------------------- }

{ Rodzina „Inter” w nazwach wpisów: „Inter Bold (TrueType)”. Inne rodziny (Inter Tight,
  Inter Display, Inter Variable) mają własne nazwy i apollon ich nie użyje. }
function IsInterName(Name: String): Boolean;
var
  P: Integer;
begin
  Name := Lowercase(Name);
  P := Pos(' (', Name);
  if P > 0 then
    Name := Copy(Name, 1, P - 1);
  Result := (Name = 'inter') or
    ((Pos('inter ', Name) = 1) and (Pos('inter tight', Name) <> 1) and
     (Pos('inter display', Name) <> 1) and (Pos('inter variable', Name) <> 1));
end;

function HasInter(Root: Integer): Boolean;
var
  Names: TArrayOfString;
  I: Integer;
begin
  Result := False;
  if RegGetValueNames(Root, 'Software\Microsoft\Windows NT\CurrentVersion\Fonts', Names) then
    for I := 0 to GetArrayLength(Names) - 1 do
      if IsInterName(Names[I]) then begin
        Log('Inter już jest: ' + Names[I]);
        Result := True;
        exit;
      end;
end;

{ Decyzja raz, przed kopiowaniem: po pierwszym pliku Inter już by „był”. }
procedure DecideInter;
begin
  if InterDecided then
    exit;
  InterNeeded := not HasInter(HKCU) and not HasInter(HKLM64);
  InterOurs := InterNeeded or (GetPreviousData('InterInstalled', '0') = '1');
  InterDecided := True;
end;

function InstallInter: Boolean;
begin
  DecideInter;
  Result := InterNeeded;
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  DecideInter;
  if InterOurs then
    SetPreviousData(PreviousDataKey, 'InterInstalled', '1')
  else
    SetPreviousData(PreviousDataKey, 'InterInstalled', '0');
end;

{ ---- instalacja ----------------------------------------------------------- }

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  DecideInter;
  { Czego nie uda się zamknąć tutaj, tym zajmie się Restart Manager (CloseApplications). }
  if not CloseApollon then
    Log('apollon nadal działa: zostaje Restart Manager');
end;

{ Nazwa DLL z wiersza dlls.txt („nazwa<TAB>pakiet”); pusta, gdy to nie goła nazwa. }
function DllName(const Line: String): String;
var
  P: Integer;
begin
  P := Pos(#9, Line);
  if P > 0 then
    Result := Lowercase(Copy(Line, 1, P - 1))
  else
    Result := '';
  if (Pos('\', Result) > 0) or (Pos('/', Result) > 0) or (Pos(':', Result) > 0) or
    (ExtractFileExt(Result) <> '.dll') then
    Result := '';
end;

{ Aktualizacja: usuwa DLL z poprzedniej paczki, których nowa już nie ma. }
procedure RemoveOldDlls;
var
  NewDlls: TArrayOfString;
  I, J: Integer;
  Name: String;
  Known: Boolean;
begin
  if not LoadStringsFromFile(ExpandConstant('{app}\dlls.txt'), NewDlls) then
    exit;
  for I := 0 to GetArrayLength(OldDlls) - 1 do begin
    Name := DllName(OldDlls[I]);
    Known := Name = '';
    for J := 0 to GetArrayLength(NewDlls) - 1 do
      if DllName(NewDlls[J]) = Name then
        Known := True;
    if not Known then begin
      Log('niepotrzebna DLL z poprzedniej wersji: ' + Name);
      DeleteFile(ExpandConstant('{app}\bin\') + Name);
    end;
  end;
end;

{ „Otwórz za pomocą”: przy deinstalacji i gdy przy aktualizacji odznaczono zadanie. Klucze
  .flac itd. mogą mieć wpisy innych programów, więc znikają tylko puste. }
procedure RemoveAssociation(const Ext: String);
var
  Key: String;
begin
  RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\{#ProgIdPrefix}.' + Ext);
  Key := 'Software\Classes\.' + Ext;
  RegDeleteValue(HKCU, Key + '\OpenWithProgids', '{#ProgIdPrefix}.' + Ext);
  RegDeleteKeyIfEmpty(HKCU, Key + '\OpenWithProgids');
  RegDeleteKeyIfEmpty(HKCU, Key);
end;

procedure RemoveAssociations;
begin
  RemoveAssociation('flac');
  RemoveAssociation('mp3');
  RemoveAssociation('m3u');
  RemoveAssociation('m3u8');
  RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\Applications\{#AppExeKey}');
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if (CurStep = ssInstall) and not WizardIsTaskSelected('openwith') then
    RemoveAssociations;
  if CurStep = ssInstall then
    LoadStringsFromFile(ExpandConstant('{app}\dlls.txt'), OldDlls)
  else if CurStep = ssPostInstall then
    RemoveOldDlls;
end;

{ ---- deinstalacja --------------------------------------------------------- }

function HasParam(const Name: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), Name) = 0 then
      Result := True;
end;

procedure DeleteJumpList;
var
  List: ICustomDestinationList;
begin
  try
    List := ICustomDestinationList(CreateComObject(StringToGuid(CLSID_DestinationList)));
    Log(Format('lista skoków: %x', [List.DeleteList('{#AppModelId}')]));
  except
    Log('lista skoków: ' + GetExceptionMessage);
  end;
end;

{ Wszystkie wpisy apollona w Menedżerze poświadczeń. Nowy wpis w kodzie musi trafić i tutaj
  (sprawdza to tools/check_installer.py). }
procedure DeleteCredentials;
begin
  CredDelete('{#CredentialPrefix}acoustid-user', CRED_TYPE_GENERIC, 0);
end;

procedure DeleteData;
var
  Dirs: array[0..1] of String;
  I: Integer;
  Left: String;
begin
  Dirs[0] := ExpandConstant('{userappdata}\{#DataName}');
  Dirs[1] := ExpandConstant('{localappdata}\{#DataName}');
  Left := '';
  for I := 0 to 1 do begin
    Log('usuwam dane: ' + Dirs[I]);
    DelTree(Dirs[I], True, True, True);
    if DirExists(Dirs[I]) then
      Left := Left + Dirs[I] + #13#10;
  end;
  DeleteCredentials;
  RegDeleteKeyIncludingSubkeys(HKCU,
    'Software\Microsoft\Windows\CurrentVersion\Notifications\Settings\{#AppModelId}');
  if Left <> '' then
    SuppressibleMsgBox(FmtMessage(CustomMessage('DataLeft'), [Left]), mbError, MB_OK, IDOK);
end;


var
  WantDeleteData: Boolean;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then begin
    { Pytanie pada przed usunięciem czegokolwiek. Cicho: tylko z /DELETEDATA. }
    if UninstallSilent then
      WantDeleteData := HasParam('/DELETEDATA')
    else
      WantDeleteData := MsgBox(CustomMessage('DeleteData'), mbConfirmation,
        MB_YESNO or MB_DEFBUTTON2) = IDYES;
    if not UninstallSilent then
      UninstallProgressForm.StatusLabel.Caption := CustomMessage('Closing');
    while not CloseApollon do
      if UninstallSilent then begin
        KillApollon;
        break;
      end else if MsgBox(CustomMessage('StillRunning'), mbError, MB_RETRYCANCEL) <> IDRETRY then
        Abort;
  end else if CurUninstallStep = usPostUninstall then begin
    DeleteJumpList;
    RemoveAssociations;
    RegDeleteKeyIncludingSubkeys(HKCU, 'Software\Classes\AppUserModelId\{#AppModelId}');
    if WantDeleteData then
      DeleteData;
  end;
end;
