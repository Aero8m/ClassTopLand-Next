; Build with ISCC /DBuildNumber=... /DAppSourceDir=... /DAppOutputDir=... /DRepositoryDir=... setup.iss
#ifndef BuildNumber
  #error BuildNumber must be supplied to ISCC.
#endif
#ifndef AppSourceDir
  #error AppSourceDir must be supplied to ISCC.
#endif
#ifndef AppOutputDir
  #error AppOutputDir must be supplied to ISCC.
#endif
#ifndef RepositoryDir
  #error RepositoryDir must be supplied to ISCC.
#endif

#define MyAppName "ClassTopLand Next"
#define MyAppPublisher "Aero8m"
#define MyAppURL "https://github.com/Aero8m/ClassTopLand-Next"
#define MyAppExeName "ClassTopLand-Next.exe"
#define PluginPackageProgID "ClassTopLandNext.PluginPackage"

[Setup]
AppId={{DDB10F20-69A5-4AA0-81B5-901684311554}
AppName={#MyAppName}
AppVersion={#BuildNumber}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={autopf}\ClassTopLand-Next
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ChangesAssociations=yes
OutputDir={#AppOutputDir}
OutputBaseFilename=ClassTopLand-Next-setup_build_{#BuildNumber}-amd64
SetupIconFile={#RepositoryDir}\icon.ico
Compression=lzma
SolidCompression=yes
WizardStyle=modern

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "armenian"; MessagesFile: "compiler:Languages\Armenian.isl"
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"
Name: "bulgarian"; MessagesFile: "compiler:Languages\Bulgarian.isl"
Name: "catalan"; MessagesFile: "compiler:Languages\Catalan.isl"
Name: "chinese"; MessagesFile: "languages\ChineseSimplified.isl"
Name: "corsican"; MessagesFile: "compiler:Languages\Corsican.isl"
Name: "czech"; MessagesFile: "compiler:Languages\Czech.isl"
Name: "danish"; MessagesFile: "compiler:Languages\Danish.isl"
Name: "dutch"; MessagesFile: "compiler:Languages\Dutch.isl"
Name: "finnish"; MessagesFile: "compiler:Languages\Finnish.isl"
Name: "french"; MessagesFile: "compiler:Languages\French.isl"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"
Name: "hebrew"; MessagesFile: "compiler:Languages\Hebrew.isl"
Name: "hungarian"; MessagesFile: "compiler:Languages\Hungarian.isl"
Name: "italian"; MessagesFile: "compiler:Languages\Italian.isl"
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "norwegian"; MessagesFile: "compiler:Languages\Norwegian.isl"
Name: "polish"; MessagesFile: "compiler:Languages\Polish.isl"
Name: "portuguese"; MessagesFile: "compiler:Languages\Portuguese.isl"
Name: "russian"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "slovak"; MessagesFile: "compiler:Languages\Slovak.isl"
Name: "slovenian"; MessagesFile: "compiler:Languages\Slovenian.isl"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "turkish"; MessagesFile: "compiler:Languages\Turkish.isl"
Name: "ukrainian"; MessagesFile: "compiler:Languages\Ukrainian.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#AppSourceDir}\*"; DestDir: "{app}"; Excludes: "vc_redist.x64.exe"; Flags: ignoreversion recursesubdirs createallsubdirs

[Registry]
Root: HKA; Subkey: "Software\Classes\.ctxpkg"; ValueType: string; ValueData: "{#PluginPackageProgID}"; Flags: createvalueifdoesntexist
Root: HKA; Subkey: "Software\Classes\.ctxpkg\OpenWithProgids"; ValueType: string; ValueName: "{#PluginPackageProgID}"; Flags: uninsdeletevalue
Root: HKA; Subkey: "Software\Classes\{#PluginPackageProgID}"; ValueType: string; ValueData: "ClassTopLand Next Plugin Package"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\{#PluginPackageProgID}\DefaultIcon"; ValueType: string; ValueData: """{app}\{#MyAppExeName}"",0"
Root: HKA; Subkey: "Software\Classes\{#PluginPackageProgID}\shell\open\command"; ValueType: string; ValueData: """{app}\{#MyAppExeName}"" --install-plugin ""%1"""

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon
Name: "{commonstartup}\ClassTopLand-Next"; Filename: "{app}\{#MyAppExeName}"

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[Code]
function InitializeUninstall(): Boolean;
var
  ConfigPath: String;
  AppExe: String;
  Params: String;
  ResultCode: Integer;
begin
  Result := True;
  ConfigPath := AddBackslash(ExpandConstant('{%USERPROFILE}')) + 'ClassTopLand-Next_Data\MainConfig.json';
  if not FileExists(ConfigPath) then
    Exit;
  AppExe := ExpandConstant('{app}\{#MyAppExeName}');
  if not FileExists(AppExe) then
    Exit;
  Params := '--verify-uninstall-password --data-dir "' + ExtractFileDir(ConfigPath) + '"';
  if UninstallSilent then
    Params := Params + ' --silent-check';
  if not Exec(AppExe, Params, ExpandConstant('{app}'), SW_SHOWNORMAL, ewWaitUntilTerminated, ResultCode) then
  begin
    if not UninstallSilent then
      MsgBox('无法启动密码验证程序，已取消卸载。', mbError, MB_OK);
    Result := False;
    Exit;
  end;
  if ResultCode <> 0 then
    Result := False;
end;