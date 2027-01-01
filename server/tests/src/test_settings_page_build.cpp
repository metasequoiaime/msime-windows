#include "settings/native/native_settings_pages.h"
#include "settings/native/native_page_skin_common.h"
#include "tests/includes/settings_window_harness.h"
#include "tests/includes/test_framework.h"

#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace
{
using native_settings::HostServices;
using native_settings::PageContext;
using native_settings::SettingsModel;
using native_settings::VisualPtr;

class NullHost : public HostServices
{
  public:
    explicit NullHost(msimeui::Window &window) : window_(window)
    {
    }
    HWND Hwnd() const override
    {
        return nullptr;
    }
    msimeui::Window *Window() const override
    {
        return &window_;
    }
    void ShowToast(const std::wstring &, bool) override
    {
    }
    void Confirm(const std::wstring &, std::function<void(bool)>, const std::wstring &, const std::wstring &,
                 const std::wstring &) override
    {
    }
    void ShowModal(VisualPtr, std::function<void()>) override
    {
    }
    void CloseModal() override
    {
    }
    void NavigateTo(const std::string &) override
    {
    }
    void ScrollIntoView(const msimeui::Visual &) override
    {
    }

  private:
    msimeui::Window &window_;
};
} // namespace

// 设置窗口打开后，索引器会把还没被访问过的页面逐个建出来，只为收集搜索索引
// （native_settings_window.cpp 的 BuildPageAndIndex / IndexNextPage）。builder 因此只搭控件：
// 查词库、解码图片这类动作会为一张用户没打开的页面付出代价，失败时还会在无关页面上弹提示。
// 词典面板的首次查询就挂在页面 Attach 上，而不是构造函数。
TEST_CASE(BuildingEverySettingsPageSendsNoMessage)
{
    SettingsWindowHarness window(96.0f, {800.0f, 1200.0f});
    NullHost host(window.Window());
    std::vector<std::string> sent;
    SettingsModel model([&sent](const std::string &message) { sent.push_back(message); });
    PageContext context(model, host);

    std::vector<std::string> offenders;
    for (const native_settings::PageInfo &page : native_settings::Pages())
    {
        REQUIRE(page.build != nullptr);
        sent.clear();
        const VisualPtr visual = page.build(context);
        REQUIRE(visual != nullptr);
        // 建页面期间发给宿主的任何消息都意味着索引器替用户触发了它。一次列出全部违规页面，
        // 否则修掉一个才能看见下一个。
        if (!sent.empty())
            offenders.push_back(std::string(page.id) + " posted " + sent.front());
    }
    if (!offenders.empty())
    {
        std::string joined;
        for (const std::string &offender : offenders)
            joined += (joined.empty() ? "" : "; ") + offender;
        throw std::runtime_error(joined);
    }
}

// A skin card is one button covering its title and its preview. The preview holds a focusable
// candidate list, and Window dispatches a press to the focusable visual under the cursor, so
// the card must answer for focus as well as for hit testing. Otherwise the largest part of
// the card changes the preview's selected row and never selects the skin.
TEST_CASE(SettingsSkinCardKeepsThePressOverFocusableContent)
{
    for (float dpi : {96.0f, 144.0f})
    {
        SettingsWindowHarness window(dpi, {300.0f, 200.0f});
        auto card = std::make_shared<native_settings::skinpreview::PickCard>();
        auto inner = std::make_shared<native_settings::ToggleSwitch>(false);
        card->Add(inner);
        window.SetRoot(card);

        int activations = 0;
        card->SetOnActivate([&activations]() { ++activations; });

        const msimeui::RectF innerBounds = inner->GetBounds();
        REQUIRE(innerBounds.width > 0.0f);
        const float x = innerBounds.x + innerBounds.width * 0.5f;
        const float y = innerBounds.y + innerBounds.height * 0.5f;
        auto *scene = window.Window().GetScene();
        REQUIRE(scene->FindVisualAt({x, y}) == card.get());
        REQUIRE(scene->FindFocusableAt({x, y}) == card.get());

        window.GiveWindowKeyboardFocus();
        window.Click(x, y);
        REQUIRE_EQ(activations, 1);
        REQUIRE(!inner->IsChecked());
        window.Key(VK_RETURN);
        REQUIRE_EQ(activations, 2);
        window.Key(VK_SPACE);
        REQUIRE_EQ(activations, 3);

        // Releasing outside the card cancels the press, like every other button here.
        const POINT inside = window.Pixels(x, y);
        const POINT outside = window.Pixels(400.0f, 400.0f);
        REQUIRE(card->OnMouseDown(inside, 0));
        REQUIRE(card->OnMouseUp(outside, 0));
        REQUIRE_EQ(activations, 3);

        // The hidden harness window never holds the real keyboard focus, so the click only
        // made the card the focused visual; WM_SETFOCUS is what tells the card.
        window.GiveWindowKeyboardFocus();
        REQUIRE(card->ShowsFocus());

        // An unusable skin is not a focus target and takes no input.
        card->SetSelectable(false);
        REQUIRE(!card->IsFocusable());
        REQUIRE(!card->ShowsFocus());
        REQUIRE(scene->FindFocusableAt({x, y}) == nullptr);
        window.Key(VK_RETURN);
        REQUIRE_EQ(activations, 3);

        // The window still routes keys to the card, so once it is usable again Enter must
        // come with a visible focus ring rather than switch the skin unannounced.
        card->SetSelectable(true);
        REQUIRE(card->ShowsFocus());
        window.Key(VK_RETURN);
        REQUIRE_EQ(activations, 4);

        // A click on an unusable card neither activates it nor keeps the focus.
        card->SetSelectable(false);
        window.Click(x, y);
        window.Key(VK_RETURN);
        REQUIRE_EQ(activations, 4);
        card->SetSelectable(true);
        REQUIRE(!card->ShowsFocus());
    }
}

// Clicking a card posts the skin it shows, not the one above or below it. The press lands in
// the preview, the part of the card the candidate list would otherwise take.
TEST_CASE(SettingsSkinPageSwitchesSkinFromTheCard)
{
    SettingsWindowHarness window(96.0f, {800.0f, 1400.0f});
    NullHost host(window.Window());
    std::vector<std::string> sent;
    SettingsModel model([&sent](const std::string &message) { sent.push_back(message); });
    PageContext context(model, host);
    model.Receive(native_settings::Json{{"type", "configSnapshot"},
                                        {"data",
                                         {{"appearance",
                                           {{"candidate_skin", "fluent"},
                                            {"external_candidate_skins", native_settings::Json::array()},
                                            {"candidate_skin_catalog_scanned", true},
                                            {"candidate_skin_directory", "C:\\skins"}}}}}}
                      .dump());

    const VisualPtr page = native_settings::BuildSkinPage(context);
    window.SetRoot(page);
    sent.clear();

    std::vector<native_settings::skinpreview::PickCard *> cards;
    for (float y = 0.0f; y < 1400.0f; y += 4.0f)
    {
        auto *card = dynamic_cast<native_settings::skinpreview::PickCard *>(window.VisualAt(300.0f, y));
        if (card && (cards.empty() || cards.back() != card))
            cards.push_back(card);
    }
    REQUIRE(cards.size() >= 2);

    const msimeui::RectF bounds = cards[1]->GetBounds();
    const msimeui::PointF preview{300.0f, bounds.y + bounds.height - 55.0f};
    REQUIRE(window.Window().GetScene()->FindFocusableAt(preview) == cards[1]);
    window.Click(preview.x, preview.y);

    std::string picked;
    for (const std::string &raw : sent)
    {
        const native_settings::Json message = native_settings::Json::parse(raw, nullptr, false);
        if (message.is_object() && message.value("type", std::string()) == "configUpdate")
            picked = message["data"].value("value", std::string());
    }
    REQUIRE_EQ(picked, native_settings::skinpreview::BuiltinSkins()[1]);
    REQUIRE(cards[1]->IsActive());
    REQUIRE(!cards[0]->IsActive());
}

namespace
{
// Every label on the page that is laid out (shown) and contains `needle`.
bool PageShowsText(SettingsWindowHarness &window, float height, const std::wstring &needle)
{
    for (float y = 0.0f; y < height; y += 3.0f)
    {
        for (float x : {120.0f, 300.0f, 500.0f})
        {
            auto *label = dynamic_cast<native_settings::Label *>(window.VisualAt(x, y));
            if (label && label->GetText().find(needle) != std::wstring::npos)
                return true;
        }
    }
    return false;
}

std::vector<std::string> ConfigUpdatePaths(const std::vector<std::string> &sent)
{
    std::vector<std::string> paths;
    for (const std::string &raw : sent)
    {
        const native_settings::Json message = native_settings::Json::parse(raw, nullptr, false);
        if (message.is_object() && message.value("type", std::string()) == "configUpdate")
            paths.push_back(message["data"].value("path", std::string()) + "=" + message["data"]["value"].dump());
    }
    return paths;
}
} // namespace

// 「; 与 '」与分号辅助码引导键互斥：分号正当引导键时先说明勾选的后果；勾上后撤下分号引导键并提示撤下了什么，
// 取消勾选后提示消失。
TEST_CASE(InputPageSecondThirdSemicolonReleasesHelpcodeLeaderAndSaysSo)
{
    constexpr float kHeight = 14000.0f;
    SettingsWindowHarness window(96.0f, {800.0f, kHeight});
    NullHost host(window.Window());
    std::vector<std::string> sent;
    SettingsModel model([&sent](const std::string &message) { sent.push_back(message); });
    PageContext context(model, host);
    model.Receive(native_settings::Json{{"type", "configSnapshot"},
                                        {"data",
                                         {{"input", {{"schema", "shuangpin"}, {"second_third_semicolon_quote", false}}},
                                          {"helpcode",
                                           {{"shuangpin_helpcode", true},
                                            {"shuangpin_helpcode_direct", false},
                                            {"shuangpin_helpcode_trigger_backtick", false},
                                            {"shuangpin_helpcode_trigger_semicolon", true},
                                            {"shuangpin_helpcode_trigger_uppercase", false}}}}}}
                      .dump());
    window.SetRoot(native_settings::BuildInputPage(context));
    REQUIRE(PageShowsText(window, kHeight, L"勾选「; 与 '」会把分号从引导键里撤下"));
    REQUIRE(!PageShowsText(window, kHeight, L"已把分号从双拼辅助码的"));

    // 找到「; 与 '」：逐个点没勾的复选框，直到写出它的路径（之前点到的别的项不影响这条规则）。
    std::vector<native_settings::CheckOption *> checks;
    for (float y = 0.0f; y < kHeight; y += 4.0f)
    {
        auto *check = dynamic_cast<native_settings::CheckOption *>(window.VisualAt(300.0f, y));
        if (check && std::find(checks.begin(), checks.end(), check) == checks.end())
            checks.push_back(check);
    }
    native_settings::CheckOption *semicolonQuote = nullptr;
    for (native_settings::CheckOption *check : checks)
    {
        if (check->IsChecked())
            continue;
        sent.clear();
        const msimeui::RectF bounds = check->GetBounds();
        window.Click(bounds.x + bounds.width * 0.5f, bounds.y + bounds.height * 0.5f);
        const std::vector<std::string> paths = ConfigUpdatePaths(sent);
        if (!paths.empty() && paths.front() == "input.second_third_semicolon_quote=true")
        {
            semicolonQuote = check;
            break;
        }
    }
    REQUIRE(semicolonQuote != nullptr);
    const std::vector<std::string> expected = {"input.second_third_semicolon_quote=true",
                                               "helpcode.shuangpin_helpcode_trigger_semicolon=false"};
    REQUIRE(ConfigUpdatePaths(sent) == expected);
    REQUIRE(!model.GetBool("helpcode.shuangpin_helpcode_trigger_semicolon"));
    REQUIRE(PageShowsText(window, kHeight, L"已把分号从双拼辅助码的末尾引导键里撤下"));
    REQUIRE(PageShowsText(window, kHeight, L"末尾辅助码现在没有引导键"));
    REQUIRE(!PageShowsText(window, kHeight, L"勾选「; 与 '」会把分号从引导键里撤下"));

    // 取消勾选：提示消失；分号已不是引导键，也不再说明勾选的后果。
    const msimeui::RectF bounds = semicolonQuote->GetBounds();
    window.Click(bounds.x + bounds.width * 0.5f, bounds.y + bounds.height * 0.5f);
    REQUIRE(!model.GetBool("input.second_third_semicolon_quote"));
    REQUIRE(!PageShowsText(window, kHeight, L"已把分号从双拼辅助码的"));
    REQUIRE(!PageShowsText(window, kHeight, L"勾选「; 与 '」会把分号从引导键里撤下"));
}

// 选着不再附带码表的方案时，页面说明这一点和自己导入的办法；放了同名自定义码表后说明消失。
TEST_CASE(HelpcodePageExplainsRetiredScheme)
{
    constexpr float kHeight = 14000.0f;
    SettingsWindowHarness window(96.0f, {800.0f, kHeight});
    NullHost host(window.Window());
    std::vector<std::string> sent;
    SettingsModel model([&sent](const std::string &message) { sent.push_back(message); });
    PageContext context(model, host);
    const auto snapshot = [&model](const std::string &scheme, const native_settings::Json &custom) {
        model.Receive(native_settings::Json{{"type", "configSnapshot"},
                                            {"data",
                                             {{"helpcode",
                                               {{"shuangpin_helpcode_schema", scheme},
                                                {"quanpin_helpcode_schema", "ziranma"},
                                                {"custom_schemas", custom}}}}}}
                          .dump());
    };
    snapshot("lantian", native_settings::Json::array());
    window.SetRoot(native_settings::BuildHelpcodePage(context));
    snapshot("lantian", native_settings::Json::array());
    REQUIRE(PageShowsText(window, kHeight, L"「蓝天小雨点」的码表不再随安装包附带"));
    REQUIRE(PageShowsText(window, kHeight, L"lantian.txt"));

    snapshot("lantian", native_settings::Json::array({{{"id", "custom/lantian"}, {"name", "lantian"}}}));
    REQUIRE(!PageShowsText(window, kHeight, L"不再随安装包附带"));
    snapshot("ziranma", native_settings::Json::array());
    REQUIRE(!PageShowsText(window, kHeight, L"不再随安装包附带"));
}

// The recorded icon choice can be one the page no longer offers (the retired "logo-v2"). The page
// then selects the default icon rather than none, and leaves「应用」enabled to replace it.
TEST_CASE(AdvancedPageSelectsDefaultIconForRetiredChoice)
{
    constexpr float kHeight = 4000.0f;
    SettingsWindowHarness window(96.0f, {800.0f, kHeight});
    NullHost host(window.Window());
    std::vector<std::string> sent;
    SettingsModel model([&sent](const std::string &message) { sent.push_back(message); });
    PageContext context(model, host);
    window.SetRoot(native_settings::BuildAdvancedPage(context));

    std::string requestId;
    for (const std::string &raw : sent)
    {
        const native_settings::Json message = native_settings::Json::parse(raw, nullptr, false);
        if (message.is_object() && message.value("type", std::string()) == "profileIconRequest")
            requestId = message["data"].value("requestId", std::string());
    }
    REQUIRE(!requestId.empty());

    std::vector<native_settings::RadioOption *> radios;
    for (float y = 0.0f; y < kHeight && radios.size() < 2; y += 3.0f)
    {
        for (float x = 20.0f; x < 600.0f; x += 20.0f)
        {
            auto *radio = dynamic_cast<native_settings::RadioOption *>(window.VisualAt(x, y));
            if (radio && std::find(radios.begin(), radios.end(), radio) == radios.end())
                radios.push_back(radio);
        }
    }
    // The first two radios on the page are the icon choices: 水杉（默认）, 水杉（旧版）.
    REQUIRE_EQ(radios.size(), size_t{2});

    model.Receive(
        native_settings::Json{{"type", "profileIconResponse"},
                              {"requestId", requestId},
                              {"ok", true},
                              {"icon", "logo-v2"},
                              {"iconFile", "C:\\Windows\\System32\\IME\\MetasequoiaIME\\MetasequoiaImeTip-1.ico"}}
            .dump());
    REQUIRE(radios[0]->IsChecked());
    REQUIRE(!radios[1]->IsChecked());
    REQUIRE(PageShowsText(window, kHeight, L"当前使用的图标已不再提供"));
}

TEST_CASE(FloatingToolbarCheckboxesWriteTheirKeysInScreenOrder)
{
    SettingsWindowHarness window(96.0f, {800.0f, 3000.0f});
    NullHost host(window.Window());
    std::vector<std::string> sent;
    SettingsModel model([&sent](const std::string &message) { sent.push_back(message); });
    PageContext context(model, host);
    window.SetRoot(native_settings::BuildFloatingToolbarPage(context));
    sent.clear();

    std::vector<native_settings::CheckOption *> checks;
    for (float y = 0.0f; y < 3000.0f; y += 4.0f)
    {
        auto *check = dynamic_cast<native_settings::CheckOption *>(window.VisualAt(300.0f, y));
        if (check && std::find(checks.begin(), checks.end(), check) == checks.end())
            checks.push_back(check);
    }
    REQUIRE_EQ(checks.size(), size_t{7});

    for (native_settings::CheckOption *check : checks)
    {
        const msimeui::RectF bounds = check->GetBounds();
        window.Click(bounds.x + bounds.width * 0.5f, bounds.y + bounds.height * 0.5f);
    }

    std::vector<std::string> paths;
    for (const std::string &raw : sent)
    {
        const native_settings::Json message = native_settings::Json::parse(raw, nullptr, false);
        if (message.is_object() && message.value("type", std::string()) == "configUpdate")
            paths.push_back(message["data"].value("path", std::string()));
    }
    const std::vector<std::string> expected = {
        "general.floating_toolbar_fullwidth",       "general.floating_toolbar_punctuation",
        "general.floating_toolbar_character_set",   "general.floating_toolbar_emoji",
        "general.floating_toolbar_screen_keyboard", "general.floating_toolbar_handwriting",
        "general.floating_toolbar_settings",
    };
    REQUIRE(paths == expected);
}

TEST_CASE(FloatingToolbarEdgeHideToggleIsPresentAndWritesItsKey)
{
    SettingsWindowHarness window(96.0f, {800.0f, 3000.0f});
    NullHost host(window.Window());
    std::vector<std::string> sent;
    SettingsModel model([&sent](const std::string &message) { sent.push_back(message); });
    model.Receive(native_settings::Json{
        {"type", "configSnapshot"},
        {"data", {{"general", {{"floating_toolbar", true}, {"floating_toolbar_edge_hide", true}}}}}}
                      .dump());
    PageContext context(model, host);
    window.SetRoot(native_settings::BuildFloatingToolbarPage(context));
    window.Layout();
    sent.clear();

    REQUIRE(PageShowsText(window, 3000.0f, L"贴边自动收起隐藏"));
    REQUIRE(PageShowsText(window, 3000.0f, L"悬浮工具栏停靠右侧屏幕边缘时自动收起为拖动条"));

    native_settings::Label *title = nullptr;
    for (float y = 0.0f; y < 3000.0f && !title; y += 3.0f)
        for (float x : {120.0f, 300.0f, 500.0f})
            if (auto *label = dynamic_cast<native_settings::Label *>(window.VisualAt(x, y));
                label && label->GetText() == L"贴边自动收起隐藏")
            {
                title = label;
                break;
            }
    REQUIRE(title != nullptr);
    const msimeui::RectF label = title->GetBounds();
    native_settings::ToggleSwitch *edgeToggle = nullptr;
    for (float y = label.y - 12.0f; y < label.y + label.height + 12.0f && !edgeToggle; y += 2.0f)
        for (float x = label.x; x < 800.0f && !edgeToggle; x += 4.0f)
            edgeToggle = dynamic_cast<native_settings::ToggleSwitch *>(window.VisualAt(x, y));
    REQUIRE(edgeToggle != nullptr);
    REQUIRE(edgeToggle->IsChecked());

    const msimeui::RectF toggle = edgeToggle->GetBounds();
    window.Click(toggle.x + toggle.width * 0.5f, toggle.y + toggle.height * 0.5f);
    const std::vector<std::string> paths = ConfigUpdatePaths(sent);
    REQUIRE_EQ(paths.size(), size_t{1});
    REQUIRE(paths[0].rfind("general.floating_toolbar_edge_hide=", 0) == 0);
}

TEST_CASE(VoicePageKeptVolumeFollowsTheMuteSwitchAndWritesAnInteger)
{
    SettingsWindowHarness window(96.0f, {800.0f, 4000.0f});
    NullHost host(window.Window());
    static std::vector<std::string> sent;
    static SettingsModel model([](const std::string &message) { sent.push_back(message); });
    static PageContext context(model, host);
    window.SetRoot(native_settings::BuildVoicePage(context));
    const auto receive = [&window](bool mute) {
        native_settings::Json voice = {{"mute_system_audio", mute}, {"duck_volume_percent", 20}};
        model.Receive(native_settings::Json{{"type", "configSnapshot"}, {"data", {{"voice_input", voice}}}}.dump());
        window.Layout();
    };
    const auto find = [&window]() -> native_settings::Dropdown * {
        for (float y = 0.0f; y < 4000.0f; y += 6.0f)
            for (float x = 0.0f; x < 800.0f; x += 6.0f)
                if (auto *dropdown = dynamic_cast<native_settings::Dropdown *>(window.VisualAt(x, y)))
                    for (const auto &option : dropdown->GetOptions())
                        if (option.label == L"静音" && option.value == "0")
                            return dropdown;
        return nullptr;
    };

    receive(false);
    REQUIRE(find() == nullptr);
    receive(true);
    native_settings::Dropdown *kept = find();
    REQUIRE(kept != nullptr);
    REQUIRE_EQ(kept->GetValue(), std::string("20"));

    sent.clear();
    const msimeui::RectF toggle = kept->GetBounds();
    window.Click(toggle.x + 20.0f, toggle.y + toggle.height * 0.5f);
    window.GiveWindowKeyboardFocus();
    window.Key(VK_END);
    window.Key(VK_RETURN);
    REQUIRE_EQ(sent.size(), static_cast<size_t>(1));
    const native_settings::Json update = native_settings::Json::parse(sent.front());
    REQUIRE(update["data"]["path"] == "voice_input.duck_volume_percent");
    REQUIRE(update["data"]["value"].is_number_integer());
    REQUIRE(update["data"]["value"] == 90);
}

TEST_CASE(SettingsBrokenCustomShuangpinSchemaShowsItsReasonOnHover)
{
    SettingsWindowHarness window(96.0f, {800.0f, 4000.0f});
    NullHost host(window.Window());
    static SettingsModel model([](const std::string &) {});
    static PageContext context(model, host);
    window.SetRoot(native_settings::BuildInputPage(context));
    const std::wstring reason = L"音节 she 按 ee 输入时会被读成 e";
    native_settings::Json input = {{"schema", "shuangpin"}, {"shuangpin_schema", "xiaohe"}};
    input["custom_shuangpin_schemas"] = native_settings::Json::array(
        {{{"id", "custom/x"}, {"name", "my"}, {"error", native_settings::Narrow(reason)}}});
    model.Receive(native_settings::Json{{"type", "configSnapshot"}, {"data", {{"input", input}}}}.dump());
    window.Layout();

    native_settings::Dropdown *schemes = nullptr;
    for (float y = 0.0f; y < 4000.0f && !schemes; y += 6.0f)
        for (float x = 0.0f; x < 800.0f && !schemes; x += 6.0f)
            if (auto *dropdown = dynamic_cast<native_settings::Dropdown *>(window.VisualAt(x, y)))
                for (const auto &option : dropdown->GetOptions())
                    if (option.value == "custom/x")
                        schemes = dropdown;
    REQUIRE(schemes != nullptr);

    const msimeui::RectF toggle = schemes->GetBounds();
    const auto openMenu = [&] { window.Click(toggle.x + 20.0f, toggle.y + toggle.height * 0.5f); };
    openMenu();
    const float centre = toggle.x + toggle.width * 0.5f;
    msimeui::Visual *menu = window.VisualAt(centre, toggle.y + toggle.height + 20.0f);
    REQUIRE(menu != nullptr);
    const msimeui::RectF bounds = menu->GetBounds();
    window.Wheel(centre, bounds.y + 10.0f, -2400);

    const float grey = bounds.y + bounds.height - 10.0f;
    window.Move(centre, grey);
    REQUIRE(schemes->ShownToolTip() != nullptr);
    REQUIRE(schemes->ShownToolTip()->Text() == reason);
    const msimeui::RectF shown = schemes->ShownToolTip()->GetBounds();
    REQUIRE(shown.height > 0.0f);
    window.Move(centre, bounds.y + 10.0f);
    REQUIRE(schemes->ShownToolTip() == nullptr);

    window.Move(centre, grey);
    window.Window().DispatchImportedMessage(WM_RBUTTONUP, 0, MAKELPARAM(10, 3990));
    window.Layout();
    REQUIRE(schemes->ShownToolTip() == nullptr);
    window.Move(centre, grey);
    REQUIRE(schemes->ShownToolTip() == nullptr);

    openMenu();
    window.Wheel(centre, bounds.y + 10.0f, -2400);
    window.Move(centre, grey);
    REQUIRE(schemes->ShownToolTip() != nullptr);
    window.Key(VK_ESCAPE);
    REQUIRE(schemes->ShownToolTip() == nullptr);

    window.Key(VK_UP);
    REQUIRE(schemes->ShownToolTip() != nullptr);
    REQUIRE_EQ(schemes->ShownToolTip()->GetBounds().y, shown.y);
}

TEST_CASE(HandwritingPageSelectActionWritesConfigUpdate)
{
    SettingsWindowHarness window(96.0f, {800.0f, 1400.0f});
    NullHost host(window.Window());
    std::vector<std::string> sent;
    SettingsModel model([&sent](const std::string &message) { sent.push_back(message); });
    PageContext context(model, host);
    window.SetRoot(native_settings::BuildHandwritingPage(context));
    model.Receive(
        native_settings::Json{{"type", "configSnapshot"}, {"data", {{"handwriting", {{"select_action", "commit"}}}}}}
            .dump());
    window.Layout();
    sent.clear();

    native_settings::Dropdown *action = nullptr;
    for (float y = 0.0f; y < 1400.0f && !action; y += 6.0f)
    {
        for (float x = 0.0f; x < 800.0f && !action; x += 6.0f)
        {
            if (auto *dropdown = dynamic_cast<native_settings::Dropdown *>(window.VisualAt(x, y)))
            {
                for (const auto &option : dropdown->GetOptions())
                {
                    if (option.value == "commit" && option.label == L"直接上屏")
                    {
                        action = dropdown;
                        break;
                    }
                }
            }
        }
    }
    REQUIRE(action != nullptr);
    REQUIRE_EQ(action->GetValue(), std::string("commit"));

    const msimeui::RectF toggle = action->GetBounds();
    window.Click(toggle.x + 20.0f, toggle.y + toggle.height * 0.5f);
    window.GiveWindowKeyboardFocus();
    window.Key(VK_END);
    window.Key(VK_RETURN);
    REQUIRE_EQ(sent.size(), static_cast<size_t>(1));
    const native_settings::Json toCopy = native_settings::Json::parse(sent.front());
    REQUIRE(toCopy["data"]["path"] == "handwriting.select_action");
    REQUIRE(toCopy["data"]["value"] == "copy");

    // Snapshot arriving later updates the dropdown, and switching back to direct commit writes "commit".
    model.Receive(
        native_settings::Json{{"type", "configSnapshot"}, {"data", {{"handwriting", {{"select_action", "copy"}}}}}}
            .dump());
    window.Layout();
    REQUIRE_EQ(action->GetValue(), std::string("copy"));

    sent.clear();
    window.Click(toggle.x + 20.0f, toggle.y + toggle.height * 0.5f);
    window.GiveWindowKeyboardFocus();
    window.Key(VK_HOME);
    window.Key(VK_RETURN);
    REQUIRE_EQ(sent.size(), static_cast<size_t>(1));
    const native_settings::Json toCommit = native_settings::Json::parse(sent.front());
    REQUIRE(toCommit["data"]["path"] == "handwriting.select_action");
    REQUIRE(toCommit["data"]["value"] == "commit");
}
