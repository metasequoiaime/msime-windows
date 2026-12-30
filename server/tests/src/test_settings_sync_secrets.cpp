#include "settings/native/native_page_voice_fields.h"
#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_settings_controls.h"
#include "settings/native/native_settings_model.h"
#include "settings/native/native_settings_pages.h"
#include "tests/includes/settings_window_harness.h"
#include "tests/includes/test_framework.h"

#include <set>
#include <string>
#include <vector>

// 「数据同步」页：已保存的密码/密钥不回填到输入框；提交新值后清空输入框，
// 留空提交保持已保存的值，「清除」才把它删掉。
namespace
{
class NullHost : public native_settings::HostServices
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
    void ShowModal(native_settings::VisualPtr, std::function<void()>) override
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

using InputBox = native_settings::voice_fields::InputBox;

constexpr float kWidth = 800.0f;
constexpr float kHeight = 2000.0f;

std::vector<InputBox *> VisibleInputs(SettingsWindowHarness &window)
{
    std::vector<InputBox *> found;
    std::set<InputBox *> seen;
    for (float y = 0.0f; y < kHeight; y += 6.0f)
        for (float x = 0.0f; x < kWidth; x += 6.0f)
            for (msimeui::Visual *visual = window.VisualAt(x, y); visual; visual = visual->GetParentVisual())
                if (auto *box = dynamic_cast<InputBox *>(visual))
                {
                    if (seen.insert(box).second)
                        found.push_back(box);
                    break;
                }
    return found;
}

native_settings::Label *FindLabel(SettingsWindowHarness &window, const std::wstring &text)
{
    for (float y = 0.0f; y < kHeight; y += 6.0f)
        for (float x = 0.0f; x < kWidth; x += 6.0f)
            if (auto *label = dynamic_cast<native_settings::Label *>(window.VisualAt(x, y)))
                if (label->GetText() == text)
                    return label;
    return nullptr;
}

native_settings::CssButton *FindClearButton(SettingsWindowHarness &window, const native_settings::Label &label)
{
    const native_settings::RectF scope = label.GetBounds();
    std::set<native_settings::CssButton *> seen;
    for (float y = scope.y - 8.0f; y < scope.y + scope.height + 8.0f; y += 4.0f)
        for (float x = scope.x + scope.width; x < kWidth; x += 4.0f)
            if (auto *button = dynamic_cast<native_settings::CssButton *>(window.VisualAt(x, y)))
                if (seen.insert(button).second)
                    return button;
    return nullptr;
}

InputBox *InputBelow(SettingsWindowHarness &window, const native_settings::Label &label)
{
    const float anchor = label.GetBounds().y;
    InputBox *best = nullptr;
    float distance = 1e9f;
    for (auto *box : VisibleInputs(window))
    {
        const native_settings::RectF bounds = box->GetBounds();
        if (bounds.y <= anchor || bounds.y - anchor >= distance)
            continue;
        best = box;
        distance = bounds.y - anchor;
    }
    return best;
}
} // namespace

TEST_CASE(SyncPageNeverShowsStoredSecretsAndClearsInputAfterSaving)
{
    SettingsWindowHarness window(96.0f, {kWidth, kHeight});
    NullHost host(window.Window());
    static std::vector<std::string> sent;
    static native_settings::SettingsModel model([](const std::string &message) { sent.push_back(message); });
    static native_settings::PageContext context(model, host);
    sent.clear();
    const native_settings::Json sync = {{"backend", "webdav"},
                                        {"webdav_url", "https://dav.example.com/dav"},
                                        {"webdav_username", "user"},
                                        {"webdav_password", ""},
                                        {"webdav_password_set", true},
                                        {"s3_secret_key", ""},
                                        {"s3_secret_key_set", false},
                                        {"s3_path_style", false},
                                        {"enabled", false},
                                        {"include_models", false},
                                        {"keep_snapshots", 5}};
    model.Receive(native_settings::Json{{"type", "configSnapshot"}, {"data", {{"sync", sync}}}}.dump());
    window.SetRoot(native_settings::BuildSyncPage(context));
    window.Layout();
    REQUIRE(sent.empty());

    native_settings::Label *passwordLabel = FindLabel(window, L"密码");
    REQUIRE(passwordLabel != nullptr);
    InputBox *password = InputBelow(window, *passwordLabel);
    REQUIRE(password != nullptr);
    // 快照只发来“已保存”，输入框里不应该有明文。
    REQUIRE(password->GetText().empty());

    const native_settings::RectF field = password->GetBounds();
    window.Click(field.x + 20.0f, field.y + field.height * 0.5f);
    window.GiveWindowKeyboardFocus();
    // 留空提交不会把已保存的密码覆盖成空。
    window.Key(VK_RETURN);
    REQUIRE(sent.empty());

    for (const wchar_t ch : std::wstring(L"newsecret"))
        window.Type(ch);
    REQUIRE_EQ(password->GetText(), std::wstring(L"newsecret"));
    window.Key(VK_RETURN);
    REQUIRE_EQ(sent.size(), static_cast<size_t>(1));
    const native_settings::Json saved = native_settings::Json::parse(sent.front());
    REQUIRE(saved["type"] == "configUpdate");
    REQUIRE(saved["data"]["path"] == "sync.webdav_password");
    REQUIRE(saved["data"]["value"] == "newsecret");
    // 提交后输入框立刻清空，密码不会留在页面里。
    REQUIRE(password->GetText().empty());
    REQUIRE(model.GetBool("sync.webdav_password_set"));
    REQUIRE(model.GetString("sync.webdav_password").empty());

    native_settings::CssButton *clear = FindClearButton(window, *passwordLabel);
    REQUIRE(clear != nullptr);
    const native_settings::RectF button = clear->GetBounds();
    window.Click(button.x + button.width * 0.5f, button.y + button.height * 0.5f);
    REQUIRE_EQ(sent.size(), static_cast<size_t>(2));
    const native_settings::Json cleared = native_settings::Json::parse(sent.back());
    REQUIRE(cleared["type"] == "configUpdate");
    REQUIRE(cleared["data"]["path"] == "sync.webdav_password");
    REQUIRE(cleared["data"]["value"] == "");
    REQUIRE(password->GetText().empty());

    // 之后改别的设置只会重发本地快照，「清除」不能因此又回到已保存的样子。
    model.Update("sync.webdav_username", "other");
    window.Layout();
    REQUIRE(!model.GetBool("sync.webdav_password_set"));
    REQUIRE(FindClearButton(window, *passwordLabel) == nullptr);

    // 反过来，刚存下的密码在改别的设置之后仍然显示为已保存。
    const native_settings::RectF again = password->GetBounds();
    window.Click(again.x + 20.0f, again.y + again.height * 0.5f);
    for (const wchar_t ch : std::wstring(L"second"))
        window.Type(ch);
    window.Key(VK_RETURN);
    model.Update("sync.webdav_username", "third");
    window.Layout();
    REQUIRE(model.GetBool("sync.webdav_password_set"));
    REQUIRE(FindClearButton(window, *passwordLabel) != nullptr);
}
