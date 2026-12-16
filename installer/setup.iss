; 安装包脚本（Inno Setup 6.3+ / 7）。不要直接双击编译：用仓库根目录的 make-installer.ps1，
; 它会先编译程序、用 `amdlg.exe --dump-lang` 生成 lang\*.ini、准备干净的暂存目录，
; 再把这个版本号与输出目录传进来。
;
;   powershell -File make-installer.ps1                  # 输出到 %TEMP%\opencode\amdl-installer
;   powershell -File make-installer.ps1 -OutDir D:\rel   # 换输出目录
;   powershell -File make-installer.ps1 -SkipBuild       # 只打包（已经编译过）
;
; 需要的编译期参数：
;   /DMyAppVersion=1.3.0        来自 res\app.rc 的 FILEVERSION
;   /DMyAppStageDir=<目录>      只含 amdlg.exe 与 lang\*.ini 的暂存目录
;   /DMyAppOutDir=<目录>        安装包输出目录

#ifndef MyAppVersion
  #define MyAppVersion "0.0.0-dev"
#endif
#ifndef MyAppOutDir
  #define MyAppOutDir "..\build\installer"
#endif
#ifndef MyAppStageDir
  #define MyAppStageDir "..\build\installer\stage"
#endif

#define MyAppName "AIModelDownloader"
#define MyAppPublisher "Zhang Kun"
#define MyAppExeName "amdlg.exe"
; 程序的窗口类名：安装/卸载前用它判断程序是否还在跑（标题会跟着界面语言变，不能拿标题判断）
#define MyAppWinClass "AmdlGuiWindowClass"

[Setup]
; 固定 AppId：升级/卸载都靠它识别同一个程序。不要改。
AppId={{7B1E4D2C-93A6-4F58-8C0B-2E6D14A7F935}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppVerName={cm:AppDisplayName} {#MyAppVersion}
AppPublisher={#MyAppPublisher}
DefaultDirName={userpf}\AIModelDownloader
DefaultGroupName={cm:AppDisplayName}
DisableDirPage=no
; 每用户安装，不需要管理员权限
PrivilegesRequired=lowest
MinVersion=10.0
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
UninstallDisplayName={cm:AppDisplayName}
UninstallDisplayIcon={app}\{#MyAppExeName}
OutputDir={#MyAppOutDir}
OutputBaseFilename=AIModelDownloader-Setup-{#MyAppVersion}-x64
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ShowLanguageDialog=yes
CloseApplications=yes
RestartApplications=no
SetupLogging=yes
SetupIconFile=..\res\app.ico
VersionInfoVersion={#MyAppVersion}
VersionInfoProductVersion={#MyAppVersion}
VersionInfoProductName={#MyAppName}
VersionInfoCompany={#MyAppPublisher}
LicenseFile=..\LICENSE

[Languages]
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

; 自定义文案按语言分开写（Inno 不允许在 .isl 里写编译指令）。
; 编译时 ISCC 会校验每个 {cm:Key} 都已定义，漏一种语言就编译不过。
[CustomMessages]
chinesesimplified.AppDisplayName=AI 模型多站点分块下载器
chinesesimplified.LaunchApp=运行 AI 模型多站点分块下载器
chinesesimplified.TaskDesktopIcon=创建桌面快捷方式
chinesesimplified.MsgRunning=AI 模型多站点分块下载器正在运行（可能正在下载）。请先退出程序再继续，否则正在下载的文件可能损坏。
chinesesimplified.MsgDeleteUserData=是否同时删除配置文件 settings.ini 与日志 download.log？已经下载到其它目录的模型文件不会被删除。
english.AppDisplayName=AI Model Multi-Site Downloader
english.LaunchApp=Launch AI Model Multi-Site Downloader
english.TaskDesktopIcon=Create a desktop shortcut
english.MsgRunning=AI Model Multi-Site Downloader is still running (it may be downloading). Please exit it first, otherwise the files being downloaded can be damaged.
english.MsgDeleteUserData=Also delete the settings file settings.ini and the log download.log? Models already downloaded to other folders are never deleted.

[Tasks]
Name: "desktopicon"; Description: "{cm:TaskDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#MyAppStageDir}\{#MyAppExeName}"; DestDir: "{app}"; Flags: ignoreversion
; 界面词条（zh-CN / en-US 由 amdlg.exe --dump-lang 从内置表导出）。删掉某个文件就用回内置文案。
; onlyifdoesntexist：用户改过的翻译不会被升级包覆盖
Source: "{#MyAppStageDir}\lang\*.ini"; DestDir: "{app}\lang"; Flags: onlyifdoesntexist
Source: "..\LICENSE"; DestDir: "{app}"; DestName: "LICENSE.txt"; Flags: ignoreversion

[Icons]
Name: "{userprograms}\{cm:AppDisplayName}"; Filename: "{app}\{#MyAppExeName}"
Name: "{userdesktop}\{cm:AppDisplayName}"; Filename: "{app}\{#MyAppExeName}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchApp}"; Flags: nowait postinstall skipifsilent

[Code]
const
  APP_EXE = '{#MyAppExeName}';
  WIN_CLASS = '{#MyAppWinClass}';

function IniPath(): String;
begin
  Result := ExpandConstant('{app}') + '\settings.ini';
end;

// 程序还在跑就拦下来：安装会覆盖 amdlg.exe（占用中会失败），卸载会删掉正在用的文件。
// 用 SuppressibleMsgBox：静默安装（/VERYSILENT）时它不会弹框卡住脚本，直接按默认按钮返回。
function AskCloseRunning(): Boolean;
begin
  if FindWindowByClassName(WIN_CLASS) = 0 then
  begin
    Result := True;
    Exit;
  end;
  SuppressibleMsgBox(ExpandConstant('{cm:MsgRunning}'), mbError, MB_OK, IDOK);
  Result := False;
end;

function InitializeSetup(): Boolean;
begin
  Result := AskCloseRunning();
end;

function InitializeUninstall(): Boolean;
begin
  Result := AskCloseRunning();
end;

{ 全新安装时按安装向导选的语言写一个最小 settings.ini（只有 language 一行），
  这样程序打开就是同一种语言；已经存在的配置文件绝不改写，避免覆盖用户设置。
  程序自己保存设置时会把这个文件补全成完整配置。 }
procedure CreateInitialIni(LocaleTag: String);
var
  Lines: TArrayOfString;
begin
  if FileExists(IniPath()) then
    Exit;
  SetArrayLength(Lines, 1);
  Lines[0] := 'language = ' + LocaleTag;
  SaveStringsToFile(IniPath(), Lines, False);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  LocaleTag: String;
begin
  if CurStep <> ssPostInstall then
    Exit;
  if ActiveLanguage = 'chinesesimplified' then
    LocaleTag := 'zh-CN'
  else
    LocaleTag := 'en-US';
  CreateInitialIni(LocaleTag);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
  begin
    if SuppressibleMsgBox(ExpandConstant('{cm:MsgDeleteUserData}'), mbConfirmation,
                          MB_YESNO or MB_DEFBUTTON2, IDNO) <> IDYES then
      Exit;
    DeleteFile(IniPath());
    DeleteFile(ExpandConstant('{app}') + '\download.log');
  end;
end;
