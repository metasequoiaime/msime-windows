#include "settings/native/native_page_help_widgets.h"
#include "settings/native/native_page_voice_fields.h"
#include "settings/native/native_settings_pages.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <ctime>
#include <iterator>
#include <vector>

namespace native_settings
{
using namespace voice_fields;

// 用户数据同步页。WebView2 时期没有这个功能，这一页是全新的。
//
// 布局沿用「高级」页的网络代理块：一张卡片放同步方式与字段，另一张放测试连接、上传、
// 恢复与设备列表。所有字段都写进 config.toml 的 [sync] 段；密码与密钥由配置层统一做
// DPAPI 加密，页面本身不碰加密。
namespace
{
// 设计稿 X：caption-1、neutral-faded。
std::shared_ptr<Label> SyncDescription(std::wstring text)
{
    return MakeFadedCaption(std::move(text));
}

// 设计稿 ay：caption-1 medium 的标题压在输入框上，间距 6，最宽 360。
// trailing 放在标题行右端，例如已保存密码旁的「清除」。
std::shared_ptr<Column> FieldWithCaption(const std::wstring &caption, const std::shared_ptr<InputBox> &input,
                                         VisualPtr trailing = nullptr)
{
    TextStyle style = CaptionStyle();
    style.weight = kWeightMedium;
    auto column = std::make_shared<Column>(6.0f);
    if (trailing)
    {
        auto header = std::make_shared<Row>(8.0f);
        header->SetJustify(Row::Justify::SpaceBetween);
        header->Add(MakeLabel(caption, style, TextRole::Primary));
        header->Add(std::move(trailing));
        column->Add(header);
    }
    else
    {
        column->Add(MakeLabel(caption, style, TextRole::Primary));
    }
    column->Add(input);
    column->SetMaxWidth(360.0f);
    return column;
}

// 已保存的密码/密钥不回填到输入框，只显示这条提示；留空提交表示沿用已保存的值。
constexpr const wchar_t *kSavedSecretPlaceholder = L"已保存（已加密），留空保持不变";

std::shared_ptr<InputBox> MakeField(const wchar_t *placeholder, bool secret = false)
{
    InputBox::Options options;
    // TextField medium 高 28；带显隐按钮（endSlot）时 32。
    options.height = secret ? 32.0f : 28.0f;
    options.placeholder = placeholder;
    options.password = secret;
    options.reveal = secret;
    return std::make_shared<InputBox>(options);
}

std::wstring TrimText(std::wstring text)
{
    text.erase(0, text.find_first_not_of(L" \t\r\n"));
    const size_t end = text.find_last_not_of(L" \t\r\n");
    text.erase(end == std::wstring::npos ? 0 : end + 1);
    return text;
}

std::wstring FormatBytes(std::uint64_t bytes)
{
    if (bytes >= 1024ull * 1024 * 1024)
        return std::to_wstring(bytes / (1024ull * 1024 * 1024)) + L" GB";
    if (bytes >= 1024ull * 1024)
        return std::to_wstring(bytes / (1024ull * 1024)) + L" MB";
    if (bytes >= 1024ull)
        return std::to_wstring(bytes / 1024ull) + L" KB";
    return std::to_wstring(bytes) + L" B";
}

// 秒级时间戳转本地日期时间，只显示到分钟。
std::wstring FormatTime(std::int64_t unix_seconds)
{
    if (unix_seconds <= 0)
        return L"未知时间";
    const std::time_t stamp = static_cast<std::time_t>(unix_seconds);
    std::tm local{};
    localtime_s(&local, &stamp);
    wchar_t buffer[32]{};
    std::wcsftime(buffer, std::size(buffer), L"%Y-%m-%d %H:%M", &local);
    return buffer;
}

// Button medium（outline / primary）；compact 对应 size="small"。
std::shared_ptr<CssButton> MakeSyncButton(const wchar_t *text, CssButton::Look look, bool compact = false)
{
    CssButton::Style style;
    style.look = look;
    style.minWidth = 0.0f;
    style.compact = compact;
    style.transitionMs = 150.0;
    return std::make_shared<CssButton>(text, style);
}

// 设备列表。不销毁重建：msimeui::Window 的 focusedVisual_ / hoveredVisual_ /
// capturedVisual_ 是裸指针，销毁行里的按钮会留下悬垂指针。改成复用一组固定的行，
// 只更新文本与按钮回调，多余的行隐藏。
class DeviceList : public Column
{
  public:
    struct Row
    {
        std::shared_ptr<Hideable> holder;
        std::shared_ptr<Label> title;
        std::shared_ptr<Label> detail;
        std::shared_ptr<CssButton> restore;
    };

    DeviceList() : Column(12.0f)
    {
    }

    // 空列表时的说明行。它只创建一次，之后靠可见性切换，同样不销毁。
    void EnsureEmptyHint(bool visible)
    {
        if (!empty_hint_)
        {
            empty_hint_ = std::make_shared<Hideable>(
                SyncDescription(L"云端还没有其他设备的备份。上传一次后，换台电脑就能在这里看到。"), false);
            Add(empty_hint_);
        }
        empty_hint_->SetVisible(visible);
    }

    // 保证至少有 count 行；不够就补，多了就隐藏。count 会被封顶到 kMaxRows，
    // 调用方遍历时必须以 Rows() 的实际数量为准，不能拿 entries.size() 直接索引。
    void EnsureRows(std::size_t count)
    {
        while (rows_.size() < count && rows_.size() < kMaxRows)
        {
            Row row;
            TextStyle titleStyle = BodyStyle();
            titleStyle.weight = kWeightMedium;
            row.title = MakeLabel(L"", titleStyle, TextRole::Primary);
            row.detail = MakeLabel(L"", CaptionStyle(), TextRole::Muted);
            auto left = std::make_shared<Column>(4.0f);
            left->Add(row.title);
            left->Add(row.detail);
            row.restore = MakeSyncButton(L"恢复…", CssButton::Look::Secondary, true);
            auto line = std::make_shared<native_settings::Row>(16.0f);
            line->Add(left, 1.0f);
            line->Add(row.restore);
            // Hideable 是仓库里唯一控制可见性的容器。
            row.holder = std::make_shared<Hideable>(line, false);
            Add(row.holder);
            rows_.push_back(std::move(row));
        }
        for (std::size_t index = 0; index < rows_.size(); ++index)
            rows_[index].holder->SetVisible(index < count);
        InvalidateMeasure();
    }

    Row &At(std::size_t index)
    {
        return rows_[index];
    }

    std::size_t Capacity() const
    {
        return rows_.size();
    }

  private:
    // 设备多到这个数已经不正常，超出的不显示也比让列表无限增长安全。
    static constexpr std::size_t kMaxRows = 32;
    std::vector<Row> rows_;
    std::shared_ptr<Hideable> empty_hint_;
};

struct SyncState
{
    RadioGroup backend;
    std::string backendValue = "off";
    std::shared_ptr<InputBox> webdavUrl;
    std::shared_ptr<InputBox> webdavUser;
    std::shared_ptr<InputBox> webdavPassword;
    std::shared_ptr<CssButton> webdavClear;
    std::shared_ptr<Hideable> webdavClearHolder;
    std::shared_ptr<InputBox> s3Endpoint;
    std::shared_ptr<InputBox> s3Region;
    std::shared_ptr<InputBox> s3Bucket;
    std::shared_ptr<InputBox> s3AccessKey;
    std::shared_ptr<InputBox> s3SecretKey;
    std::shared_ptr<CssButton> s3Clear;
    std::shared_ptr<Hideable> s3ClearHolder;
    std::shared_ptr<InputBox> s3Prefix;
    std::shared_ptr<Hideable> webdavFields;
    std::shared_ptr<Hideable> s3Fields;
    std::shared_ptr<Label> status;
    // 还没有任何回执时整行收起，免得空标签在卡片里占一行。
    std::shared_ptr<Hideable> statusHolder;
    std::shared_ptr<CssButton> probe;
    std::shared_ptr<CssButton> upload;
    std::shared_ptr<CssButton> refresh;
    std::shared_ptr<DeviceList> devices;
    bool busy = false;
    // 本页最近发出、还没收到回执的请求。别的请求的回执（页面重建前发出的、或者后端拒绝的
    // 并发请求）不能把忙碌状态提前解除。
    std::string pendingRequestId;
    std::string localDeviceId;
    // 宿主只在快照里告诉页面“已经保存了密码/密钥”，页面自己记住这个状态，
    // 绝不把已保存的明文放进输入框。
    bool webdavPasswordSet = false;
    bool s3SecretKeySet = false;
};

// 按当前后端显示对应的字段组，另一组整块隐藏。
void RefreshBackendVisibility(SyncState &state)
{
    const bool webdav = state.backendValue == "webdav";
    const bool s3 = state.backendValue == "s3";
    if (state.webdavFields)
        state.webdavFields->SetVisible(webdav);
    if (state.s3Fields)
        state.s3Fields->SetVisible(s3);
}

void RefreshSecretState(SyncState &state)
{
    if (state.webdavPassword)
        state.webdavPassword->SetPlaceholder(state.webdavPasswordSet ? kSavedSecretPlaceholder : L"密码");
    if (state.webdavClearHolder)
        state.webdavClearHolder->SetVisible(state.webdavPasswordSet);
    if (state.s3SecretKey)
        state.s3SecretKey->SetPlaceholder(state.s3SecretKeySet ? kSavedSecretPlaceholder : L"Secret Key");
    if (state.s3ClearHolder)
        state.s3ClearHolder->SetVisible(state.s3SecretKeySet);
}

void SetBusy(SyncState &state, bool busy)
{
    state.busy = busy;
    if (state.probe)
        state.probe->SetDisabled(busy);
    if (state.upload)
        state.upload->SetDisabled(busy);
    if (state.refresh)
        state.refresh->SetDisabled(busy);
    if (busy && state.status)
    {
        state.status->SetText(L"正在处理，请稍候…");
        state.statusHolder->SetVisible(true);
        state.status->SetRole(TextRole::Muted);
    }
}

// 生成一个只在本次进程内有意义的请求标识，用来把回执和发出去的请求对上。
std::string NextRequestId(const char *prefix)
{
    static std::atomic<unsigned> counter{0};
    return std::string(prefix) + "-" + std::to_string(++counter);
}

void PostSync(SettingsModel *model, const std::string &requestId, const std::string &action,
              const std::string &deviceId)
{
    Json data = {{"requestId", requestId}, {"action", action}};
    if (!deviceId.empty())
        data["deviceId"] = deviceId;
    model->Post("userDataSyncRequest", data);
}

void RebuildDeviceList(const std::shared_ptr<SyncState> &state, SettingsModel *model, const Json &devices)
{
    if (!state || !state->devices)
        return;
    std::vector<const Json *> entries;
    if (devices.is_array())
    {
        for (const Json &entry : devices)
        {
            if (entry.is_object())
                entries.push_back(&entry);
        }
    }
    state->devices->EnsureEmptyHint(entries.empty());
    state->devices->EnsureRows(entries.size());
    // 行数会被封顶，遍历必须按实际行数走，否则设备多到超过上限时越界写。
    const std::size_t count = (std::min)(entries.size(), state->devices->Capacity());
    for (std::size_t index = 0; index < count; ++index)
    {
        const Json &entry = *entries[index];
        DeviceList::Row &row = state->devices->At(index);
        const std::string deviceId = entry.value("deviceId", std::string());
        const std::wstring hostname = Widen(entry.value("hostname", std::string()));
        const std::int64_t uploaded = entry.value("uploadedUnix", static_cast<std::int64_t>(0));
        const std::uint64_t size = static_cast<std::uint64_t>(entry.value("size", static_cast<std::int64_t>(0)));
        std::wstring detail = FormatTime(uploaded) + L" · " + FormatBytes(size);
        const bool local = !state->localDeviceId.empty() && deviceId == state->localDeviceId;
        if (local)
            detail = L"本机 · " + detail;
        row.title->SetText(hostname.empty() ? L"未命名设备" : hostname);
        row.detail->SetText(detail);
        // 本机那份也允许恢复：设备标识跨重装保留，本机数据坏了时云端最近的就是"本机"这一行。
        // 恢复是合并而不是覆盖（词库较新者胜、配置只采纳改过的键），从自己的旧快照恢复
        // 只会把丢掉的东西补回来，不会冲掉之后的改动。确认框按这两种情况分别说明。
        row.restore->SetDisabled(false);
        std::weak_ptr<SyncState> weak = state;
        row.restore->SetOnClick([model, weak, deviceId, local]() {
            auto locked = weak.lock();
            if (!locked || locked->busy || deviceId.empty())
                return;
            const wchar_t *prompt =
                local ? L"这是本机此前上传的快照。恢复会先停止输入法后台进程，把云端快照里有、本机已经丢失的"
                        L"词条与设置合并回来；本机之后做的改动不会被冲掉。将被覆盖的皮肤和模型会先备份到数据目录的 "
                        L".backup-before-import。\n\n继续恢复吗？"
                      : L"恢复会先停止输入法后台进程，并把将被覆盖的配置、皮肤和模型备份到数据目录的 "
                        L".backup-before-import。词库按日志合并，不会替换现有数据库；本机的同步设置、代理和"
                        L"输入统计保持不变。\n\n继续恢复吗？";
            const int answer =
                MessageBoxW(GetActiveWindow(), prompt, L"从云端恢复", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2);
            if (answer != IDOK)
                return;
            SetBusy(*locked, true);
            locked->pendingRequestId = NextRequestId("download");
            PostSync(model, locked->pendingRequestId, "download", deviceId);
        });
    }
}
} // namespace

VisualPtr BuildSyncPage(PageContext &context)
{
    PageBuilder page(L"数据同步");
    page.SetTitleRole(TextRole::Secondary);
    SettingsModel *model = &context.model;
    auto state = std::make_shared<SyncState>();

    // 同步方式与目标
    {
        auto column = std::make_shared<Column>(8.0f);
        auto heading = std::make_shared<Column>(4.0f);
        heading->Add(MakeTitle(L"同步目标"));
        heading->Add(
            SyncDescription(L"把配置、用户词条和输入统计备份到自己的网盘或对象存储。凭据不参与同步，也不会写进备份。"));
        column->Add(heading);
        auto options = std::make_shared<Column>(0.0f);
        const std::pair<const char *, const wchar_t *> modes[] = {{"off", L"不启用"},
                                                                  {"webdav", L"WebDAV（坚果云、Nextcloud 等）"},
                                                                  {"s3", L"S3 兼容（MinIO、R2、B2、OSS 等）"}};
        for (size_t i = 0; i < std::size(modes); ++i)
        {
            if (i > 0)
                options->Add(std::make_shared<Divider>(Divider::Kind::Option));
            auto radio = state->backend.Add(modes[i].second, modes[i].first);
            radio->SetInnerPadding(RadioOption::kListRowPadding);
            radio->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
            options->Add(radio);
        }
        state->backend.SetValue("off");
        column->Add(options);
        auto rule = std::make_shared<Divider>();
        rule->SetMargin({});
        column->Add(rule);

        // WebDAV 字段组
        auto webdav = std::make_shared<Column>(10.0f);
        state->webdavUrl = MakeField(L"https://dav.jianguoyun.com/dav");
        state->webdavUser = MakeField(L"账号");
        state->webdavPassword = MakeField(L"密码", true);
        state->webdavClear = MakeSyncButton(L"清除", CssButton::Look::Secondary, true);
        state->webdavClearHolder = std::make_shared<Hideable>(state->webdavClear, false);
        webdav->Add(FieldWithCaption(L"网盘地址", state->webdavUrl));
        webdav->Add(FieldWithCaption(L"用户名", state->webdavUser));
        webdav->Add(FieldWithCaption(L"密码", state->webdavPassword, state->webdavClearHolder));
        webdav->Add(
            SyncDescription(L"网盘上放备份的位置，自动创建 msime 目录。坚果云填 https://dav.jianguoyun.com/dav，"
                            L"Nextcloud 填 https://你的域名/remote.php/dav/files/用户名。"));
        state->webdavFields = std::make_shared<Hideable>(webdav, false);
        column->Add(state->webdavFields);

        // S3 字段组
        auto s3 = std::make_shared<Column>(10.0f);
        state->s3Endpoint = MakeField(L"https://s3.us-east-1.amazonaws.com");
        state->s3Region = MakeField(L"us-east-1");
        state->s3Bucket = MakeField(L"存储桶名称");
        state->s3AccessKey = MakeField(L"Access Key");
        state->s3SecretKey = MakeField(L"Secret Key", true);
        state->s3Clear = MakeSyncButton(L"清除", CssButton::Look::Secondary, true);
        state->s3ClearHolder = std::make_shared<Hideable>(state->s3Clear, false);
        state->s3Prefix = MakeField(L"msime");
        s3->Add(FieldWithCaption(L"服务地址", state->s3Endpoint));
        s3->Add(FieldWithCaption(L"区域", state->s3Region));
        s3->Add(FieldWithCaption(L"存储桶", state->s3Bucket));
        s3->Add(FieldWithCaption(L"Access Key", state->s3AccessKey));
        s3->Add(FieldWithCaption(L"Secret Key", state->s3SecretKey, state->s3ClearHolder));
        s3->Add(FieldWithCaption(L"对象前缀", state->s3Prefix));
        s3->Add(MakeRow(L"路径风格",
                        L"MinIO、Cloudflare R2、Backblaze B2 需要打开；AWS S3 与阿里云 OSS 通常关闭，"
                        L"改用虚拟主机风格（bucket.域名）。开错时服务端会返回签名或地址错误。",
                        BindToggle(context, "sync.s3_path_style")));
        s3->Add(SyncDescription(
            L"Cloudflare R2 的区域填 auto，Backblaze B2 填它给出的 region，阿里云 OSS 的地址形如"
            L" https://bucket.oss-cn-hangzhou.aliyuncs.com。自建 MinIO 用路径风格，把存储桶填在单独的字段里。"));
        state->s3Fields = std::make_shared<Hideable>(s3, false);
        column->Add(state->s3Fields);
        page.AddSection(column);

        std::weak_ptr<SyncState> weak = state;
        state->backend.SetOnChanged([model, weak](const std::string &value) {
            auto locked = weak.lock();
            if (!locked)
                return;
            locked->backendValue = value;
            model->Update("sync.backend", value);
            RefreshBackendVisibility(*locked);
        });

        // 字段写回：提交时更新配置，不提交就不写。
        const auto bindField = [model](const std::shared_ptr<InputBox> &input, const char *path) {
            input->SetOnCommit(
                [model, path](const std::wstring &text) { model->Update(path, Narrow(TrimText(text))); });
        };
        bindField(state->webdavUrl, "sync.webdav_url");
        bindField(state->webdavUser, "sync.webdav_username");
        bindField(state->s3Endpoint, "sync.s3_endpoint");
        bindField(state->s3Region, "sync.s3_region");
        bindField(state->s3Bucket, "sync.s3_bucket");
        bindField(state->s3AccessKey, "sync.s3_access_key");
        bindField(state->s3Prefix, "sync.s3_prefix");

        // 密码与密钥：框里只放用户刚输入的新值；提交后立即清空并只留下“已保存”提示。
        // 空串提交不会写配置，留空即沿用旧值；要清掉已保存的值得点旁边的「清除」。
        const auto bindSecret = [model, weak](const std::shared_ptr<InputBox> &input,
                                              const std::shared_ptr<CssButton> &clear, const char *path,
                                              bool SyncState::*saved) {
            input->SetOnCommit([model, weak, input, path, saved](const std::wstring &text) {
                auto locked = weak.lock();
                if (!locked)
                    return;
                const std::wstring value = TrimText(text);
                if (value.empty())
                    return;
                model->Update(path, Narrow(value));
                // Update 会同步回调 OnConfig，那时快照里的“已保存”还是旧值；之后再把本页状态改对。
                input->ReplaceText(L"");
                locked.get()->*saved = true;
                RefreshSecretState(*locked);
            });
            clear->SetOnClick([model, weak, input, path, saved]() {
                auto locked = weak.lock();
                if (!locked)
                    return;
                model->Update(path, "");
                input->ReplaceText(L"");
                locked.get()->*saved = false;
                RefreshSecretState(*locked);
            });
        };
        bindSecret(state->webdavPassword, state->webdavClear, "sync.webdav_password", &SyncState::webdavPasswordSet);
        bindSecret(state->s3SecretKey, state->s3Clear, "sync.s3_secret_key", &SyncState::s3SecretKeySet);
    }

    // 开关与快照选项
    //
    // sync.auto_upload_minutes 的配置键已留好，但后台定时上传还没接（归档构建在设置进程里，
    // 设置窗口一关就停的上传不叫自动上传，见 docs/development/user-data-sync.md）。接上之前不在界面上
    // 露出这一项：用户选了「每天一次」就会以为有了定期备份。
    {
        page.AddSection(MakeRows(
            {MakeRow(L"启用同步", L"关闭后不再上传，也不影响已经上传的快照", BindToggle(context, "sync.enabled")),
             MakeRow(L"保留快照份数", L"每台设备在云端保留最近几份，旧的自动删除",
                     BindDropdown(context, "sync.keep_snapshots", NumberOptions(1, 20), {}, ValueKind::Integer)),
             MakeRow(L"包含已下载模型", L"勾选时把数据目录 models/ 下的模型一起打包。模型动辄几百 MB，通常不必同步。",
                     BindToggle(context, "sync.include_models"))}));
    }

    // 操作与设备列表
    {
        auto column = std::make_shared<Column>(8.0f);
        auto actions = std::make_shared<Row>(10.0f);
        state->probe = MakeSyncButton(L"测试连接", CssButton::Look::Secondary);
        state->upload = MakeSyncButton(L"立即上传", CssButton::Look::Accent);
        state->refresh = MakeSyncButton(L"刷新设备", CssButton::Look::Secondary);
        actions->Add(state->probe);
        actions->Add(state->upload);
        actions->Add(state->refresh);
        column->Add(actions);

        state->status = MakeLabel(L"", CaptionStyle(), TextRole::Muted);
        state->statusHolder = std::make_shared<Hideable>(state->status, false);
        column->Add(state->statusHolder);

        auto heading = MakeTitle(L"云端设备");
        heading->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        column->Add(heading);
        state->devices = std::make_shared<DeviceList>();
        column->Add(state->devices);
        page.AddSection(column);

        std::weak_ptr<SyncState> weak = state;
        state->probe->SetOnClick([model, weak]() {
            auto locked = weak.lock();
            if (!locked || locked->busy)
                return;
            SetBusy(*locked, true);
            locked->pendingRequestId = NextRequestId("probe");
            PostSync(model, locked->pendingRequestId, "probe", {});
        });
        state->upload->SetOnClick([model, weak]() {
            auto locked = weak.lock();
            if (!locked || locked->busy)
                return;
            SetBusy(*locked, true);
            locked->pendingRequestId = NextRequestId("upload");
            PostSync(model, locked->pendingRequestId, "upload", {});
        });
        state->refresh->SetOnClick([model, weak]() {
            auto locked = weak.lock();
            if (!locked || locked->busy)
                return;
            SetBusy(*locked, true);
            locked->pendingRequestId = NextRequestId("list");
            PostSync(model, locked->pendingRequestId, "listDevices", {});
        });

        // 回执：成功给绿色提示，失败给红色；列表类回执顺带重建设备列表。
        context.OnMessage("userDataSyncResponse", [weak, model](const Json &message) {
            auto locked = weak.lock();
            if (!locked)
                return;
            const std::string requestId = message.contains("requestId") && message["requestId"].is_string()
                                              ? message["requestId"].get<std::string>()
                                              : std::string();
            // 不是本页在等的那条：只更新设备列表，不碰忙碌状态与提示。
            const bool awaited = locked->pendingRequestId.empty() || requestId == locked->pendingRequestId;
            if (!awaited)
            {
                if (message.contains("devices") && message["devices"].is_array())
                    RebuildDeviceList(locked, model, message["devices"]);
                return;
            }
            locked->pendingRequestId.clear();
            SetBusy(*locked, false);
            const bool ok = message.contains("ok") && message["ok"].is_boolean() && message["ok"].get<bool>();
            const std::string text = message.contains("message") && message["message"].is_string()
                                         ? message["message"].get<std::string>()
                                         : std::string(ok ? "操作完成" : "操作失败");
            if (locked->status)
            {
                locked->status->SetText(Widen(text));
                locked->statusHolder->SetVisible(true);
                locked->status->SetRole(ok ? TextRole::Accent : TextRole::Danger);
            }
            if (message.contains("localDeviceId") && message["localDeviceId"].is_string())
                locked->localDeviceId = message["localDeviceId"].get<std::string>();
            if (message.contains("devices") && message["devices"].is_array())
                RebuildDeviceList(locked, model, message["devices"]);
        });

        // 配置快照回来时同步字段：页面可能在别处被改过，或者刚打开。
        // 正在输入的字段不覆盖：快照可能在用户敲密码时到达，SetText 会把他打的字换掉。
        // 同目录的高级页对代理地址用的是同一种做法。
        context.OnConfig([weak, model]() {
            auto locked = weak.lock();
            if (!locked)
                return;
            locked->backendValue = model->GetString("sync.backend");
            if (locked->backendValue.empty())
                locked->backendValue = "off";
            locked->backend.SetValue(locked->backendValue);
            RefreshBackendVisibility(*locked);
            locked->webdavPasswordSet = model->GetBool("sync.webdav_password_set");
            locked->s3SecretKeySet = model->GetBool("sync.s3_secret_key_set");
            RefreshSecretState(*locked);
            const auto sync_field = [model](const std::shared_ptr<InputBox> &input, const char *path) {
                if (input->IsFocused())
                    return;
                input->SetText(Widen(model->GetString(path)));
            };
            sync_field(locked->webdavUrl, "sync.webdav_url");
            sync_field(locked->webdavUser, "sync.webdav_username");
            sync_field(locked->s3Endpoint, "sync.s3_endpoint");
            sync_field(locked->s3Region, "sync.s3_region");
            sync_field(locked->s3Bucket, "sync.s3_bucket");
            sync_field(locked->s3AccessKey, "sync.s3_access_key");
            sync_field(locked->s3Prefix, "sync.s3_prefix");
        });
    }

    // OwnerBox 把 state 钉在页面根上：RadioOption::onSelected_ 通过 RadioGroup*
    // 裸指针访问 state->backend，state 必须活到本页被销毁（窗口关闭或 DPI 重建）。
    // /about、/advanced、/stats 用的是同一种做法，见 native_page_help_widgets.h。
    return std::make_shared<OwnerBox>(page.Build(), state);
}
} // namespace native_settings
