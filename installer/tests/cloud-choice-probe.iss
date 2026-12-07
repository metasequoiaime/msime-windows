[Setup]
AppId=MsimeCloudChoiceProbe
AppName=MsimeCloudChoiceProbe
AppVersion=1
DefaultDirName={localappdata}\MsimeCloudChoiceProbe
PrivilegesRequired=lowest
CreateUninstallRegKey=no
Uninstallable=no
OutputBaseFilename=cloud-choice-probe
Compression=none
DisableProgramGroupPage=yes

[Files]
Source: "..\default_config\config.default.toml"; DestDir: "{param:TARGET}"; DestName: "config.toml"; Flags: onlyifdoesntexist

[Code]
var
  NetworkPage: TInputOptionWizardPage;
  CloudCandidatesIndex: Integer;
  UserConfigExistedBeforeInstall: Boolean;

function GetDataDir(Param: String): String;
begin
  Result := ExpandConstant('{param:TARGET|}');
end;

function ResolvePreviousDataDir: String;
begin
  Result := ExpandConstant('{param:PREVIOUS|}');
end;

function UserConfigPath: String;
begin
  Result := AddBackslash(GetDataDir('')) + 'config.toml';
end;

#include "../cloud_choice.iss"
#include "../cloud_page.iss"

procedure CheckDisclosureClicks;
var
  I, Top, Height: Integer;
  LabelControl: TNewStaticText;
begin
  for I := 0 to NetworkPage.Surface.ControlCount - 1 do begin
    if not (NetworkPage.Surface.Controls[I] is TNewStaticText) then continue;
    LabelControl := TNewStaticText(NetworkPage.Surface.Controls[I]);
    if Pos('HTTPS', LabelControl.Caption) = 0 then continue;
    Top := LabelControl.Top;
    Height := LabelControl.Height;
    if (Height <= 0) or (Top + Height > NetworkPage.SurfaceHeight) then
      RaiseException('Cloud disclosure is clipped');
    SendMessage(LabelControl.Handle, $0201, 1, $00020002);
    SendMessage(LabelControl.Handle, $0202, 0, $00020002);
    if NetworkPage.Values[CloudCandidatesIndex] then RaiseException('Click did not disable cloud candidates');
    SendMessage(LabelControl.Handle, $0201, 1, $00020002);
    SendMessage(LabelControl.Handle, $0202, 0, $00020002);
    if not NetworkPage.Values[CloudCandidatesIndex] then RaiseException('Click did not enable cloud candidates');
    if (Top <> LabelControl.Top) or (Height <> LabelControl.Height) then RaiseException('Disclosure moved on click');
    exit;
  end;
  RaiseException('Cloud disclosure is missing');
end;

procedure InitializeWizard;
begin
  CreateNetworkPage(wpWelcome);
  CheckDisclosureClicks;
  NetworkPage.Values[CloudCandidatesIndex] := ExpandConstant('{param:CLOUD|1}') <> '0';
end;

{ 与 msime_setup.iss 的 PrepareToInstall / MigrateUserDataDir 同序：先记下配置是否已存在，
  再查冲突，然后用同样的 robocopy /MOVE 搬 config.toml，失败时用同一个函数判断要不要中止。}
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  OldDir, NewDir: String;
  ResultCode: Integer;
begin
  OldDir := ResolvePreviousDataDir;
  NewDir := GetDataDir('');
  UserConfigExistedBeforeInstall := UserConfigExistsBeforeInstall;
  Result := ConfigMigrationProblem(OldDir, NewDir);
  if (Result <> '') or (OldDir = '') or (CompareText(OldDir, NewDir) = 0) or
     (not DirExists(OldDir)) then
    Exit;
  ForceDirectories(NewDir);
  DropMigratedConfigCopy(OldDir, NewDir);
  if not (Exec(
      ExpandConstant('{sys}\robocopy.exe'),
      '"' + OldDir + '" "' + NewDir + '" config.toml /MOVE /R:0 /W:0 /NJH /NJS /NP /NFL /NDL',
      '', SW_HIDE, ewWaitUntilTerminated, ResultCode) and (ResultCode < 8)) then
    Result := ConfigMigrationFailure(OldDir, NewDir);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then
    ApplyNetworkChoiceToUserConfig;
end;
