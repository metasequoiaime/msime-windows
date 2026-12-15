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
; 与 msime_setup.iss 一致：布局检查要在生产同样的缩放和样式下做。
WizardStyle=modern dynamic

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

function GetWindowLongW(Wnd: HWND; Index: Integer): Longint;
  external 'GetWindowLongW@user32.dll stdcall';

const
  GWL_STYLE = -16;
  SS_NOTIFY = $0100;
  WM_LBUTTONDOWN = $0201;
  WM_LBUTTONUP = $0202;
  WM_LBUTTONDBLCLK = $0203;

procedure CheckDisclosureClicks;
var
  I, Top, Height: Integer;
  LabelControl: TNewStaticText;
  List: TNewCheckListBox;
begin
  List := NetworkPage.CheckListBox;
  if SendMessage(List.Handle, LB_GETITEMHEIGHT, 0, 0) > List.ClientHeight then
    RaiseException('Cloud checkbox row is clipped');
  for I := 0 to NetworkPage.Surface.ControlCount - 1 do begin
    if not (NetworkPage.Surface.Controls[I] is TNewStaticText) then continue;
    LabelControl := TNewStaticText(NetworkPage.Surface.Controls[I]);
    if Pos('HTTPS', LabelControl.Caption) = 0 then continue;
    Top := LabelControl.Top;
    Height := LabelControl.Height;
    if (Height <= 0) or (Top + Height > NetworkPage.SurfaceHeight) then
      RaiseException('Cloud disclosure is clipped');
    if Top < List.Top + List.Height then
      RaiseException('Cloud disclosure overlaps the checkbox row');
    { 直接 SendMessage 会跳过命中测试；没有 SS_NOTIFY 的 STATIC 对真实鼠标返回
      HTTRANSPARENT，点击会落到页面上。这里守住样式，下面的消息才代表真实点击。 }
    if (GetWindowLongW(LabelControl.Handle, GWL_STYLE) and SS_NOTIFY) = 0 then
      RaiseException('Cloud disclosure does not receive mouse clicks');
    SendMessage(LabelControl.Handle, WM_LBUTTONDOWN, 1, $00020002);
    SendMessage(LabelControl.Handle, WM_LBUTTONUP, 0, $00020002);
    if NetworkPage.Values[CloudCandidatesIndex] then RaiseException('Click did not disable cloud candidates');
    SendMessage(LabelControl.Handle, WM_LBUTTONDOWN, 1, $00020002);
    SendMessage(LabelControl.Handle, WM_LBUTTONUP, 0, $00020002);
    if not NetworkPage.Values[CloudCandidatesIndex] then RaiseException('Click did not enable cloud candidates');
    { 快速连点：第二下到达的是 WM_LBUTTONDBLCLK，应当同样切换一次。 }
    SendMessage(LabelControl.Handle, WM_LBUTTONDOWN, 1, $00020002);
    SendMessage(LabelControl.Handle, WM_LBUTTONUP, 0, $00020002);
    SendMessage(LabelControl.Handle, WM_LBUTTONDBLCLK, 1, $00020002);
    SendMessage(LabelControl.Handle, WM_LBUTTONUP, 0, $00020002);
    if not NetworkPage.Values[CloudCandidatesIndex] then RaiseException('Double click did not toggle twice');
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
