{ Keep the owner-drawn checklist item on one line. The disclosure stays clickable,
  but Windows no longer has to repaint wrapped checkbox text on a focus change. }
procedure CloudDisclosureClick(Sender: TObject);
begin
  NetworkPage.Values[CloudCandidatesIndex] := not NetworkPage.Values[CloudCandidatesIndex];
end;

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
  NetworkPage.CheckListBox.Height := NetworkPage.CheckListBox.MinItemHeight + ScaleY(2);

  Disclosure := TNewStaticText.Create(NetworkPage);
  Disclosure.Parent := NetworkPage.Surface;
  Disclosure.AutoSize := False;
  Disclosure.WordWrap := True;
  Disclosure.ShowAccelChar := False;
  Disclosure.Left := ScaleX(18);
  Disclosure.Top := NetworkPage.CheckListBox.Top + NetworkPage.CheckListBox.Height;
  Disclosure.Width := NetworkPage.SurfaceWidth - Disclosure.Left;
  Disclosure.Caption := '输入过程中把当前正在输入的拼写通过 HTTPS 发送给 Google 的 input-tools 服务' +
    '（inputtools.google.com），换回一条额外候选。已上屏的文本、词库内容和学习到的词频都不会发送。';
  Disclosure.AdjustHeight;
  Disclosure.Anchors := [akLeft, akTop, akRight];
  Disclosure.OnClick := @CloudDisclosureClick;
end;
