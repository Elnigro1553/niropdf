; Instalador oficial de NiroPDF para Windows (x64)
; Sin requisito de .NET ni VC++ Redistributable — Arquitectura híbrida portable (niropdf.exe ~1.58 MB + niro_fallback.exe ~4.23 MB + niro_sig.dll ~104 KB)
; Reemplaza limpiamente la versión anterior de NiroPDF (C# / .NET)
#define MyAppName "NiroPDF"
#define MyAppVersion "4.1.8"
#define MyAppPublisher "Elnigro1553"
#define MyAppURL "https://github.com/Elnigro1553/niropdf"
#define MyAppExeName "niropdf.exe"
#ifndef MyExePath
  #define MyExePath "..\build\niropdf.exe"
#endif
#ifndef MyFallbackExePath
  #define MyFallbackExePath "..\build\niro_fallback.exe"
#endif

[Setup]
; Mismo AppId que NiroPDF v1.0.x para actualizar/reemplazar la instalación anterior
AppId={{8D4F6A2E-5C31-4B9E-A712-9F3B2E641C08}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={#MyAppName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}/releases
DefaultDirName={autopf}\{#MyAppName}
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
ChangesAssociations=yes
CloseApplications=yes
RestartApplications=yes
SetupIconFile=..\assets\perrito.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
UninstallDisplayName={#MyAppName}
OutputDir=..\build\installer
OutputBaseFilename=NiroPdf-Native-Setup-{#MyAppVersion}
Compression=zip
SolidCompression=no
WizardStyle=modern

[Languages]
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"
Name: "associatepdf"; Description: "Registrar NiroPDF para abrir archivos .pdf (""Abrir con..."")"; GroupDescription: "Integración con Windows"

[InstallDelete]
; Limpiar archivos de la versión anterior en C# / .NET si estaban instalados en la misma carpeta
Type: files; Name: "{app}\NiroPdf.dll"
Type: files; Name: "{app}\NiroPdf.deps.json"
Type: files; Name: "{app}\NiroPdf.runtimeconfig.json"
Type: files; Name: "{app}\NiroPdf.pdb"
Type: files; Name: "{app}\pdfium.dll"
Type: files; Name: "{app}\LectorPdf.exe"
Type: files; Name: "{app}\LectorPdf.dll"
Type: files; Name: "{app}\LectorPdf.deps.json"
Type: files; Name: "{app}\LectorPdf.runtimeconfig.json"
Type: files; Name: "{app}\LectorPdf.pdb"

[Files]
Source: "..\build\niro_sig.dll"; DestDir: "{app}"; DestName: "niro_sig.dll"; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#MyFallbackExePath}"; DestDir: "{app}"; DestName: "niro_fallback.exe"; Flags: ignoreversion
Source: "{#MyExePath}"; DestDir: "{app}"; DestName: "{#MyAppExeName}"; Flags: ignoreversion
Source: "..\assets\perrolibro.ico"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Registry]
; Limpiar ProgID antiguo "NiroPDF.Native.Document" si existía de una instalación previa
Root: HKA; Subkey: "Software\Classes\NiroPDF.Native.Document"; Flags: uninsdeletekey deletekey
Root: HKA; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: none; ValueName: "NiroPDF.Native.Document"; Flags: deletevalue

; Registrar NiroPDF como aplicación compatible con .pdf (mismo ProgID que v1.0.x)
Root: HKA; Subkey: "Software\Classes\NiroPDF.Document"; ValueType: string; ValueName: ""; ValueData: "Documento PDF (NiroPDF)"; Flags: uninsdeletekey; Tasks: associatepdf
Root: HKA; Subkey: "Software\Classes\NiroPDF.Document\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: """{app}\perrolibro.ico"""; Tasks: associatepdf
Root: HKA; Subkey: "Software\Classes\NiroPDF.Document\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#MyAppExeName}"" ""%1"""; Tasks: associatepdf
Root: HKA; Subkey: "Software\Classes\.pdf\OpenWithProgids"; ValueType: string; ValueName: "NiroPDF.Document"; ValueData: ""; Flags: uninsdeletevalue; Tasks: associatepdf

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent
