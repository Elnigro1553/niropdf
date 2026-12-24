; Instalador oficial de NiroPDF C Native para Windows (x64)
; Sin requisito de .NET ni VC++ Redistributable — 1 solo ejecutable portable (~4.7 MB)
#define MyAppName "NiroPDF"
#define MyAppVersion "2.1.0"
#define MyAppPublisher "NiroPDF"
#define MyAppURL "https://github.com/Elnigro1553/niropdf"
#define MyAppExeName "niropdf.exe"
#ifndef MyExePath
  #define MyExePath "..\build\niropdf.exe"
#endif

[Setup]
AppId={{7A1B3C4D-9E2F-48A1-B654-3F2E1D0C9B8A}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} ({#MyAppVersion})
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={autopf}\NiroPDF Native
DefaultGroupName=NiroPDF Native
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
ChangesAssociations=yes
SetupIconFile=..\assets\perrito.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName} Native
OutputDir=..\build\installer
OutputBaseFilename=NiroPdf-Native-Setup-{#MyAppVersion}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern

[Languages]
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "associatepdf"; Description: "Registrar NiroPDF para abrir archivos .pdf (""Abrir con..."")"; GroupDescription: "Integración con Windows"

[Files]
Source: "{#MyExePath}"; DestDir: "{app}"; DestName: "{#MyAppExeName}"; Flags: ignoreversion
Source: "..\assets\perrolibro.ico"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#MyAppName} Native"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName} Native"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
Root: HKA; Subkey: "Software\Classes\NiroPDF.Native.Document"; ValueType: string; ValueName: ""; ValueData: "Documento PDF (NiroPDF)"; Flags: uninsdeletekey; Tasks: associatepdf
Root: HKA; Subkey: "Software\Classes\NiroPDF.Native.Document\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\perrolibro.ico"""; Tasks: associatepdf
Root: HKA; Subkey: "Software\Classes\NiroPDF.Native.Document\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: associatepdf
Root: HKA; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: string; ValueName: "NiroPDF.Native.Document"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatepdf

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
