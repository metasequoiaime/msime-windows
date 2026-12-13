{ Keep the owner-drawn checklist item on one line. The disclosure stays clickable,
  but Windows no longer has to repaint wrapped checkbox text on a focus change. }
procedure CloudDisclosureClick(Sender: TObject);
begin
  NetworkPage.Values[CloudCandidatesIndex] := not NetworkPage.Values[CloudCandidatesIndex];
end;

const
  LB_GETITEMHEIGHT = $01A1;

procedure CreateNetworkPage(AfterID: Integer);
var
  Disclosure: TNewStaticText;
begin
  NetworkPage := CreateInputOptionPage(
    AfterID, '联网功能', '选择安装后哪些功能可以联网',
    '拼音切分、候选排序和词频学习全部在本机完成，不联网。' + #13#10 +
    '下面这一项是唯一一个装完就会生效的联网功能。AI 联想、候选翻译、语音输入都需要你自己填入 API token 之后才会发出任何请求。' + #13#10#13#10 +
    '安装后随时可以在「设置 → 输入」里改变这个选择。',
    False, False);
  CloudCandidatesIndex := NetworkPage.Add('启用云候选');
  NetworkPage.Values[CloudCandidatesIndex] := True;
  NetworkPage.CheckListBox.Anchors := [akLeft, akTop, akRight];
  { MinItemHeight 只是下限，实际行高还取决于字体与 DPI。按列表量出的行高，
    再加上边框（Height - ClientHeight）定高，避免高 DPI 下这一行被裁掉。 }
  NetworkPage.CheckListBox.Height :=
    SendMessage(NetworkPage.CheckListBox.Handle, LB_GETITEMHEIGHT, 0, 0) +
    NetworkPage.CheckListBox.Height - NetworkPage.CheckListBox.ClientHeight;

  Disclosure := TNewStaticText.Create(NetworkPage);
  Disclosure.Parent := NetworkPage.Surface;
  Disclosure.AutoSize := False;
  Disclosure.WordWrap := True;
  Disclosure.ShowAccelChar := False;
  { 18 是复选框加间距的宽度，相对列表左边缘缩进，让说明大致对齐勾选项文字。 }
  Disclosure.Left := NetworkPage.CheckListBox.Left + ScaleX(18);
  Disclosure.Top := NetworkPage.CheckListBox.Top + NetworkPage.CheckListBox.Height;
  Disclosure.Width := NetworkPage.SurfaceWidth - Disclosure.Left;
  Disclosure.Caption := '输入过程中把当前正在输入的拼写通过 HTTPS 发送给 Google 的 input-tools 服务' +
    '（inputtools.google.com），换回一条额外候选。已上屏的文本、词库内容和学习到的词频都不会发送。';
  Disclosure.AdjustHeight;
  Disclosure.Anchors := [akLeft, akTop, akRight];
  Disclosure.OnClick := @CloudDisclosureClick;
  { 快速连点时第二下是 WM_LBUTTONDBLCLK，只触发 OnDblClick 不触发 OnClick，
    两个都接上，连点两下才会切换两次。 }
  Disclosure.OnDblClick := @CloudDisclosureClick;
end;
