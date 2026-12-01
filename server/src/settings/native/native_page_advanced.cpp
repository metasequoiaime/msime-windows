#include "settings/native/native_page_help_widgets.h"
#include "msime_i18n/i18n.h"
#include "settings/profile_icon.h"

#include <shobjidl.h>

#include <filesystem>
#include <regex>

using Microsoft::WRL::ComPtr;

// 高级：系统层面的开关（默认输入法、输入法图标、游戏兼容名称）、网络代理、DR Dict 词典联动、输入法进程与日志、
// 用户数据备份。
// 前四块原在「帮助」页（partials/help-settings.html + default-ime.ts / game-compat.ts），其余原在「关于」页
// （partials/about-settings.html）。
namespace native_settings
{
namespace
{
constexpr wchar_t kProxyHint[] = L"仅支持 HTTP 代理";

bool IsValidProxyServer(const std::wstring &value)
{
    static const std::wregex pattern(LR"(^(?:http://)?(\[[0-9a-f:.]+\]|[a-z0-9._-]+):(\d{1,5})/*$)", std::regex::icase);
    std::wstring trimmed = value;
    trimmed.erase(0, trimmed.find_first_not_of(L" \t"));
    trimmed.erase(trimmed.find_last_not_of(L" \t") + 1);
    std::wsmatch match;
    if (!std::regex_match(trimmed, match, pattern))
        return false;
    const int port = std::stoi(match[2].str());
    return port >= 1 && port <= 65535;
}

std::wstring Trim(std::wstring text)
{
    text.erase(0, text.find_first_not_of(L" \t\r\n"));
    const size_t end = text.find_last_not_of(L" \t\r\n");
    text.erase(end == std::wstring::npos ? 0 : end + 1);
    return text;
}

std::shared_ptr<Label> Description(std::wstring text)
{
    return MakeDescription(std::move(text));
}

CssButton::Style DefaultImeButtonStyle(bool primary)
{
    // .default-ime-button: min-width 92px, padding 7px 14px, 13px, radius 6px.
    CssButton::Style style;
    style.look = primary ? CssButton::Look::Accent : CssButton::Look::Secondary;
    style.minWidth = 92.0f;
    style.paddingX = 14.0f;
    style.paddingY = 7.0f;
    style.fontSize = 13.0f;
    style.transitionMs = 150.0;
    style.pressShift = true;
    return style;
}

// `.default-ime-status[data-kind]`
void SetStatus(Label &label, const std::wstring &message, const char *kind)
{
    label.SetText(message);
    if (std::string(kind) == "success")
        label.SetRole(TextRole::Accent);
    else if (std::string(kind) == "error")
        label.SetRole(TextRole::Danger);
    else
        label.SetRole(TextRole::Muted);
}

// `label.network-proxy-server`: 12px/500 caption over the input, gap 7px, max 360px.
std::shared_ptr<Column> FieldWithCaption(const std::wstring &caption, const std::shared_ptr<StyledInput> &input)
{
    auto column = std::make_shared<Column>(7.0f);
    column->Add(MakeLabel(caption, DocStyle(12.0f, DWRITE_FONT_WEIGHT_MEDIUM), TextRole::Secondary));
    column->Add(input);
    column->SetMaxWidth(360.0f);
    return column;
}

// Re-queries a system status whenever the help page comes back into view or the window
// regains focus (the user may just have returned from the system settings).
class VisibilityWatch
{
  public:
    VisibilityWatch(HWND hwnd, std::function<bool()> visible, std::function<void()> refresh)
        : visible_(std::move(visible)), refresh_(std::move(refresh)), timer_(hwnd, 400, [this, hwnd]() {
              const bool now = visible_() && IsWindowVisible(hwnd) && GetForegroundWindow() == hwnd;
              if (now && !was_)
                  refresh_();
              was_ = now;
          })
    {
    }

  private:
    std::function<bool()> visible_;
    std::function<void()> refresh_;
    bool was_ = true;
    UiTimer timer_;
};

struct BackupState
{
    std::shared_ptr<Button> export_button;
    std::shared_ptr<Button> import_button;
    bool busy = false;
};

void SetBackupBusy(const std::shared_ptr<BackupState> &state, const bool busy)
{
    if (!state)
        return;
    state->busy = busy;
    if (state->export_button)
        state->export_button->SetDisabled(busy);
    if (state->import_button)
        state->import_button->SetDisabled(busy);
}

std::filesystem::path PickBackupDestination(HWND owner)
{
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return {};
    const COMDLG_FILTERSPEC filters[] = {
        {msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_0cf88931), L"*.zip"},
        {msime::i18n::trw(msime::i18n::StringId::common_all_files), L"*.*"}};
    dialog->SetFileTypes(ARRAYSIZE(filters), filters);
    dialog->SetDefaultExtension(L"zip");
    dialog->SetFileName(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_e1dcf21d));
    dialog->SetTitle(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_86773005));
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options)))
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT | FOS_PATHMUSTEXIST);
    ComPtr<IShellItem> item;
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item)))
        return {};
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return {};
    const std::filesystem::path selected = path;
    CoTaskMemFree(path);
    return selected;
}

std::filesystem::path PickBackupSource(HWND owner)
{
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return {};
    const COMDLG_FILTERSPEC filters[] = {
        {msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_0cf88931), L"*.zip"},
        {msime::i18n::trw(msime::i18n::StringId::common_all_files), L"*.*"}};
    dialog->SetFileTypes(ARRAYSIZE(filters), filters);
    dialog->SetTitle(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_86dab44b));
    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options)))
        dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST);
    ComPtr<IShellItem> item;
    if (FAILED(dialog->Show(owner)) || FAILED(dialog->GetResult(&item)))
        return {};
    PWSTR path = nullptr;
    if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
        return {};
    const std::filesystem::path selected = path;
    CoTaskMemFree(path);
    return selected;
}

struct AdvancedState
{
    // default IME
    std::shared_ptr<CssButton> setDefault;
    std::shared_ptr<Label> defaultStatus;
    std::map<std::string, std::string> defaultPending;
    // game compat
    std::shared_ptr<CheckOption> compatEnabled;
    std::shared_ptr<StyledInput> compatName;
    std::shared_ptr<CssButton> compatApply;
    std::shared_ptr<Label> compatStatus;
    std::map<std::string, std::string> compatPending;
    std::wstring compatDefaultName = msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_13517926);
    // profile icon
    RadioGroup iconChoices;
    std::shared_ptr<Hideable> iconCustomTile;
    std::shared_ptr<BitmapImage> iconCustomImage;
    std::shared_ptr<CssButton> iconApply;
    std::shared_ptr<CssButton> iconImport;
    std::shared_ptr<Label> iconStatus;
    std::map<std::string, std::string> iconPending;
    std::string iconCurrent;
    // proxy
    RadioGroup proxyModes;
    std::shared_ptr<StyledInput> proxyServer;
    std::shared_ptr<Label> proxyStatus;
    std::string proxyMode = "system";
    bool proxyInvalid = false;
    std::unique_ptr<VisibilityWatch> watch;
    // user data backup
    std::shared_ptr<BackupState> backup;
};

std::wstring DescribeDefaultIme(const Json &response)
{
    if (response.value("isDefault", false))
        return msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_3c992e3b);
    if (response.contains("enabled") && response["enabled"].is_boolean() && !response["enabled"].get<bool>())
        return msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_68b24be4);
    return msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_b27e9d0b);
}

std::wstring DescribeProfileIcon(const Json &response)
{
    const std::string icon = response.value("icon", std::string());
    const std::wstring iconFile = Widen(response.value("iconFile", std::string()));
    if (iconFile.empty())
        return msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_48c739f9);
    // A recorded choice whose file is not the registered one: a development registration or a repair install
    // registered the profile without reading the record (Register.cpp falls back when the file is missing).
    if (icon != profile_icon::kDefaultChoice && iconFile.find(L"MetasequoiaImeTip-") == std::wstring::npos)
        return msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_47c695bc);
    if (icon == profile_icon::kCustomChoice)
        return msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_f611ec2e);
    if (const profile_icon::Builtin *builtin = profile_icon::FindBuiltin(icon))
        return std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_9f424d30)) + builtin->label +
               L"」";
    return std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_91338476)) + iconFile;
}

std::wstring DescribeGameCompat(const Json &response)
{
    const std::wstring name = Widen(response.value("name", std::string()));
    const std::wstring registeredName = Widen(response.value("registeredName", std::string()));
    const std::wstring registered =
        registeredName.empty()
            ? L""
            : std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_5ec1346f)) + registeredName;
    if (!response.value("enabled", false))
        return registered.empty()
                   ? msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_8bb38ef0)
                   : std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_ec5b73dc)) + registered;
    if (!name.empty() && !registeredName.empty() && name != registeredName)
        return std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_fc7d6226)) + name +
               std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_da1125d7)) + registeredName +
               std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_10d755ae));
    return registered.empty()
               ? msime::i18n::trw(msime::i18n::StringId::settings_dict_s_25d28431)
               : std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_0cfa9f5f)) + registered;
}

void RefreshProxyState(AdvancedState &state)
{
    const bool custom = state.proxyMode == "custom";
    state.proxyServer->SetDisabled(!custom);
    if (custom && Trim(state.proxyServer->GetText()).empty())
    {
        state.proxyStatus->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_d34ced60));
        state.proxyStatus->SetRole(TextRole::Danger);
    }
    else if (!state.proxyInvalid)
    {
        state.proxyStatus->SetText(kProxyHint);
        state.proxyStatus->SetRole(TextRole::Muted);
    }
}
} // namespace

VisualPtr BuildAdvancedPage(PageContext &context)
{
    PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_advanced));
    SettingsModel *model = &context.model;
    auto state = std::make_shared<AdvancedState>();

    // 默认输入法
    {
        auto left = std::make_shared<Column>(0.0f);
        left->Add(MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_9f806d7b)));
        left->Add(Description(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_316bbfec)));
        state->defaultStatus = Description(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_481ee2d4));
        state->defaultStatus->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        left->Add(state->defaultStatus);
        state->setDefault = std::make_shared<CssButton>(
            msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_536a009a), DefaultImeButtonStyle(true));
        state->setDefault->SetDisabled(true);
        auto system = std::make_shared<CssButton>(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_e976eab5),
                                                  DefaultImeButtonStyle(false));
        auto actions = std::make_shared<Row>(8.0f);
        actions->Add(state->setDefault);
        actions->Add(system);
        auto row = std::make_shared<Row>(20.0f);
        row->Add(left, 1.0f);
        row->Add(actions);
        page.AddSection(row)->SetMargin({0.0f, 0.0f, 0.0f, 24.0f});

        std::weak_ptr<AdvancedState> weak = state;
        const auto post = [model, weak](const std::string &action) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const std::string id = model->NewRequestId("default-ime");
            locked->defaultPending[id] = action;
            model->Post("defaultImeRequest", Json{{"requestId", id}, {"action", action}});
        };
        state->setDefault->SetOnClick([weak, post]() {
            if (auto locked = weak.lock())
            {
                locked->setDefault->SetDisabled(true);
                locked->setDefault->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_884663b4));
                SetStatus(*locked->defaultStatus, msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_884663b4),
                          "idle");
            }
            post("setDefault");
        });
        system->SetOnClick([post]() { post("openSystemSettings"); });
        context.OnMessage("defaultImeResponse", [weak](const Json &response) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const auto it = locked->defaultPending.find(response.value("requestId", std::string()));
            if (it == locked->defaultPending.end())
                return;
            const std::string action = it->second;
            locked->defaultPending.erase(it);
            const bool isDefault = response.value("isDefault", false);
            if (action == "setDefault")
                locked->setDefault->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_536a009a));
            locked->setDefault->SetDisabled(isDefault);
            const std::wstring message = Widen(response.value("message", std::string()));
            if (action == "setDefault" && !response.value("ok", false))
                SetStatus(*locked->defaultStatus,
                          message.empty() ? msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_0dd15936)
                                          : message,
                          "error");
            else if (action == "setDefault")
                SetStatus(*locked->defaultStatus, message.empty() ? DescribeDefaultIme(response) : message, "success");
            else
                SetStatus(*locked->defaultStatus, DescribeDefaultIme(response), isDefault ? "success" : "idle");
        });
    }

    // 输入法图标（Win+Space 切换列表里的那个）
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_dbb6f66d),
                              msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_feb530af)));
        column->Add(Description(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_c2fe4566)));
        // Windows caches the profile icon in explorer; nothing short of restarting it picks up the new file.
        auto restartHint = Description(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_799aef7f));
        restartHint->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        column->Add(restartHint);
        auto tiles = std::make_shared<Row>(24.0f);
        tiles->SetWrap(true, 12.0f);
        tiles->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        const auto makeTile = [](std::shared_ptr<BitmapImage> image, std::shared_ptr<RadioOption> radio) {
            auto tile = std::make_shared<Column>(6.0f);
            image->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
            // Centre the 40px icon over the radio ring: the ring sits 5px in and is 20px wide, so its
            // centre is 15px from the tile's left edge, 5px left of the icon's.
            image->SetMargin({-5.0f, 0.0f, 0.0f, 0.0f});
            tile->Add(image);
            radio->SetInnerPadding({0.0f, 4.0f, 4.0f, 4.0f});
            tile->Add(radio);
            return tile;
        };
        for (const profile_icon::Builtin &builtin : profile_icon::Builtins())
        {
            // BitmapImage decodes on first paint, so building the page for the search index stays cheap.
            auto image = std::make_shared<BitmapImage>(AssetPath(builtin.asset), 40.0f, 40.0f);
            tiles->Add(makeTile(image, state->iconChoices.Add(builtin.label, builtin.id)));
        }
        // The current custom icon, read from where the elevated helper put it; only shown while it is in use.
        state->iconCustomImage = std::make_shared<BitmapImage>(L"", 40.0f, 40.0f);
        state->iconCustomTile = std::make_shared<Hideable>(
            makeTile(state->iconCustomImage,
                     state->iconChoices.Add(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_c493338e),
                                            profile_icon::kCustomChoice)),
            false);
        tiles->Add(state->iconCustomTile);
        state->iconChoices.SetValue(profile_icon::kDefaultChoice);
        column->Add(tiles);

        state->iconApply = std::make_shared<CssButton>(
            msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_4562024d), DefaultImeButtonStyle(true));
        state->iconApply->SetDisabled(true);
        state->iconImport = std::make_shared<CssButton>(
            msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_741f0510), DefaultImeButtonStyle(false));
        auto actions = std::make_shared<Row>(8.0f);
        actions->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        actions->Add(state->iconApply);
        actions->Add(state->iconImport);
        column->Add(actions);
        state->iconStatus = Description(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_481ee2d4));
        state->iconStatus->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        column->Add(state->iconStatus);
        page.AddSection(column)->SetMargin({0.0f, 0.0f, 0.0f, 24.0f});

        std::weak_ptr<AdvancedState> weak = state;
        const auto refreshApply = [weak]() {
            auto locked = weak.lock();
            if (!locked)
                return;
            bool busy = false;
            for (const auto &entry : locked->iconPending)
                busy = busy || entry.second != "status";
            const std::string &selected = locked->iconChoices.GetValue();
            // "custom" has nothing to apply by itself: picking a new image is what the import button is for.
            locked->iconApply->SetDisabled(busy || selected == locked->iconCurrent ||
                                           selected == profile_icon::kCustomChoice);
            locked->iconImport->SetDisabled(busy);
        };
        state->iconChoices.SetOnChanged([refreshApply](const std::string &) { refreshApply(); });
        const auto post = [model, weak, refreshApply](const std::string &action, Json extra) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const std::string id = model->NewRequestId("profile-icon");
            locked->iconPending[id] = action;
            Json data = {{"requestId", id}, {"action", action}};
            for (auto &[key, value] : extra.items())
                data[key] = value;
            refreshApply();
            model->Post("profileIconRequest", data);
        };
        state->iconApply->SetOnClick([weak, post]() {
            auto locked = weak.lock();
            if (!locked)
                return;
            locked->iconApply->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_2e519503));
            SetStatus(*locked->iconStatus, msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_75dbcfa5),
                      "idle");
            post("apply", Json{{"icon", locked->iconChoices.GetValue()}});
        });
        state->iconImport->SetOnClick([weak, post]() {
            if (auto locked = weak.lock())
                SetStatus(*locked->iconStatus, msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_c0f56ec6),
                          "idle");
            post("import", Json::object());
        });
        context.OnMessage("profileIconResponse", [weak, refreshApply](const Json &response) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const auto it = locked->iconPending.find(response.value("requestId", std::string()));
            if (it == locked->iconPending.end())
                return;
            const std::string action = it->second;
            locked->iconPending.erase(it);
            locked->iconApply->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_4562024d));
            const std::string icon = response.value("icon", std::string());
            const std::wstring iconFile = Widen(response.value("iconFile", std::string()));
            if (!icon.empty())
            {
                locked->iconCurrent = icon;
                locked->iconChoices.SetValue(icon);
            }
            const bool custom = icon == profile_icon::kCustomChoice;
            locked->iconCustomTile->SetVisible(custom);
            locked->iconCustomImage->SetPath(custom ? iconFile : std::wstring());
            refreshApply();
            const std::wstring message = Widen(response.value("message", std::string()));
            const bool ok = response.value("ok", false);
            if (response.value("cancelled", false))
                SetStatus(*locked->iconStatus, DescribeProfileIcon(response), "idle");
            else if (!ok)
                SetStatus(*locked->iconStatus,
                          message.empty() ? msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_dde6aea7)
                                          : message,
                          "error");
            else if (action != "status" && !message.empty())
                SetStatus(*locked->iconStatus,
                          message + std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_c8d02100)),
                          "success");
            else
                SetStatus(*locked->iconStatus, DescribeProfileIcon(response), "idle");
        });
    }

    // 游戏兼容
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_057857f1)));
        column->Add(Description(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_8b47f5e6)));
        column->Add(Description(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_ab8ce3e6)));
        state->compatEnabled =
            std::make_shared<CheckOption>(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_dcf41caf));
        state->compatEnabled->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        state->compatEnabled->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
        column->Add(state->compatEnabled);
        state->compatName =
            std::make_shared<StyledInput>(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_13517926), 12.0f);
        state->compatName->SetDisabled(true);
        auto field =
            FieldWithCaption(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_644bf8f9), state->compatName);
        state->compatApply = std::make_shared<CssButton>(
            msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_4562024d), DefaultImeButtonStyle(true));
        state->compatApply->SetDisabled(true);
        auto row = std::make_shared<Row>(20.0f);
        row->SetAlign(Row::Align::End);
        row->SetJustify(Row::Justify::SpaceBetween);
        row->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        row->Add(field);
        row->Add(state->compatApply);
        column->Add(row);
        state->compatStatus = Description(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_481ee2d4));
        state->compatStatus->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        column->Add(state->compatStatus);
        page.AddSection(column)->SetMargin({0.0f, 0.0f, 0.0f, 24.0f});

        std::weak_ptr<AdvancedState> weak = state;
        state->compatEnabled->SetOnChanged([weak](bool checked) {
            if (auto locked = weak.lock())
                locked->compatName->SetDisabled(!checked);
        });
        const auto post = [model, weak](const std::string &action, Json extra) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const std::string id = model->NewRequestId("game-compat");
            locked->compatPending[id] = action;
            Json data = {{"requestId", id}, {"action", action}};
            for (auto &[key, value] : extra.items())
                data[key] = value;
            model->Post("gameCompatRequest", data);
        };
        state->compatApply->SetOnClick([weak, post]() {
            auto locked = weak.lock();
            if (!locked)
                return;
            const bool enabled = locked->compatEnabled->IsChecked();
            locked->compatApply->SetDisabled(true);
            locked->compatApply->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_2e519503));
            SetStatus(*locked->compatStatus, msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_75dbcfa5),
                      "idle");
            Json extra = {{"enabled", enabled}};
            if (enabled)
            {
                std::wstring name = Trim(locked->compatName->GetText());
                if (name.empty())
                    name = locked->compatDefaultName;
                extra["name"] = Narrow(name.substr(0, 64));
            }
            post("apply", extra);
        });
        context.OnMessage("gameCompatResponse", [weak](const Json &response) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const auto it = locked->compatPending.find(response.value("requestId", std::string()));
            if (it == locked->compatPending.end())
                return;
            const std::string action = it->second;
            locked->compatPending.erase(it);
            const std::string defaultName = response.value("defaultName", std::string());
            if (!defaultName.empty())
                locked->compatDefaultName = Widen(defaultName);
            locked->compatName->SetPlaceholder(locked->compatDefaultName);
            if (response.contains("enabled") && response["enabled"].is_boolean())
                locked->compatEnabled->SetChecked(response["enabled"].get<bool>());
            if (response.contains("name") && response["name"].is_string())
                locked->compatName->SetText(Widen(response["name"].get<std::string>()));
            locked->compatName->SetDisabled(!locked->compatEnabled->IsChecked());
            locked->compatApply->SetDisabled(false);
            locked->compatApply->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_4562024d));
            const std::wstring message = Widen(response.value("message", std::string()));
            const bool ok = response.value("ok", false);
            if (action == "apply")
            {
                if (!ok)
                    SetStatus(*locked->compatStatus,
                              message.empty() ? msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_dde6aea7)
                                              : message,
                              "error");
                else if (!message.empty())
                    SetStatus(*locked->compatStatus,
                              message +
                                  std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_9feef61e)),
                              "success");
                else
                    SetStatus(*locked->compatStatus, DescribeGameCompat(response), "success");
                return;
            }
            if (!ok)
                SetStatus(*locked->compatStatus,
                          message.empty() ? msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_c98d1953)
                                          : message,
                          "error");
            else
                SetStatus(*locked->compatStatus, DescribeGameCompat(response),
                          response.value("enabled", false) ? "success" : "idle");
        });
    }

    // 网络代理
    {
        auto column = std::make_shared<Column>(0.0f);
        column->Add(MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_b046fe27)));
        column->Add(Description(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_45855d80)));
        auto options = std::make_shared<Column>(0.0f);
        options->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        const std::pair<const char *, const wchar_t *> modes[] = {
            {"system", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_b6118ba7)},
            {"none", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_602c69b8)},
            {"custom", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_74d6da6e)}};
        for (size_t i = 0; i < std::size(modes); ++i)
        {
            if (i > 0)
                options->Add(std::make_shared<Divider>(Divider::Kind::Option));
            auto radio = state->proxyModes.Add(modes[i].second, modes[i].first);
            radio->SetInnerPadding({4.0f, 8.0f, 4.0f, 8.0f});
            radio->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
            options->Add(radio);
        }
        state->proxyModes.SetValue("system");
        column->Add(options);
        state->proxyServer = std::make_shared<StyledInput>(L"127.0.0.1:7890", 12.0f);
        auto field =
            FieldWithCaption(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_903f8d36), state->proxyServer);
        field->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        column->Add(field);
        state->proxyStatus = Description(kProxyHint);
        state->proxyStatus->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        column->Add(state->proxyStatus);
        page.AddSection(column);

        std::weak_ptr<AdvancedState> weak = state;
        state->proxyModes.SetOnChanged([model, weak](const std::string &value) {
            auto locked = weak.lock();
            if (!locked)
                return;
            locked->proxyMode = value;
            model->Update("network.proxy_mode", value);
            RefreshProxyState(*locked);
        });
        state->proxyServer->SetOnCommit([model, weak](const std::wstring &text) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const std::wstring value = Trim(text);
            if (!value.empty() && !IsValidProxyServer(value))
            {
                locked->proxyInvalid = true;
                locked->proxyServer->SetInvalid(true);
                locked->proxyStatus->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_c02f3c97));
                locked->proxyStatus->SetRole(TextRole::Danger);
                return;
            }
            locked->proxyInvalid = false;
            locked->proxyServer->SetInvalid(false);
            model->Update("network.proxy_server", Narrow(value));
            RefreshProxyState(*locked);
        });
        context.OnConfig([model, weak]() {
            auto locked = weak.lock();
            if (!locked)
                return;
            const std::string mode = model->GetString("network.proxy_mode");
            if (mode == "system" || mode == "none" || mode == "custom")
            {
                locked->proxyMode = mode;
                locked->proxyModes.SetValue(mode);
            }
            if (const Json *server = model->Find("network.proxy_server");
                server && server->is_string() && !locked->proxyServer->IsFocused())
            {
                locked->proxyServer->SetText(Widen(server->get<std::string>()));
                locked->proxyInvalid = false;
                locked->proxyServer->SetInvalid(false);
            }
            RefreshProxyState(*locked);
        });
        RefreshProxyState(*state);
    }

    // DR Dict 词典联动：总开关管候选右键菜单的「查词典」，两个快捷键各自另有开关，总开关关着时置灰。
    {
        auto candidateHotkey = BindToggle(context, "dr_dict.lookup_candidate_ctrl_shift_enter");
        auto preeditHotkey = BindToggle(context, "dr_dict.lookup_preedit_ctrl_alt_enter");
        auto englishBrief = BindToggle(context, "dr_dict.english_popup");
        page.AddSection(MakeRows({
            MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_a72a1cd0),
                    msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_17d19b97),
                    BindToggle(context, "dr_dict.enabled")),
            MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_811b3370),
                    msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_c25cb547), candidateHotkey),
            MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_c7e0b44c),
                    msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_0464ac3e), preeditHotkey),
            MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_e38f65e3),
                    msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_474c469d), englishBrief),
        }));
        SettingsModel *dictModel = &context.model;
        std::weak_ptr<ToggleSwitch> weakCandidate = candidateHotkey;
        std::weak_ptr<ToggleSwitch> weakPreedit = preeditHotkey;
        std::weak_ptr<ToggleSwitch> weakBrief = englishBrief;
        context.OnConfig([dictModel, weakCandidate, weakPreedit, weakBrief]() {
            const bool disabled = !dictModel->GetBool("dr_dict.enabled");
            if (auto toggle = weakCandidate.lock())
                toggle->SetDisabled(disabled);
            if (auto toggle = weakPreedit.lock())
                toggle->SetDisabled(disabled);
            if (auto toggle = weakBrief.lock())
                toggle->SetDisabled(disabled);
        });
    }

    // 输入法进程与设置窗口
    {
        Dropdown::Options linger;
        linger.minWidth = 150.0f;
        linger.matchToggleWidth = true;
        auto restart = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_385c272e),
                                                ButtonKind::Secondary);
        std::weak_ptr<Button> weakRestart = restart;
        restart->SetOnClick([model, weakRestart]() {
            // 重启由 Watchdog 执行。按钮在收到宿主的 restartServerDone 之前保持禁用，
            // 防止连点排队；这里不自己起定时器，窗口隐藏时它会随窗口一起失效。
            auto button = weakRestart.lock();
            if (!button || button->IsDisabled())
                return;
            button->SetDisabled(true);
            button->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_ce2d2904));
            model->Post("restartServer");
        });
        context.OnMessage("restartServerDone", [weakRestart](const Json &) {
            if (auto button = weakRestart.lock())
            {
                button->SetDisabled(false);
                button->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_385c272e));
            }
        });
        page.AddSection(MakeRows({
            MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_b5476773),
                    msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_fc82ce7e), restart),
            MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_7c76f38b),
                    msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_d9b47b7d),
                    BindDropdown(
                        context, "appearance.settings_window_linger",
                        Options({{"off", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_9477c41c)},
                                 {"1m", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_05832bda)},
                                 {"5m", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_8c3a079a)},
                                 {"10m", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_a06a86d8)},
                                 {"30m", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_f83df1e0)},
                                 {"60m", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_c8fb1c7a)},
                                 {"forever", msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_fb41f3de)}}),
                        linger)),
        }));
    }

    page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_72d04e5c),
                            msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_84b3a87a),
                            BindToggle(context, "appearance.settings_launch_animation")));
    page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_0a3175f5),
                            msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_7ab0daa4),
                            BindToggle(context, "general.diagnostic_log")));
    page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_7acfe402),
                            msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_175d69f5),
                            BindToggle(context, "general.tsf_diagnostic_log")));
    {
        auto openLogs = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_e153b1be),
                                                 ButtonKind::Secondary);
        openLogs->SetOnClick([model]() { model->Post("openLogDirectory"); });
        page.AddSection(MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_01516b6c),
                                msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_a9214636), openLogs));
    }
    // 用户数据备份：导出不停 Server，导入先完整校验再停机应用。
    {
        auto backup = std::make_shared<BackupState>();
        state->backup = backup;
        auto export_button = std::make_shared<Button>(
            msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_aa093cf6), ButtonKind::Secondary);
        auto import_button = std::make_shared<Button>(
            msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_d4b4b049), ButtonKind::Secondary);
        backup->export_button = export_button;
        backup->import_button = import_button;
        auto include_models = std::make_shared<ToggleSwitch>(true);
        const HWND owner = context.host.Hwnd();
        std::weak_ptr<BackupState> weak_backup = backup;
        export_button->SetOnClick([model, owner, weak_backup, include_models]() {
            const std::shared_ptr<BackupState> current = weak_backup.lock();
            if (!current || current->busy)
                return;
            const std::filesystem::path destination = PickBackupDestination(owner);
            if (destination.empty())
                return;
            SetBackupBusy(current, true);
            model->Post("userDataBackupRequest", Json{{"action", "export"},
                                                      {"path", destination.u8string()},
                                                      {"includeModels", include_models->IsChecked()}});
        });
        import_button->SetOnClick([model, owner, weak_backup, host = &context.host]() {
            const std::shared_ptr<BackupState> current = weak_backup.lock();
            if (!current || current->busy)
                return;
            const std::filesystem::path source = PickBackupSource(owner);
            if (source.empty())
                return;
            host->Confirm(
                msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_ac3f370f),
                [model, weak_backup, source](bool confirmed) {
                    const std::shared_ptr<BackupState> current = weak_backup.lock();
                    if (!confirmed || !current || current->busy)
                        return;
                    SetBackupBusy(current, true);
                    model->Post("userDataBackupRequest", Json{{"action", "import"}, {"path", source.u8string()}});
                },
                msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_86dab44b),
                msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_6321aef3),
                msime::i18n::trw(msime::i18n::StringId::common_cancel));
        });
        context.OnMessage("userDataBackupDone", [weak_backup, host = &context.host](const Json &message) {
            const std::shared_ptr<BackupState> current = weak_backup.lock();
            if (!current)
                return;
            SetBackupBusy(current, false);
            const bool ok = message.contains("ok") && message["ok"].is_boolean() && message["ok"].get<bool>();
            const std::string text =
                message.contains("message") && message["message"].is_string()
                    ? message["message"].get<std::string>()
                    : std::string(ok ? msime::i18n::tr(msime::i18n::StringId::settings_sync_s_66c63401)
                                     : msime::i18n::tr(msime::i18n::StringId::settings_dict_s_09e424b5));
            host->ShowToast(Widen(text), ok);
        });
        page.AddSection(MakeRows({
            MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_86773005),
                    msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_0db3ef5b), export_button),
            MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_sync_s_7948ebc2),
                    msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_4fbd336b), include_models),
            MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_86dab44b),
                    msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_04dca00d), import_button),
        }));
    }

    // default-ime.ts / game-compat.ts: query when the page shows or the window regains focus.
    // 索引器会在页面被打开之前就建好它，所以构建期一次都不发；首次显示由 root 的 Attach 补上。
    std::weak_ptr<AdvancedState> weakState = state;
    const auto refresh_statuses = [model, weakState]() {
        auto locked = weakState.lock();
        if (!locked)
            return;
        bool busy = false;
        for (const auto &entry : locked->defaultPending)
            busy = busy || entry.second == "setDefault";
        if (!busy)
        {
            const std::string id = model->NewRequestId("default-ime");
            locked->defaultPending[id] = "status";
            model->Post("defaultImeRequest", Json{{"requestId", id}, {"action", "status"}});
        }
        busy = false;
        for (const auto &entry : locked->compatPending)
            busy = busy || entry.second == "apply";
        if (!busy)
        {
            const std::string id = model->NewRequestId("game-compat");
            locked->compatPending[id] = "status";
            model->Post("gameCompatRequest", Json{{"requestId", id}, {"action", "status"}});
        }
        busy = false;
        for (const auto &entry : locked->iconPending)
            busy = busy || entry.second != "status";
        if (!busy)
        {
            const std::string id = model->NewRequestId("profile-icon");
            locked->iconPending[id] = "status";
            model->Post("profileIconRequest", Json{{"requestId", id}, {"action", "status"}});
        }
    };
    auto root = std::make_shared<OwnerBox>(page.Build(), state, refresh_statuses);
    std::weak_ptr<msimeui::Visual> weakRoot = root;
    state->watch = std::make_unique<VisibilityWatch>(
        context.host.Hwnd(),
        [weakRoot]() {
            auto locked = weakRoot.lock();
            return locked && locked->GetParentVisual() != nullptr;
        },
        refresh_statuses);
    return root;
}
} // namespace native_settings
