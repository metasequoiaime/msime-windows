#include "settings/native/native_page_help_widgets.h"
#include "msime_i18n/i18n.h"

#include "msime_version.h"
#include "settings/native/native_settings_update_download.h"
#include "settings/update_channel.h"
#include "utils/network_proxy.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Window.h"

#include <shellapi.h>
#include <shobjidl.h>
#include <winhttp.h>

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <regex>
#include <thread>

// partials/about-settings.html + modules/about-settings.ts + modules/update-manifest.ts;
// styles in styles/modules/document-settings.css (.about-*).
namespace native_settings
{
namespace
{
constexpr char kUpdateManifestUrl[] = "https://msime.app/update.json";
constexpr char kReleasesPageUrl[] = "https://github.com/metasequoiaime/MSIME-Windows/releases";
constexpr char kDownloadMirrorPrefix[] = "https://dl.msime.app/gh/";
constexpr char kWebsiteUrl[] = "https://msime.app/";
constexpr char kLicenseUrl[] = "https://github.com/metasequoiaime/MSIME-Windows/blob/main/LICENSE";
constexpr char kPrivacyUrl[] = "https://github.com/metasequoiaime/MSIME-Windows/blob/main/PRIVACY.md";
// The version the page shows (partials/about-settings.html), sourced from version.txt.
constexpr char kShownVersion[] = "v" MSIME_PRODUCT_VERSION;

struct Version
{
    std::string display;
    std::vector<long> parts;
};

bool ParseVersion(const std::string &value, Version &version)
{
    static const std::regex pattern(R"(^\s*[vV]?(\d+(?:\.\d+)*)(?:[-+].*)?\s*$)");
    std::smatch match;
    if (!std::regex_match(value, match, pattern))
        return false;
    version.display = match[1].str();
    version.parts.clear();
    size_t start = 0;
    while (start <= version.display.size())
    {
        const size_t dot = version.display.find('.', start);
        version.parts.push_back(std::stol(version.display.substr(start, dot - start)));
        if (dot == std::string::npos)
            break;
        start = dot + 1;
    }
    return true;
}

int CompareVersions(const Version &left, const Version &right)
{
    const size_t length = std::max(left.parts.size(), right.parts.size());
    for (size_t i = 0; i < length; ++i)
    {
        const long l = i < left.parts.size() ? left.parts[i] : 0;
        const long r = i < right.parts.size() ? right.parts[i] : 0;
        if (l != r)
            return l < r ? -1 : 1;
    }
    return 0;
}

// 清单字段类型不对时 value() 会抛 type_error，设置窗口的消息处理不能让它逃出去。
std::string JsonStringOrEmpty(const nlohmann::json &object, const char *key)
{
    const auto it = object.find(key);
    return it != object.end() && it->is_string() ? it->get<std::string>() : std::string();
}

bool JsonBoolOr(const nlohmann::json &object, const char *key, const bool fallback)
{
    const auto it = object.find(key);
    return it != object.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

// GET over WinHTTP; empty on any failure. Runs on a worker thread.
std::string HttpGet(const std::string &url)
{
    const std::wstring wide = Widen(url);
    URL_COMPONENTS parts{sizeof(parts)};
    wchar_t host[256]{};
    wchar_t path[2048]{};
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts))
        return {};
    std::string body;
    // 和其它联网路径一致地走用户配置的代理。这里以前直接用 AUTOMATIC_PROXY，
    // 只认系统代理，[network] 里填的自定义代理被整个跳过：清单走了直连，安装包
    // 却走代理，两条路结果不同，表现为检查时好时坏。
    HINTERNET session = NetworkProxy::OpenWinHttpSession(L"MetasequoiaImeSettings/1.0");
    if (!session)
        return {};
    WinHttpSetTimeouts(session, 10000, 10000, 10000, 10000);
    HINTERNET connection = WinHttpConnect(session, host, parts.nPort, 0);
    HINTERNET request =
        connection
            ? WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
            : nullptr;
    if (request)
    {
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    }
    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (request && WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr, 0, 0, 0) &&
        WinHttpReceiveResponse(request, nullptr) &&
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status,
                            &statusSize, nullptr) &&
        status == 200)
    {
        DWORD available = 0;
        while (WinHttpQueryDataAvailable(request, &available) && available > 0 && body.size() < 1024 * 1024)
        {
            std::string chunk(available, '\0');
            DWORD read = 0;
            if (!WinHttpReadData(request, chunk.data(), available, &read) || read == 0)
                break;
            body.append(chunk.data(), read);
        }
    }
    if (request)
        WinHttpCloseHandle(request);
    if (connection)
        WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return body;
}

// `.about-link-row`: min-height 66px with a hairline under every row but the last.
class AboutRow : public msimeui::Panel
{
    // 内容超出 66px 时上下各留的空白（DIP），和行内文字到分割线的视觉距离相当。
    static constexpr float kRowPaddingY = 12.0f;

  public:
    AboutRow(VisualPtr left, VisualPtr right, bool last) : left_(std::move(left)), right_(std::move(right)), last_(last)
    {
        AddChild(left_);
        if (right_)
            AddChild(right_);
    }

    void SetOnClick(std::function<void()> handler, std::shared_ptr<Label> title)
    {
        onClick_ = std::move(handler);
        title_ = std::move(title);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        rightSize_ = right_ ? right_->MeasureInLayout(availableSize) : SizeF{};
        leftSize_ = left_->MeasureInLayout(
            {std::max(availableSize.width - (right_ ? rightSize_.width + 20.0f : 0.0f), 0.0f), availableSize.height});
        const float border = last_ ? 0.0f : CssBorder();
        // 单行内容在 66px 里垂直居中；内容一多（状态文字、「立即安装」按钮）就按内容撑高，
        // 但上下各留 kRowPaddingY，不能贴着上一条分割线或压到下一条上。
        const float content = std::max(leftSize_.height, rightSize_.height) + kRowPaddingY * 2.0f;
        return {availableSize.width, std::max(66.0f, content + border)};
    }

    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
        const float border = last_ ? 0.0f : CssBorder();
        const float height = finalRect.height - border;
        left_->ArrangeInLayout(
            {finalRect.x, finalRect.y + (height - leftSize_.height) * 0.5f, leftSize_.width, leftSize_.height});
        if (right_)
            right_->ArrangeInLayout({finalRect.x + finalRect.width - rightSize_.width,
                                     finalRect.y + (height - rightSize_.height) * 0.5f, rightSize_.width,
                                     rightSize_.height});
    }

    void Render(msimeui::DeviceResources &dr) override
    {
        if (title_)
        {
            // 颜色在这里取，换主题时也跟得上；但只在真的变了才设。Label::SetColor 每次都会
            // InvalidateVisual，在 Render 里无条件调用会让窗口刚画完又被标脏，陷入每秒上千帧
            // 的重绘循环——WM_PAINT 优先于 WM_TIMER，整个设置窗口的计时器都会因此饿死。
            const D2D1_COLOR_F color = hovered_ ? CurrentPalette().accentStrong : CurrentPalette().text;
            if (!titleColorSet_ || color.r != titleColor_.r || color.g != titleColor_.g || color.b != titleColor_.b ||
                color.a != titleColor_.a)
            {
                titleColor_ = color;
                titleColorSet_ = true;
                title_->SetColor(color);
            }
        }
        left_->Render(dr);
        if (right_)
            right_->Render(dr);
        if (!last_)
        {
            const float border = CssBorder();
            FillRect(dr, {bounds_.x, bounds_.y + bounds_.height - border, bounds_.width, border},
                     CurrentPalette().border);
        }
    }

    msimeui::Visual *FindVisualAt(const PointF &point) override
    {
        if (onClick_)
            return HitTest(point) ? this : nullptr;
        return msimeui::Panel::FindVisualAt(point);
    }

    bool OnMouseDown(const POINT &point, WPARAM) override
    {
        pressed_ = onClick_ && window_ && HitTest(window_->ClientPixelsToDips(point));
        return pressed_;
    }

    bool OnMouseUp(const POINT &point, WPARAM) override
    {
        if (!pressed_)
            return false;
        pressed_ = false;
        if (window_ && HitTest(window_->ClientPixelsToDips(point)) && onClick_)
        {
            // A handler that closes the dialog destroys this row and onClick_ mid-call.
            const auto handler = onClick_;
            handler();
        }
        return true;
    }

    void OnMouseEnter() override
    {
        hovered_ = true;
        InvalidateVisual();
    }

    void OnMouseLeave() override
    {
        hovered_ = false;
        pressed_ = false;
        InvalidateVisual();
    }

    HCURSOR GetCursor() const override
    {
        return LoadCursor(nullptr, onClick_ ? IDC_HAND : IDC_ARROW);
    }

  private:
    VisualPtr left_;
    VisualPtr right_;
    bool last_ = false;
    SizeF leftSize_ = {};
    SizeF rightSize_ = {};
    std::function<void()> onClick_;
    std::shared_ptr<Label> title_;
    // 上一次给标题设的颜色，见 Render。
    D2D1_COLOR_F titleColor_ = {};
    bool titleColorSet_ = false;
    bool hovered_ = false;
    bool pressed_ = false;
};

// `.about-mark`: 52px tile with the 32px logo.
class AboutMark : public msimeui::Visual
{
  public:
    SizeF Measure(const SizeF &) override
    {
        return {52.0f, 52.0f};
    }
    void Arrange(const RectF &finalRect) override
    {
        bounds_ = finalRect;
    }
    void Render(msimeui::DeviceResources &dr) override
    {
        const Palette &p = CurrentPalette();
        FillRounded(dr, bounds_, 11.0f, p.surfaceSunken);
        StrokeRounded(dr, bounds_, 11.0f, p.border, 1.0f);
        logo_.Arrange({bounds_.x + 10.0f, bounds_.y + 10.0f, 32.0f, 32.0f});
        logo_.Render(dr);
    }

  private:
    BitmapImage logo_{AssetPath(L"msime.png"), 32.0f, 32.0f};
};

CssButton::Style DialogButtonStyle(bool primary)
{
    // .about-dialog-button: min-width 76px, padding 7px 13px, radius 6px, 12px.
    CssButton::Style style;
    style.look = primary ? CssButton::Look::Accent : CssButton::Look::Secondary;
    style.minWidth = 76.0f;
    style.paddingX = 13.0f;
    style.paddingY = 7.0f;
    style.fontSize = 12.0f;
    return style;
}

struct AboutState
{
    std::shared_ptr<CssButton> check;
    // 后台已下载好安装包时出现在「自动下载更新」一行的「立即安装」。只有正式版才有。
    std::shared_ptr<CssButton> install;
    // 每秒读一次后台进度。放在这里是为了让它跟页面同生共死：页面根节点（OwnerBox）持有
    // AboutState，页面销毁时定时器随之析构并 KillTimer。放在局部变量里会在建页结束时就被
    // 析构，进度只在打开页面那一刻读一次。
    std::unique_ptr<UiTimer> progressTimer;
    std::shared_ptr<Label> status;
    std::shared_ptr<Hideable> statusBox;
};

// 收尾：恢复按钮，把结论写给用户看。下载版复用它。
inline void FinishUpdateDownload(const std::shared_ptr<AboutState> &state, const bool ok, const std::wstring &message)
{
    state->check->SetDisabled(false);
    state->check->SetText(msime::i18n::trw(msime::i18n::StringId::settings_about_s_a6df3858));
    if (state->install)
        state->install->SetDisabled(false);
    state->status->SetText(message);
    state->status->SetRole(ok ? TextRole::Accent : TextRole::Danger);
    state->statusBox->SetVisible(true);
}

// 当前构建的版本号，按 update_channel 的规则解析。和 Server 判断「比本机新」用的是同一套。
bool CurrentChannelVersion(update_channel::Version &current)
{
    return update_channel::Parse(MSIME_PRODUCT_VERSION, current) && current.valid;
}

// 进度文件里的版本是否真比本机新。装完新版本后 Server 要等下一轮轮询才会把进度收回
// Idle，这段时间里不能再显示「等待安装」。
bool IsNewerThanCurrent(const std::string &version)
{
    update_channel::Version current;
    update_channel::Version recorded;
    return CurrentChannelVersion(current) && update_channel::Parse(version, recorded) && recorded.valid &&
           recorded.kind == current.kind && update_channel::Compare(recorded, current) > 0;
}

// 后台进度是不是「正在下载」且还新鲜。Server 每收一块就刷新 updated_at；超过两分钟没动
// 说明那一轮已经死了（进程被杀、机器睡眠），不能拿它挡住用户手动下载。
bool BackgroundIsDownloading(const update_channel::DownloadProgress &progress, const std::string &version)
{
    if (progress.state != update_channel::DownloadProgress::State::Downloading || progress.version != version)
        return false;
    const auto now = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    return progress.updated_at <= now && now - progress.updated_at < 120;
}

// 下载线程上的收尾：先用清单摘要重新核对一遍磁盘上的文件，并在启动前验证签名，
// 再拉起安装程序。整段都在后台线程上跑：100 MB 的摘要加一遍 WinVerifyTrust（杀毒
// 软件还会跟着扫）放在窗口线程上会让设置窗口卡住好几秒。只读句柄一直拿到安装程序
// 退出，向导回读 setup.exe 期间别人改不了也删不掉。接下来是 UAC 和 Inno Setup 自己
// 的界面，每一步仍由用户确认。
//
// 返回「状态\n说明」：状态是 ok / err / cancel，交给窗口线程显示。
std::string VerifyAndLaunchInstaller(const std::filesystem::path &path, const std::string &expected_digest,
                                     const bool require_signature)
{
    HANDLE file = INVALID_HANDLE_VALUE;
    if (!update_download::OpenVerifiedInstaller(path, expected_digest, file))
        return msime::i18n::tr(msime::i18n::StringId::settings_about_s_7f092ed5);
    const update_download::SignatureCheck signature =
        require_signature ? update_download::VerifyAuthenticode(path) : update_download::SignatureCheck::Valid;
    if (signature == update_download::SignatureCheck::Invalid)
    {
        CloseHandle(file);
        std::error_code ec;
        std::filesystem::remove(path, ec);
        return msime::i18n::tr(msime::i18n::StringId::settings_about_s_918027ca);
    }
    if (signature == update_download::SignatureCheck::Unverifiable)
    {
        // 本机暂时建不起信任链，不是文件的问题；文件留着，下次点「检查更新」直接复用。
        CloseHandle(file);
        return msime::i18n::tr(msime::i18n::StringId::settings_about_s_7dc8ed46);
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    info.lpVerb = L"open";
    info.lpFile = path.c_str();
    const std::filesystem::path working_directory = path.parent_path();
    info.lpDirectory = working_directory.c_str();
    info.nShow = SW_SHOWNORMAL;
    const bool opened = ShellExecuteExW(&info) != FALSE;
    const DWORD launch_error = opened ? ERROR_SUCCESS : GetLastError();
    if (SUCCEEDED(com))
        CoUninitialize();
    if (!opened)
    {
        CloseHandle(file);
        // 用户在 UAC 里点了「否」：是用户的选择，不当成错误。
        if (launch_error == ERROR_CANCELLED)
            return msime::i18n::tr(msime::i18n::StringId::settings_about_s_0b589e4e);
        return msime::i18n::tr(msime::i18n::StringId::settings_about_s_fdafba89);
    }
    update_download::HoldInstallerUntilExit(file, info.hProcess);
    return msime::i18n::tr(msime::i18n::StringId::settings_about_s_92917499);
}

void ShowUpdateDialog(PageContext &context, const Version &latest, const std::string &releaseUrl,
                      const std::string &mirrorUrl, const nlohmann::json &manifest)
{
    SettingsModel *model = &context.model;
    HostServices *host = &context.host;
    auto column = std::make_shared<Column>(0.0f);
    column->Add(MakeLabel(msime::i18n::trw(msime::i18n::StringId::settings_about_s_01047404),
                          DocStyle(16.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD), TextRole::Primary));
    auto message = MakeLabel(std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_bf080a3f)) +
                                 Widen(latest.display) +
                                 std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_bbacb665)),
                             DocStyle(13.0f, DWRITE_FONT_WEIGHT_NORMAL, 1.65f, true), TextRole::Muted);
    message->SetMargin({0.0f, 10.0f, 0.0f, 0.0f});
    column->Add(message);

    // describeInstallerTrust
    static const std::regex installerName(R"(^MetasequoiaIME_Setup_v[\w.-]+\.exe$)", std::regex::icase);
    static const std::regex sha256(R"(^[0-9a-f]{64}$)");
    const std::string name = JsonStringOrEmpty(manifest, "installerName");
    const std::string digest = JsonStringOrEmpty(manifest, "installerSha256");
    const bool nameValid = std::regex_match(name, installerName);
    if (manifest.contains("signed") && manifest["signed"].is_boolean() && !manifest["signed"].get<bool>())
    {
        auto warning = MakeLabel(msime::i18n::trw(msime::i18n::StringId::settings_about_s_2978e336),
                                 DocStyle(13.0f, DWRITE_FONT_WEIGHT_NORMAL, 1.65f, true), TextRole::Danger);
        warning->SetMargin({0.0f, 10.0f, 0.0f, 0.0f});
        column->Add(warning);
    }
    if (std::regex_match(digest, sha256))
    {
        auto label = MakeLabel(msime::i18n::trw(msime::i18n::StringId::settings_about_s_60636986),
                               DocStyle(13.0f, DWRITE_FONT_WEIGHT_NORMAL, 1.65f, true), TextRole::Muted);
        label->SetMargin({0.0f, 10.0f, 0.0f, 6.0f});
        column->Add(label);
        const std::wstring file =
            nameValid ? Widen(name) : msime::i18n::trw(msime::i18n::StringId::settings_about_s_d004bc53);
        TextStyle code = MonoStyle(11.0f);
        code.lineHeight = 1.5f;
        code.wrap = true;
        column->Add(MakeLabel(L"Get-FileHash .\\" + file + L" -Algorithm SHA256", code, TextRole::Primary));
        auto digestLabel = MakeLabel(Widen(digest), code, TextRole::Primary);
        digestLabel->SetMargin({0.0f, 6.0f, 0.0f, 0.0f});
        column->Add(digestLabel);
    }

    auto actions = std::make_shared<Row>(9.0f);
    actions->SetJustify(Row::Justify::End);
    actions->SetMargin({0.0f, 18.0f, 0.0f, 0.0f});
    auto later = std::make_shared<CssButton>(msime::i18n::trw(msime::i18n::StringId::settings_about_s_479fcc1c),
                                             DialogButtonStyle(false));
    later->SetOnClick([host]() { host->CloseModal(); });
    actions->Add(later);
    if (!mirrorUrl.empty())
    {
        auto mirror = std::make_shared<CssButton>(msime::i18n::trw(msime::i18n::StringId::settings_about_s_82345fd1),
                                                  DialogButtonStyle(false));
        mirror->SetOnClick([host, model, mirrorUrl]() {
            host->CloseModal();
            model->Post("openExternalUrl", Json(mirrorUrl));
        });
        actions->Add(mirror);
    }
    auto download = std::make_shared<CssButton>(msime::i18n::trw(msime::i18n::StringId::settings_about_s_5916c66d),
                                                DialogButtonStyle(true));
    download->SetOnClick([host, model, releaseUrl]() {
        host->CloseModal();
        model->Post("openExternalUrl", Json(releaseUrl));
    });
    actions->Add(download);
    column->Add(actions);
    context.host.ShowModal(column);
}

// 手动检查：只回答「有没有新版本」，新版本由用户自己决定去哪下载。
void CheckForUpdate(PageContext &context, const std::shared_ptr<AboutState> &state)
{
    const auto setStatus = [state](const std::wstring &message, TextRole role) {
        state->status->SetText(message);
        state->status->SetRole(role);
        state->statusBox->SetVisible(!message.empty());
    };
    Version current;
    if (!ParseVersion(kShownVersion, current))
    {
        setStatus(msime::i18n::trw(msime::i18n::StringId::settings_about_s_6ff5ab70), TextRole::Danger);
        return;
    }
    state->check->SetDisabled(true);
    state->check->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_481ee2d4));
    setStatus(L"", TextRole::Muted);
    PageContext *ctx = &context;
    const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
    const std::string url = std::string(kUpdateManifestUrl) + "?t=" + std::to_string(stamp);
    RunInBackground(
        context.host.Hwnd(), [url]() { return HttpGet(url); },
        [ctx, state, current, setStatus](const std::string &body) {
            state->check->SetDisabled(false);
            state->check->SetText(msime::i18n::trw(msime::i18n::StringId::settings_about_s_a6df3858));
            const nlohmann::json manifest = nlohmann::json::parse(body, nullptr, false);
            const std::string releases = kReleasesPageUrl;
            Version latest;
            std::string releaseUrl;
            bool valid = manifest.is_object() && manifest.contains("version") && manifest["version"].is_string() &&
                         manifest.contains("releaseUrl") && manifest["releaseUrl"].is_string();
            if (valid)
            {
                releaseUrl = manifest["releaseUrl"].get<std::string>();
                valid = (releaseUrl == releases || releaseUrl.rfind(releases + "/", 0) == 0) &&
                        ParseVersion(manifest["version"].get<std::string>(), latest);
            }
            if (!valid)
            {
                setStatus(msime::i18n::trw(msime::i18n::StringId::settings_about_s_1ee4aee5), TextRole::Danger);
                return;
            }
            if (CompareVersions(latest, current) <= 0)
            {
                setStatus(msime::i18n::trw(msime::i18n::StringId::settings_about_s_e0f88c29), TextRole::Accent);
                return;
            }
            // mirrorDownloadUrl
            std::string mirror;
            static const std::regex tag(R"(^https://github\.com/metasequoiaime/([\w.-]+)/releases/tag/([\w.+-]+)$)");
            static const std::regex installer(R"(^MetasequoiaIME_Setup_v[\w.-]+\.exe$)", std::regex::icase);
            std::smatch match;
            const std::string name = JsonStringOrEmpty(manifest, "installerName");
            if (std::regex_match(releaseUrl, match, tag) && std::regex_match(name, installer))
                mirror = std::string(kDownloadMirrorPrefix) + "https://github.com/metasequoiaime/" + match[1].str() +
                         "/releases/download/" + match[2].str() + "/" + name;
            setStatus(std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_6b8f7d6d)) +
                          Widen(latest.display),
                      TextRole::Accent);
            ShowUpdateDialog(*ctx, latest, releaseUrl, mirror, manifest);
        });
}

// 下载并校验安装包。只在正式版上真正下载，非正式版退回到 CheckForUpdate。
void DownloadUpdate(PageContext &context, const std::shared_ptr<AboutState> &state)
{
    Version current;
    if (!ParseVersion(kShownVersion, current))
    {
        state->status->SetText(msime::i18n::trw(msime::i18n::StringId::settings_about_s_6ff5ab70));
        state->status->SetRole(TextRole::Danger);
        state->statusBox->SetVisible(true);
        return;
    }
    // 安装包下载只在正式版上开放。nightly 与 dev 构建点这个按钮仍然要能知道有没有
    // 新版本，但不去下载：它们的清单不由官网提供，下载下来也没有可以比较的版本。
    // 所以非正式版走 CheckForUpdate，结果落在同一块状态文字里。
    if (!update_download::IsReleaseVersion(MSIME_PRODUCT_VERSION))
    {
        CheckForUpdate(context, state);
        return;
    }
    state->check->SetDisabled(true);
    state->check->SetText(msime::i18n::trw(msime::i18n::StringId::settings_advanced_s_481ee2d4));
    if (state->install)
        state->install->SetDisabled(true);
    state->status->SetText(msime::i18n::trw(msime::i18n::StringId::settings_about_s_ec437645));
    state->status->SetRole(TextRole::Muted);
    state->statusBox->SetVisible(true);

    PageContext *ctx = &context;
    const auto stamp = std::chrono::system_clock::now().time_since_epoch().count();
    const std::string url = std::string(kUpdateManifestUrl) + "?t=" + std::to_string(stamp);
    std::weak_ptr<AboutState> weak = state;
    RunInBackground(
        context.host.Hwnd(), [url]() { return HttpGet(url); },
        [ctx, state, weak, current](const std::string &body) {
            const nlohmann::json manifest = nlohmann::json::parse(body, nullptr, false);
            Version latest;
            std::string releaseUrl;
            bool valid = manifest.is_object() && manifest.contains("version") && manifest["version"].is_string() &&
                         manifest.contains("releaseUrl") && manifest["releaseUrl"].is_string();
            if (valid)
            {
                releaseUrl = manifest["releaseUrl"].get<std::string>();
                valid =
                    (releaseUrl == kReleasesPageUrl || releaseUrl.rfind(std::string(kReleasesPageUrl) + "/", 0) == 0) &&
                    ParseVersion(manifest["version"].get<std::string>(), latest);
            }
            if (!valid)
            {
                FinishUpdateDownload(state, false, msime::i18n::trw(msime::i18n::StringId::settings_about_s_05c77d3e));
                return;
            }
            if (CompareVersions(latest, current) <= 0)
            {
                FinishUpdateDownload(state, true, msime::i18n::trw(msime::i18n::StringId::settings_about_s_e0f88c29));
                return;
            }

            const std::string name = JsonStringOrEmpty(manifest, "installerName");
            const std::string digest = JsonStringOrEmpty(manifest, "installerSha256");
            const bool signed_installer = JsonBoolOr(manifest, "signed", false);
            if (!update_download::IsInstallerName(name) || !update_download::IsSha256Hex(digest))
            {
                // 清单没给可用的包装与摘要，退回到原来那条路：让用户自己去下载页。
                state->check->SetDisabled(false);
                state->check->SetText(msime::i18n::trw(msime::i18n::StringId::settings_about_s_a6df3858));
                state->status->SetText(
                    std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_6b8f7d6d)) +
                    Widen(latest.display) +
                    std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_980e3d66)));
                state->status->SetRole(TextRole::Accent);
                state->statusBox->SetVisible(true);
                ShowUpdateDialog(*ctx, latest, releaseUrl, std::string(), manifest);
                return;
            }

            // Server 的后台下载把安装包放在数据目录的 updates/<版本>/ 下，目录名用的是
            // update_channel 规范化后的版本号。同一版本已经下好就直接复用，不重复下载；
            // 后台正在下就别再并行下一份，等它下完在「立即安装」那里装。
            update_channel::Version normalized;
            std::filesystem::path prepared;
            if (update_channel::Parse(manifest["version"].get<std::string>(), normalized) && normalized.valid)
            {
                if (BackgroundIsDownloading(update_channel::ReadProgress(), normalized.text))
                {
                    FinishUpdateDownload(
                        state, true,
                        std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_6b8f7d6d)) +
                            Widen(latest.display) + msime::i18n::trw(msime::i18n::StringId::settings_about_s_6d6dfccf));
                    state->status->SetRole(TextRole::Muted);
                    return;
                }
                const std::filesystem::path directory = update_channel::InstallerDirectory(normalized.text);
                if (!directory.empty())
                    prepared = directory / std::filesystem::u8path(name);
            }
            std::error_code exists_error;
            const bool reuse = !prepared.empty() && std::filesystem::is_regular_file(prepared, exists_error);
            state->check->SetText(reuse ? msime::i18n::trw(msime::i18n::StringId::settings_about_s_c7f0151d)
                                        : msime::i18n::trw(msime::i18n::StringId::settings_about_s_7dada587));
            state->status->SetText(
                reuse ? L"v" + Widen(latest.display) +
                            std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_99b6be60))
                      : std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_56132ef9)) +
                            Widen(latest.display) +
                            std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_de17047d)));
            state->status->SetRole(TextRole::Muted);

            update_download::Request request;
            request.current_version = MSIME_PRODUCT_VERSION;
            request.release_url = releaseUrl;
            request.installer_name = name;
            request.installer_sha256 = digest;
            request.directory = update_download::DefaultDirectory();
            // 下载、核对与拉起安装程序都在后台线程上跑，进度只能靠结束后一次性回报；
            // 返回一个编码过的结果串（状态\n说明）交给窗口线程。
            RunInBackground(
                ctx->host.Hwnd(),
                [request, signed_installer, prepared]() {
                    // 后台下好的那份摘要对得上就直接用；对不上（没下完、被换掉）就照常下载
                    // 到临时目录，不去动 Server 的文件。
                    if (!prepared.empty() && update_download::FileMatchesDigest(prepared, request.installer_sha256))
                        return VerifyAndLaunchInstaller(prepared, request.installer_sha256, signed_installer);
                    const update_download::Result result = update_download::Download(request);
                    if (result.outcome != update_download::Outcome::Ok)
                        return std::string("err\n") +
                               (result.message.empty()
                                    ? std::string(msime::i18n::tr(msime::i18n::StringId::settings_about_s_e0dab22b))
                                    : result.message);
                    update_download::PruneOldInstallers(request.directory, request.installer_name);
                    return VerifyAndLaunchInstaller(result.path, request.installer_sha256, signed_installer);
                },
                [weak](const std::string &encoded) {
                    const std::shared_ptr<AboutState> locked = weak.lock();
                    if (!locked)
                        return;
                    const size_t split = encoded.find('\n');
                    const std::string status = encoded.substr(0, split);
                    const std::string note = split == std::string::npos ? std::string() : encoded.substr(split + 1);
                    if (status == "cancel")
                    {
                        FinishUpdateDownload(locked, true, Widen(note));
                        locked->status->SetRole(TextRole::Muted);
                        return;
                    }
                    FinishUpdateDownload(locked, status == "ok",
                                         Widen(note.empty() ? std::string(msime::i18n::tr(
                                                                  msime::i18n::StringId::settings_about_s_e0dab22b))
                                                            : note));
                });
        });
}
} // namespace

VisualPtr BuildAboutPage(PageContext &context)
{
    PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_about));
    page.SetTitleRole(TextRole::Secondary);
    SettingsModel *model = &context.model;
    const auto openUrl = [model](const std::string &url) { model->Post("openExternalUrl", Json(url)); };

    // .about-hero: mark, then eyebrow / title / text, gap 20px. The eyebrow is uppercased.
    auto heroRow = std::make_shared<Row>(20.0f);
    heroRow->Add(std::make_shared<AboutMark>());
    heroRow->Add(MakeDocumentHero(L"METASEQUOIA IME", msime::i18n::trw(msime::i18n::StringId::settings_window_brand),
                                  msime::i18n::trw(msime::i18n::StringId::settings_about_s_98eb7473)),
                 1.0f);
    page.AddRaw(std::make_shared<PaddedSection>(heroRow, Thickness{28.0f, 26.0f, 28.0f, 26.0f}));

    // .about-links: no vertical padding, rows of 66px.
    auto state = std::make_shared<AboutState>();
    auto links = std::make_shared<Column>(0.0f);
    {
        auto left = std::make_shared<Column>(0.0f);
        left->Add(MakeLabel(msime::i18n::trw(msime::i18n::StringId::settings_about_s_46e66f63),
                            DocStyle(13.0f, DWRITE_FONT_WEIGHT_MEDIUM), TextRole::Primary));
        auto version = MakeLabel(Widen(kShownVersion), DocStyle(12.0f), TextRole::Muted);
        version->SetMargin({0.0f, 5.0f, 0.0f, 0.0f});
        left->Add(version);
        state->status = MakeLabel(L"", DocStyle(11.0f), TextRole::Muted);
        state->status->SetMinHeight(16.0f);
        state->statusBox = std::make_shared<Hideable>(state->status, false);
        state->statusBox->SetMargin({0.0f, 3.0f, 0.0f, 0.0f});
        left->Add(state->statusBox);
        // .about-update-button: padding 7px 13px, fully rounded, 12px; border-strong on
        // hover and pressed down 1px, like .default-ime-button.
        CssButton::Style style;
        style.paddingX = 13.0f;
        style.paddingY = 7.0f;
        style.radius = 99.0f;
        style.fontSize = 12.0f;
        style.transitionMs = 150.0;
        style.pressShift = true;
        style.disabledOpacity = 0.65f;
        state->check =
            std::make_shared<CssButton>(msime::i18n::trw(msime::i18n::StringId::settings_about_s_a6df3858), style);
        PageContext *ctx = &context;
        std::weak_ptr<AboutState> weak = state;
        state->check->SetOnClick([ctx, weak]() {
            if (auto locked = weak.lock())
                DownloadUpdate(*ctx, locked);
        });
        links->Add(std::make_shared<AboutRow>(left, state->check, false));
    }
    // 自动下载是一个独立设置行，不塞进上面的按钮行：它改的是后台行为，和「现在检查一次」
    // 是两件事。只有正式版参与自动更新，dev 与 nightly 渲染出来只会是个勾了也没用的开关。
    if (update_download::IsReleaseVersion(MSIME_PRODUCT_VERSION))
    {
        auto left = std::make_shared<Column>(0.0f);
        left->Add(MakeLabel(msime::i18n::trw(msime::i18n::StringId::settings_about_s_f8ebd98f),
                            DocStyle(13.0f, DWRITE_FONT_WEIGHT_MEDIUM), TextRole::Primary));
        auto detail = MakeLabel(msime::i18n::trw(msime::i18n::StringId::settings_about_s_f4eef37d), DocStyle(12.0f),
                                TextRole::Muted);
        detail->SetMargin({0.0f, 5.0f, 0.0f, 0.0f});
        left->Add(detail);
        // 后台进度：Server 每收到一块数据就更新一次 progress.txt，这里定时读。
        // 页面不显示时定时器也会继续跑，但只读一个小文件，不值得为它做启停。
        auto progressLabel = MakeLabel(L"", DocStyle(11.0f), TextRole::Muted);
        auto progressBox = std::make_shared<Hideable>(progressLabel, false);
        progressBox->SetMargin({0.0f, 3.0f, 0.0f, 0.0f});
        left->Add(progressBox);
        // 下载好之后的「立即安装」。走和「检查更新」同一条路：重新取清单拿摘要，发现
        // 数据目录里已有这一版就直接核对、拉起安装程序，不会再下一遍。清单在这期间换成
        // 了更新的版本时，它会去下那个更新的版本，这正是想要的结果。
        CssButton::Style installStyle;
        installStyle.look = CssButton::Look::Accent;
        // 比「检查更新」小一号：它挂在说明文字下面，是行内的次级动作。
        installStyle.paddingX = 10.0f;
        installStyle.paddingY = 3.0f;
        installStyle.radius = 99.0f;
        installStyle.fontSize = 11.0f;
        installStyle.transitionMs = 150.0;
        installStyle.pressShift = true;
        installStyle.disabledOpacity = 0.65f;
        state->install = std::make_shared<CssButton>(msime::i18n::trw(msime::i18n::StringId::settings_about_s_9615563c),
                                                     installStyle);
        {
            PageContext *ctx = &context;
            std::weak_ptr<AboutState> weakState = state;
            state->install->SetOnClick([ctx, weakState]() {
                const std::shared_ptr<AboutState> locked = weakState.lock();
                if (locked && !locked->install->IsDisabled())
                    DownloadUpdate(*ctx, locked);
            });
        }
        auto installBox = std::make_shared<Hideable>(state->install, false);
        installBox->SetMargin({0.0f, 6.0f, 0.0f, 0.0f});
        auto installRow = std::make_shared<Row>(0.0f);
        installRow->Add(installBox);
        left->Add(installRow);
        // 只持有弱引用：timer 每跑一次就拿一次标签，页面没了就不再碰它，也不会拖住页面。
        std::weak_ptr<Label> weakLabel = progressLabel;
        std::weak_ptr<Hideable> weakBox = progressBox;
        std::weak_ptr<Hideable> weakInstallBox = installBox;
        const auto refresh = [model, weakLabel, weakBox, weakInstallBox]() {
            const std::shared_ptr<Label> label = weakLabel.lock();
            const std::shared_ptr<Hideable> box = weakBox.lock();
            const std::shared_ptr<Hideable> install = weakInstallBox.lock();
            if (!label || !box || !install)
                return false;
            update_channel::DownloadProgress progress = update_channel::ReadProgress();
            // 进度里的版本已经不比本机新（刚装完，Server 还没轮到收尾），按没有处理。
            if (progress.state != update_channel::DownloadProgress::State::Idle &&
                !IsNewerThanCurrent(progress.version))
                progress.state = update_channel::DownloadProgress::State::Idle;
            // 自动下载关着时这一行不再提示任何更新状态：进度、失败原因和「立即安装」都收起。
            // 已经下好的安装包留在数据目录，「检查更新」发现同一版本时仍会直接复用它。
            if (!model->GetBool("appearance.auto_download_update", false))
                progress.state = update_channel::DownloadProgress::State::Idle;
            install->SetVisible(progress.state == update_channel::DownloadProgress::State::Ready);
            std::wstring text;
            TextRole role = TextRole::Muted;
            switch (progress.state)
            {
            case update_channel::DownloadProgress::State::Downloading: {
                text = std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_56132ef9)) +
                       Widen(progress.version);
                if (progress.total > 0)
                {
                    const auto percent = static_cast<unsigned>(progress.received * 100 / progress.total);
                    text += L"：" + std::to_wstring(percent) + L"%";
                }
                else if (progress.received > 0)
                {
                    text += L"：" + std::to_wstring(progress.received / (1024 * 1024)) + L" MB";
                }
                break;
            }
            case update_channel::DownloadProgress::State::Ready:
                text = std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_da0cfdea)) +
                       Widen(progress.version) +
                       std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_5978056e));
                role = TextRole::Accent;
                break;
            case update_channel::DownloadProgress::State::Failed:
                text = std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_about_s_886e4feb)) +
                       Widen(progress.reason);
                role = TextRole::Danger;
                break;
            case update_channel::DownloadProgress::State::Idle:
            default:
                break;
            }
            label->SetText(text);
            label->SetRole(role);
            box->SetVisible(!text.empty());
            return true;
        };
        refresh();
        // 每秒读一次进度：后台下载的百分比、下载完成后出现「立即安装」都靠它。tick 里只拿
        // 弱引用，不会反过来拖住页面。
        state->progressTimer = std::make_unique<UiTimer>(context.host.Hwnd(), 1000, [refresh]() { refresh(); });
        // 建页时配置快照可能还没到，开关读到的是默认值；快照到了、或用户拨了开关，立刻重算
        // 一次，不必等下一秒。
        context.OnConfig([refresh]() { refresh(); });
        links->Add(std::make_shared<AboutRow>(
            left, BindToggle(context, "appearance.auto_download_update", [refresh](bool) { refresh(); }), false));
    }
    struct Link
    {
        const wchar_t *title;
        const wchar_t *detail;
        const char *url;
    };
    const Link documents[] = {
        // The space before the detail <span> belongs to the title text.
        {msime::i18n::trw(msime::i18n::StringId::settings_about_s_0f1d2ca4), L"msime.app", kWebsiteUrl},
        {msime::i18n::trw(msime::i18n::StringId::settings_about_s_eed794d9), nullptr, kLicenseUrl},
        {msime::i18n::trw(msime::i18n::StringId::settings_about_s_8c276c1f), nullptr, kPrivacyUrl},
    };
    for (size_t i = 0; i < std::size(documents); ++i)
    {
        auto title = MakeLabel(documents[i].title, DocStyle(13.0f, DWRITE_FONT_WEIGHT_MEDIUM), TextRole::Primary);
        auto titleRow = std::make_shared<Row>(8.0f);
        titleRow->SetAlign(Row::Align::End);
        titleRow->Add(title);
        if (documents[i].detail)
            titleRow->Add(MakeLabel(documents[i].detail, DocStyle(12.0f), TextRole::Muted));
        auto arrow = MakeLabel(L"↗", DocStyle(16.0f), TextRole::Muted);
        auto row = std::make_shared<AboutRow>(titleRow, arrow, i + 1 == std::size(documents));
        const std::string url = documents[i].url;
        row->SetOnClick([openUrl, url]() { openUrl(url); }, title);
        links->Add(row);
    }
    auto linksSection = std::make_shared<PaddedSection>(links, Thickness{24.0f, 0.0f, 24.0f, 0.0f});
    page.AddRaw(linksSection);
    // The button's handler only holds the state weakly (the state holds the button), so
    // the page has to own it or the first click finds it gone.
    return std::make_shared<OwnerBox>(page.Build(), state);
}
} // namespace native_settings
