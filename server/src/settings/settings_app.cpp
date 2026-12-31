#include "engine/contracts/webview/validator.h"
#include "config/bool_config_items.h"
#include "config/ime_config.h"
#include "engine/contracts/paging_helpcode.h"
#include "engine/core/data_path.h"
#include "global/globals.h"
#include "resource/resource.h"
#include "settings/settings_launcher.h"
#include "settings/api_credential_test.h"
#include "settings/collocation_model.h"
#include "settings/settings_config_bridge.h"
#include "settings/lattice_model.h"
#include "settings/local_asr_download.h"
#include "settings/neural_model.h"
#include "voice-input/local_asr_catalog.h"
#include "settings/default_input_method.h"
#include "settings/game_compat_name.h"
#include "settings/profile_icon.h"
#include "session/dictionary_recovery.h"
#include "settings/input_method_install.h"
#include "settings/dictionary_manager.h"
#include "settings/native/native_settings_traditional.h"
#include "settings/native/native_settings_window.h"
#include "settings/user_data_backup.h"
#include "settings/sync_merge.h"
#include "settings/sync_service.h"

#include "msimeui/DeviceResources.h"
#include "settings/serial_task_queue.h"
#include "settings/settings_window_size.h"
#include "statistics/stats_overview.h"
#include "statistics/stats_store.h"
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include "skin/candidate_skin_catalog.h"
#include "window/candidate_skin_layers.h"
#include "utils/common_utils.h"
#include "utils/single_instance.h"
#include "voice-input/voice_providers.h"

#include <boost/json.hpp>
#include <dwmapi.h>
#include <nlohmann/json.hpp>
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")

namespace json = boost::json;

namespace
{
constexpr wchar_t kWindowClass[] = L"MetasequoiaImeSettingsWindow";
constexpr wchar_t kWindowTitle[] = L"Metasequoia IME Settings";
constexpr wchar_t kSingleInstanceMutex[] = L"Local\\MetasequoiaImeSettings.SingleInstance";
constexpr UINT kActivateExistingWindow = WM_APP + 1;
constexpr UINT kOpenAboutSection = WM_APP + 2;
constexpr UINT kScanSkinCatalog = WM_APP + 3;
constexpr UINT kWorkerCompleted = WM_APP + 4;
// Sent by settings_launcher.cpp (the Server exiting) and by the installer: close for real.
constexpr UINT kQuitSettings = WM_APP + 5;
// 模型更新探测线程完成：UI 线程重新取一份快照，探测线程不碰 g_worker。
constexpr UINT kModelUpdateChecked = WM_APP + 6;
// Server 的语音提示框点了「打开设置」：激活并停在语音输入页。与 settings_launcher.cpp 同值。
constexpr UINT kOpenVoiceSection = WM_APP + 7;
// Timer 1 is msimeui's caret blink in the Direct2D window, so ours start elsewhere.
constexpr UINT_PTR kConfigReloadTimer = 0x5301;
constexpr UINT_PTR kLingerTimer = 0x5302;
// Server 重启后主动刷新快照的短时定时器；不重启设置进程。
constexpr UINT_PTR kRestartRefreshTimer = 0x5303;
constexpr int kRestartRefreshTicks = 10; // 500ms × 10 = 5s，覆盖 Watchdog 拉起 Server 的时间

// The Direct2D settings window (msimeui). Null until wWinMain builds it.
std::unique_ptr<native_settings::SettingsWindow> g_native;

bool g_window_minimized = false;
// 启动参数指定的首页（--about / --voice），空串表示默认页。窗口建好后清空。
std::string g_initial_page;
HWND g_settings_hwnd = nullptr;
settings_config_bridge::SkinCatalogView g_candidate_skins;
std::unique_ptr<SerialTaskQueue> g_worker;
bool g_closing = false;
bool g_lingering = false;
bool g_reload_pending = false;
bool g_theme_refresh_pending = false;
bool g_settings_light = false;
// 第一份快照真正下发给页面之后才启动更新探测；一个设置进程只探一轮。
bool g_model_update_check_started = false;
// restartServer 之后主动刷新的剩余次数；Server 落位 .gram.new 后提前结束。
int g_restart_refresh_remaining = 0;
// A DPI rebuild recreates the About page, so page-local button state cannot be
// the only guard against a second import queueing behind the first one.
std::atomic<bool> g_user_data_backup_busy{false};
// 同步上传、下载、恢复都不能并行，和备份用同一个 worker 但独立一把锁：
// 用户可以在一次备份完成后立刻开始同步，不需要等前一个 flag 释放。
std::atomic<bool> g_user_data_sync_busy{false};
// appearance.settings_window_linger 的 UI 线程副本，由 ConfigCompletion 更新。
std::string g_settings_window_linger = "off";
// appearance.settings_traditional 的 UI 线程副本（由 ConfigCompletion 更新），和本进程启动时装上的那一份。
// 两者不同说明用户这次改了开关：关窗时直接退出，下次打开按新设置建界面。
bool g_settings_traditional = false;
bool g_settings_traditional_applied = false;
// 窗口这次露面时的大小。关窗时和它一样就是用户没改过，不写配置。
SettingsWindowSize g_opened_size;
std::wstring g_last_config_message;
bool g_worker_com_initialized = false; // worker-only
void CloseSettings(HWND hwnd);
void HideSettings(HWND hwnd);

// The settings window is ready to receive host messages.
bool FrontendReady()
{
    return static_cast<bool>(g_native);
}

// Host -> window message: the settings window consumes the webview-contract JSON.
bool PostToPage(const std::wstring &message)
{
    if (!g_native)
        return false;
    g_native->OnHostMessage(message);
    return true;
}

// 宿主侧的失败提示走窗口内的 toast，不弹系统 MessageBox：后者的字体随系统界面语言，
// 英文系统上中文渲染很差，也和设置窗口的外观对不上。只在 UI 线程调用。
void ShowSettingsFailure(const std::wstring &message)
{
    if (g_native)
        g_native->ShowToast(message, false);
}

// 给页面回一条只在宿主侧产生的消息。契约里的 server 段是穷举的，新类型必须同时写进
// engine/contracts/webview/messages.json，否则 Validate 会拒。
void PostToSettingsPage(const json::value &message)
{
    if (!g_native)
        return;
    PostToPage(string_to_wstring(json::serialize(message)));
}

// restartServer 的回执。页面那个「3 秒后恢复按钮」的定时器挂在设置窗口上，窗口一隐藏
// 就随之失效，按钮会永远停在「重启中…」，所以由宿主在重启流程里统一发这一条。
void PostRestartServerDone(bool ok)
{
    PostToSettingsPage(
        json::value{{"type", "restartServerDone"}, {"protocolVersion", metasequoia::webview::Version}, {"ok", ok}});
}

// 按 [sync] 配置造一个传输层实例。凭据已在配置层解密，这里直接用。
// 配置不完整时返回空指针并把原因写进 message，调用方据此回执给页面。
//
// allow_disabled 只给「测试连接」用：那个按钮就是在用户开同步之前验证地址和凭据的，
// 被 enabled 挡住会看到一个和连接无关的「请先在设置里打开」。
std::unique_ptr<user_data_sync::RemoteStore> MakeSyncStore(const SyncConfig &config, bool allow_disabled,
                                                           std::string &message)
{
    if (!config.enabled && !allow_disabled)
    {
        message = "同步未开启，请先在设置里打开。";
        return nullptr;
    }
    if (config.backend == "webdav")
    {
        if (config.webdav_url.empty())
        {
            message = "请先填写 WebDAV 地址。";
            return nullptr;
        }
        user_data_sync::WebDavOptions options;
        options.base_url = config.webdav_url;
        options.username = config.webdav_username;
        options.password = config.webdav_password;
        return user_data_sync::MakeWebDavStore(std::move(options));
    }
    if (config.backend == "s3")
    {
        if (config.s3_endpoint.empty() || config.s3_bucket.empty())
        {
            message = "请先填写 S3 服务地址与存储桶。";
            return nullptr;
        }
        user_data_sync::S3Options options;
        options.endpoint = config.s3_endpoint;
        options.region = config.s3_region;
        options.bucket = config.s3_bucket;
        options.access_key = config.s3_access_key;
        options.secret_key = config.s3_secret_key;
        // 路径风格完全按用户勾选：AWS 官方域名需要虚拟主机风格（不勾），MinIO / R2 / B2
        // 需要路径风格（勾）。不做域名猜测，否则勾选框显示的状态会和实际行为相反。
        options.path_style = config.s3_path_style;
        options.prefix = config.s3_prefix;
        return user_data_sync::MakeS3Store(std::move(options));
    }
    message = "请先选择同步方式。";
    return nullptr;
}

// 冷启动打点：设置 METASEQUOIA_IME_SETTINGS_TRACE=1 后，各阶段距进程启动的毫秒数追加到
// %TEMP%\metasequoia-settings-startup.log。UI 线程和 worker 都会调用。
void TraceStartup(const char *stage)
{
    static const bool enabled = [] {
        wchar_t value[8]{};
        return GetEnvironmentVariableW(L"METASEQUOIA_IME_SETTINGS_TRACE", value, 8) > 0 && value[0] == L'1';
    }();
    if (!enabled)
        return;
    static const LONGLONG start = [] {
        FILETIME creation{}, exit{}, kernel{}, user{};
        GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user);
        return static_cast<LONGLONG>((static_cast<ULONGLONG>(creation.dwHighDateTime) << 32) | creation.dwLowDateTime);
    }();
    FILETIME now_ft{};
    GetSystemTimePreciseAsFileTime(&now_ft);
    const LONGLONG now =
        static_cast<LONGLONG>((static_cast<ULONGLONG>(now_ft.dwHighDateTime) << 32) | now_ft.dwLowDateTime);
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    const std::filesystem::path path = std::filesystem::path(temp) / L"metasequoia-settings-startup.log";
    FILE *file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"a") == 0 && file)
    {
        fprintf(file, "%lu %8.1f ms  %s\n", GetCurrentProcessId(), static_cast<double>(now - start) / 10000.0, stage);
        fclose(file);
    }
}

void ShowSection(const char *page)
{
    if (g_native)
    {
        g_native->ShowPage(page);
    }
}

void ApplySettingsChromeTheme(HWND hwnd = nullptr)
{
    const HWND target = hwnd ? hwnd : g_settings_hwnd;
    const bool light = g_settings_light;
    if (target)
    {
        BOOL dark = light ? FALSE : TRUE;
        DwmSetWindowAttribute(target, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    }
}

void ResetTitlebarHoverAfterVisibilityChange()
{
    if (g_native)
    {
        g_native->ResetTransientState();
    }
}

SerialTaskQueue::Completion ConfigCompletion(bool refresh_skin_catalog = false, bool force_snapshot = false)
{
    TraceStartup(refresh_skin_catalog ? "worker: BuildConfigMessage(skins) begin" : "worker: BuildConfigMessage begin");
    g_candidate_skins.root = std::filesystem::path(CommonUtils::get_ime_data_path_w()) / L"skins";
    if (refresh_skin_catalog)
    {
        g_candidate_skins.scan = CandidateSkinCatalog::Scan(g_candidate_skins.root);
        ++g_candidate_skins.revision;
    }
    auto message = settings_config_bridge::BuildConfigMessage(g_candidate_skins);
    TraceStartup("worker: BuildConfigMessage end");
    const bool light = ResolveConfiguredTheme(GetConfiguredThemeSettings()) == "light";
    return [message = std::move(message), light, linger = GetConfiguredSettingsWindowLinger(),
            traditional = GetConfiguredSettingsTraditional(), force_snapshot] {
        g_settings_light = light;
        g_settings_window_linger = linger;
        g_settings_traditional = traditional;
        ApplySettingsChromeTheme();
        if (g_native)
            g_native->SetLightTheme(light);
        if (FrontendReady() && (force_snapshot || message != g_last_config_message))
        {
            if (PostToPage(message))
            {
                g_last_config_message = message;
                TraceStartup("ui: config posted to page");
            }
        }
        else if (!FrontendReady())
        {
            TraceStartup("ui: config dropped (window not ready)");
        }
    };
}

void PostConfig(bool refresh_skin_catalog = false)
{
    if (!g_worker || g_closing)
        return;
    g_worker->Submit([refresh_skin_catalog] { return ConfigCompletion(refresh_skin_catalog); });
}

bool CopyTextToClipboard(HWND hwnd, const std::wstring &text)
{
    if (!OpenClipboard(hwnd))
        return false;
    EmptyClipboard();

    const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!memory)
    {
        CloseClipboard();
        return false;
    }

    void *destination = GlobalLock(memory);
    if (!destination)
    {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }

    memcpy(destination, text.c_str(), bytes);
    GlobalUnlock(memory);
    if (!SetClipboardData(CF_UNICODETEXT, memory))
    {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }

    CloseClipboard();
    return true;
}

std::filesystem::path StatisticsDatabasePath()
{
    return std::filesystem::path(CommonUtils::get_ime_data_path_w()) / L"stats.db";
}

// The local calendar day "today" is bucketed into. GetLocalTime resolves the
// current timezone and DST, matching the Server-side aggregator's resolver.
int LocalTodayDayKey()
{
    SYSTEMTIME now{};
    GetLocalTime(&now);
    return MsimeStats::DayKeyOf(now.wYear, now.wMonth, now.wDay);
}

json::object OverviewToJson(const MsimeStats::Overview &overview)
{
    json::object categories;
    categories["cjk"] = overview.categories.cjk;
    categories["latin"] = overview.categories.latin;
    categories["digit"] = overview.categories.digit;
    categories["punct"] = overview.categories.punct;
    categories["other"] = overview.categories.other;

    json::array hourly;
    hourly.reserve(overview.today_hourly.size());
    for (const int64_t chars : overview.today_hourly)
        hourly.push_back(json::value(chars));

    json::array daily;
    daily.reserve(overview.daily.size());
    for (const MsimeStats::DailyRow &row : overview.daily)
    {
        json::object entry;
        entry["dayKey"] = row.day_key;
        entry["cjk"] = row.cjk;
        entry["latin"] = row.latin;
        entry["digit"] = row.digit;
        entry["punct"] = row.punct;
        entry["other"] = row.other;
        entry["activeMs"] = row.active_ms;
        entry["firstWordHits"] = row.first_word_hits;
        entry["firstWordTotal"] = row.first_word_total;
        daily.push_back(std::move(entry));
    }

    json::object result;
    result["hasData"] = overview.has_data;
    result["firstDayKey"] = overview.first_day_key;
    result["lastDayKey"] = overview.last_day_key;
    result["days"] = overview.days;
    result["totalChars"] = overview.total_chars;
    result["totalActiveMs"] = overview.total_active_ms;
    result["todayDayKey"] = overview.today_day_key;
    result["todayChars"] = overview.today_chars;
    result["todayActiveMs"] = overview.today_active_ms;
    result["averagePerDay"] = overview.average_per_day;
    result["currentStreak"] = overview.current_streak;
    result["longestStreak"] = overview.longest_streak;
    result["bestDayKey"] = overview.best_day_key;
    result["bestDayChars"] = overview.best_day_chars;
    result["todaySpeed"] = overview.today_speed;
    result["averageSpeed"] = overview.average_speed;
    result["fastestSpeed"] = overview.fastest_speed;
    result["fastestDayKey"] = overview.fastest_day_key;
    // optional 留空时写 JSON null：设置页按「无测量」渲染，绝不读成 0%。boost::json
    // 不认识 std::optional，须显式落成数值或 null。
    if (overview.today_first_word_ratio)
    {
        result["todayFirstWordRatio"] = *overview.today_first_word_ratio;
    }
    else
    {
        result["todayFirstWordRatio"] = json::value(nullptr);
    }
    if (overview.total_first_word_ratio)
    {
        result["totalFirstWordRatio"] = *overview.total_first_word_ratio;
    }
    else
    {
        result["totalFirstWordRatio"] = json::value(nullptr);
    }
    result["todayFirstWordTotal"] = overview.today_first_word_total;
    result["categories"] = std::move(categories);
    result["todayHourly"] = std::move(hourly);
    result["daily"] = std::move(daily);
    return result;
}

// Handles one statistics request on the worker thread. Each request opens the
// store, uses it and closes it: the settings process can exit at any time, the
// store carries no cross-request state, and all requests are serialised by the
// single serial task queue, so no in-process lock is needed. WAL plus the
// store's busy timeout arbitrate with the Server process that writes the same
// file.
json::object HandleStatsRequest(const json::object &data, HWND hwnd)
{
    const std::string request_id = json::value_to<std::string>(data.at("requestId"));
    const std::string action = json::value_to<std::string>(data.at("action"));
    json::object response;
    response["requestId"] = request_id;
    response["action"] = action;
    response["ok"] = true;
    response["message"] = "成功";

    if (action == "openDirectory")
    {
        const std::filesystem::path directory = StatisticsDatabasePath().parent_path();
        std::error_code error_code;
        std::filesystem::create_directories(directory, error_code);
        ShellExecuteW(hwnd, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        response["message"] = "已打开数据目录";
        return response;
    }
    if (action != "overview" && action != "clearAll")
    {
        response["ok"] = false;
        response["message"] = "未知的统计操作。";
        return response;
    }

    // The missing-file check is the observable half of "recording is off by
    // default": Store::Open always opens with SQLITE_OPEN_CREATE, so merely
    // browsing statistics must not create stats.db.
    std::error_code exists_error;
    const std::filesystem::path database_path = StatisticsDatabasePath();
    const bool database_exists = std::filesystem::exists(database_path, exists_error) && !exists_error;
    std::unique_ptr<MsimeStats::Store> store;
    if (database_exists)
    {
        std::string error;
        store = MsimeStats::Store::Open(database_path, error);
        if (!store)
        {
            response["ok"] = false;
            response["message"] = "无法打开统计数据库：" + error;
            return response;
        }
    }

    const int today = LocalTodayDayKey();
    if (action == "clearAll")
    {
        int64_t removed_days = 0;
        if (store)
        {
            std::string error;
            if (!store->ClearAll(removed_days, error))
            {
                response["ok"] = false;
                response["message"] = "清空统计数据失败：" + error;
                return response;
            }
        }
        response["removedDays"] = removed_days;
        response["message"] =
            removed_days > 0 ? "已清空 " + std::to_string(removed_days) + " 天数据" : "没有需要清空的数据";
    }

    MsimeStats::Overview overview;
    if (store)
    {
        std::vector<MsimeStats::DailyRow> daily;
        std::vector<MsimeStats::HourlyRow> hourly;
        std::string error;
        if (!store->DailyRows(daily, error) || !store->HourlyRows(today, hourly, error))
        {
            response["ok"] = false;
            response["message"] = "读取统计数据失败：" + error;
            return response;
        }
        overview = MsimeStats::ComputeOverview(daily, hourly, today);
    }
    else
    {
        // Derive the empty overview through the same path so the JSON shape is
        // identical (24 zeroed hour buckets, zeroed categories).
        overview = MsimeStats::ComputeOverview({}, {}, today);
    }
    response["overview"] = OverviewToJson(overview);
    if (action == "overview")
        response["message"] = "已加载统计数据";
    return response;
}

// The settings window posts its requests as webview-contract client messages, validated here
// against the same contract as every other surface.
void HandleClientMessage(HWND hwnd, const std::string &raw)
{
    if (g_closing || !g_worker)
        return;

    try
    {
        json::value value = json::parse(raw);
        if (!metasequoia::webview::Validate(value, "client", "settings"))
            return;
        const std::string type = json::value_to<std::string>(value.at("type"));
        if (type == "configRequest")
        {
            TraceStartup("ui: configRequest");
            // A snapshot sent before the new document installed its listener may be lost.
            g_last_config_message.clear();
            PostConfig(false);
            PostMessageW(hwnd, kScanSkinCatalog, 0, 0);
        }
        else if (type == "skinCatalogRequest")
        {
            g_worker->Submit([] {
                auto completion = ConfigCompletion(true);
                NotifyImeServerCandidateSkinRefresh();
                return completion;
            });
        }
        else if (type == "openSkinDirectory")
        {
            const std::filesystem::path skins = std::filesystem::path(CommonUtils::get_ime_data_path_w()) / L"skins";
            std::error_code ec;
            std::filesystem::create_directories(skins, ec);
            if (!ec)
                ShellExecuteW(hwnd, L"open", skins.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (type == "openLogDirectory")
        {
            // Keep in sync with the writer in src/log/candidate_diag_log.cpp: the
            // diagnostics live under the data directory, not on the Desktop.
            const std::filesystem::path logs = std::filesystem::path(CommonUtils::get_ime_data_path_w()) / L"logs";
            std::error_code ec;
            std::filesystem::create_directories(logs, ec);
            if (!ec)
                ShellExecuteW(hwnd, L"open", logs.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (type == "openHelpcodeDirectory")
        {
            const std::filesystem::path directory = metasequoia::path_from_utf8(GetCustomHelpcodeDirectory().c_str());
            std::error_code ec;
            std::filesystem::create_directories(directory, ec);
            if (!ec)
                ShellExecuteW(hwnd, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (type == "openShuangpinDirectory")
        {
            const std::filesystem::path directory = metasequoia::path_from_utf8(GetCustomShuangpinDirectory().c_str());
            std::error_code ec;
            std::filesystem::create_directories(directory, ec);
            if (!ec)
                ShellExecuteW(hwnd, L"open", directory.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (type == "collocationModelDownload")
        {
            // 后台线程下载，进度随下一次配置快照回给页面；页面在下载态轮询 configRequest。
            // 忙碌（其他模型在下载）时 StartDownload 拒绝，页面在下载态禁用其余下载按钮。
            collocation::StartDownload(json::value_to<std::string>(value.at("data").at("modelId")));
            PostConfig(false);
        }
        else if (type == "collocationModelDelete")
        {
            // 下载中与当前生效解析的 id 在 DeleteModel 里拒绝；无论成败都回快照刷新列表。
            collocation::DeleteModel(json::value_to<std::string>(value.at("data").at("modelId")));
            PostConfig(false);
        }
        else if (type == "collocationModelImport")
        {
            // 应用内下载太慢时，用户可以用浏览器下好再导入；选择对话框在 UI 线程模态弹出，
            // 复制与格式校验在后台线程，进度同样随快照回放（页面在 importing 态轮询）。
            const std::string model_id = json::value_to<std::string>(value.at("data").at("modelId"));
            const std::filesystem::path source = collocation::PromptForModelFile(hwnd);
            if (!source.empty())
                collocation::ImportModel(model_id, source);
            PostConfig(false);
        }
        else if (type == "collocationModelStatusRequest")
        {
            PostConfig(false);
        }
        else if (type == "localAsrModelDownload")
        {
            // 本地语音模型：缺什么补什么（运行库、VAD、模型），进度随快照回放，页面在忙碌态轮询。
            local_asr_download::StartDownload(json::value_to<std::string>(value.at("data").at("modelId")));
            PostConfig(false);
        }
        else if (type == "localAsrModelImport")
        {
            const std::string model_id = json::value_to<std::string>(value.at("data").at("modelId"));
            const std::filesystem::path source = local_asr_download::PromptForFile(hwnd);
            if (!source.empty())
                local_asr_download::Import(model_id, source);
            PostConfig(false);
        }
        else if (type == "localAsrModelDelete")
        {
            local_asr_download::Delete(json::value_to<std::string>(value.at("data").at("modelId")));
            PostConfig(false);
        }
        else if (type == "localAsrModelStatusRequest")
        {
            PostConfig(false);
        }
        else if (type == "neuralModelDownload")
        {
            // 与八股文模型同一套：后台下载，进度随快照回放，页面在下载态轮询。
            neural_model::StartDownload();
            PostConfig(false);
        }
        else if (type == "neuralModelImport")
        {
            const std::filesystem::path source = neural_model::PromptForModelFile(hwnd);
            if (!source.empty())
                neural_model::ImportModel(source);
            PostConfig(false);
        }
        else if (type == "neuralModelDelete")
        {
            neural_model::DeleteModel();
            PostConfig(false);
        }
        else if (type == "neuralModelStatusRequest")
        {
            PostConfig(false);
        }
        else if (type == "latticeModelDownload")
        {
            // 词格语言模型 sc.lm，与神经模型同一套：后台下载，进度随快照回放，页面在下载态轮询。
            lattice_model::StartDownload();
            PostConfig(false);
        }
        else if (type == "latticeModelImport")
        {
            const std::filesystem::path source = lattice_model::PromptForModelFile(hwnd);
            if (!source.empty())
                lattice_model::ImportModel(source);
            PostConfig(false);
        }
        else if (type == "latticeModelDelete")
        {
            // Server 映射着文件时删不掉，DeleteModel 改留删除标记，快照里 deletePending 提示重启。
            lattice_model::DeleteModel();
            PostConfig(false);
        }
        else if (type == "latticeModelStatusRequest")
        {
            PostConfig(false);
        }
        else if (type == "configUpdate")
        {
            const auto data = value.at("data").as_object();
            g_worker->Submit([data] {
                const bool saved = settings_config_bridge::ApplyConfigUpdate(data);
                const std::string path = json::value_to<std::string>(data.at("path"));
                // The shortcut editor waits for persisted state even for a failed/no-op write.
                const bool force_snapshot = settings_config_bridge::IsInputStateShortcutPath(path);
                auto completion = ConfigCompletion(false, force_snapshot);
                return [saved, completion = std::move(completion)] {
                    completion();
                    if (!saved)
                        ShowSettingsFailure(L"设置保存失败，请重试");
                };
            });
        }
        else if (type == "apiCredentialTest")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            ApiCredentialTest::Request request;
            request.service = json::value_to<std::string>(data.at("service"));
            for (const auto &[key, item] : data.at("config").as_object())
            {
                if (item.is_string())
                    request.config.emplace(std::string(key), json::value_to<std::string>(item));
            }
            g_worker->Submit([request_id, request = std::move(request)]() -> SerialTaskQueue::Completion {
                ApiCredentialTest::Result result;
                try
                {
                    result = ApiCredentialTest::Run(request);
                }
                catch (...)
                {
                    result = {false, "测试失败：内部错误。"};
                }
                json::value response = {{"type", "apiCredentialTestResult"},
                                        {"requestId", request_id},
                                        {"ok", result.ok},
                                        {"message", result.message},
                                        {"protocolVersion", metasequoia::webview::Version}};
                if (!metasequoia::webview::Validate(response, "server"))
                    throw std::runtime_error("Invalid API credential test response");
                auto message = string_to_wstring(json::serialize(response));
                return [message = std::move(message)] { PostToPage(message); };
            });
        }
        else if (type == "apiModelList")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            ApiCredentialTest::Request request;
            request.service = json::value_to<std::string>(data.at("service"));
            for (const auto &[key, item] : data.at("config").as_object())
            {
                if (item.is_string())
                    request.config.emplace(std::string(key), json::value_to<std::string>(item));
            }
            g_worker->Submit([request_id, request = std::move(request)]() -> SerialTaskQueue::Completion {
                ApiCredentialTest::ModelListResult result;
                try
                {
                    result = ApiCredentialTest::FetchModels(request);
                }
                catch (...)
                {
                    result = {false, "获取模型列表失败：内部错误。", {}};
                }
                json::array models_array;
                for (const auto &m : result.models)
                    models_array.push_back(json::value(m));
                json::value response = {{"type", "apiModelListResult"},
                                        {"requestId", request_id},
                                        {"ok", result.ok},
                                        {"message", result.message},
                                        {"models", std::move(models_array)},
                                        {"protocolVersion", metasequoia::webview::Version}};
                if (!metasequoia::webview::Validate(response, "server"))
                    throw std::runtime_error("Invalid API model list response");
                auto message = string_to_wstring(json::serialize(response));
                return [message = std::move(message)] { PostToPage(message); };
            });
        }
        else if (type == "aiProviderSync")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            std::vector<AiAssistant::AiProvider> entries;
            for (const auto &item : data.at("entries").as_array())
            {
                const auto &object = item.as_object();
                AiAssistant::AiProvider entry;
                entry.id = json::value_to<std::string>(object.at("id"));
                entry.name = json::value_to<std::string>(object.at("name"));
                entry.endpoint = json::value_to<std::string>(object.at("endpoint"));
                entry.token = json::value_to<std::string>(object.at("token"));
                entry.model = json::value_to<std::string>(object.at("model"));
                entries.push_back(std::move(entry));
            }
            const bool ok = SetAiAssistantProviders(entries);
            const std::string result_message = ok ? "已保存 " + std::to_string(entries.size()) + " 个服务商"
                                                  : "保存失败：服务商列表为空或包含无效条目。";
            json::value response = {{"type", "aiProviderSyncResult"},
                                    {"requestId", request_id},
                                    {"ok", ok},
                                    {"message", result_message},
                                    {"protocolVersion", metasequoia::webview::Version}};
            if (!metasequoia::webview::Validate(response, "server"))
                throw std::runtime_error("Invalid AI provider sync response");
            auto message = string_to_wstring(json::serialize(response));
            g_worker->Submit([message = std::move(message)]() -> SerialTaskQueue::Completion {
                return [message] { PostToPage(message); };
            });
        }
        else if (type == "openKeyboardPanel")
        {
            OpenKeyboardPanelApplication();
        }
        else if (type == "openHandwritingPanel")
        {
            OpenHandwritingPanelApplication();
        }
        else if (type == "restartServer")
        {
            // 入口已保证 g_worker 非空且未在关闭：从那里到这里只经过 JSON 解析和这次同步的
            // 管道写，都不泵消息，所以 g_closing / g_worker 中途不会变。若有哪个分支被改成
            // 会泵消息的等待，就要改回「发送后重新检查状态、不可用也发回执」的写法。
            const bool ok = NotifyImeServerRestart();
            if (!ok)
            {
                ShowSettingsFailure(L"未能重启输入法进程，请稍后重试");
            }
            else
            {
                // Watchdog 拉起新 Server 后才会落位 .gram.new；设置进程不会因为这次重启
                // 收到配置变化，所以在接下来几秒主动拉快照，待更新清掉或次数用完就停。
                // 不重启设置进程：避免单实例/重开时序问题和窗口闪现。
                g_restart_refresh_remaining = kRestartRefreshTicks;
                SetTimer(hwnd, kRestartRefreshTimer, 500, nullptr);
            }
            // 回执只有一个出口：无论重启是否成功，页面按 restartServerDone 恢复按钮。
            PostRestartServerDone(ok);
        }
        else if (type == "userDataBackupRequest")
        {
            const auto &data = value.at("data").as_object();
            const std::string action = json::value_to<std::string>(data.at("action"));
            const std::string path = json::value_to<std::string>(data.at("path"));
            const bool include_models = data.contains("includeModels") && data.at("includeModels").as_bool();
            const auto post_done = [](const std::string &action, const bool ok, const std::string &message) {
                json::value response = {{"type", "userDataBackupDone"},
                                        {"action", action},
                                        {"ok", ok},
                                        {"message", message},
                                        {"protocolVersion", metasequoia::webview::Version}};
                if (metasequoia::webview::Validate(response, "server"))
                    PostToPage(string_to_wstring(json::serialize(response)));
            };
            if (action != "export" && action != "import")
            {
                post_done(action, false, "未知的备份操作。");
            }
            else if (g_user_data_backup_busy.exchange(true))
            {
                // A DPI rebuild recreates the About page and its disabled buttons;
                // the process-wide flag keeps a second import from queueing behind
                // the first one and stopping/restarting the Server twice.
                post_done(action, false, "已有备份操作正在进行，请稍后再试。");
            }
            else
            {
                try
                {
                    g_worker->Submit([action, path, include_models, post_done]() -> SerialTaskQueue::Completion {
                        std::string message;
                        bool ok = false;
                        try
                        {
                            const SettingsUserDataBackup::Hooks hooks = SettingsUserDataBackup::ProductionHooks();
                            // Path conversion, the backup itself and the config reload all
                            // stay under this handler: an exception past it would escape the
                            // worker and leave the global busy flag set forever.
                            const std::filesystem::path target = std::filesystem::u8path(path);
                            if (action == "export")
                                ok = SettingsUserDataBackup::Export(target, include_models, hooks, message);
                            else
                                ok = SettingsUserDataBackup::Import(target, hooks, message);
                            // An import may have replaced config.toml even when a later step
                            // failed. Reloading on the worker keeps the settings process in
                            // step with the disk.
                            if (action == "import")
                                InitImeConfig();
                        }
                        catch (...)
                        {
                            ok = false;
                            message = "用户数据备份失败，请重试。";
                        }
                        return [action, ok, message = std::move(message), refresh = action == "import", post_done] {
                            g_user_data_backup_busy.store(false);
                            post_done(action, ok, message);
                            // g_worker may already be stopping after the window closed; PostConfig
                            // checks that itself and never touches a dead queue.
                            if (refresh)
                                PostConfig(true);
                        };
                    });
                }
                catch (...)
                {
                    g_user_data_backup_busy.store(false);
                    post_done(action, false, "用户数据备份失败，请重试。");
                }
            }
        }
        else if (type == "userDataSyncRequest")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            const std::string action = json::value_to<std::string>(data.at("action"));
            const std::string device_id =
                data.contains("deviceId") ? json::value_to<std::string>(data.at("deviceId")) : std::string();
            const auto post_sync = [](const std::string &request_id, const std::string &action, const bool ok,
                                      const std::string &message, const json::array &devices,
                                      const bool include_devices, const std::string &local_device_id) {
                json::value response = {{"type", "userDataSyncResponse"},
                                        {"requestId", request_id},
                                        {"action", action},
                                        {"ok", ok},
                                        {"message", message},
                                        {"protocolVersion", metasequoia::webview::Version}};
                // 列表类回执必须始终带 devices，哪怕是空数组：页面靠它判断"云端已经清空"
                // 并重建设备列表。只在非空时下发会让旧行留在界面上。
                if (include_devices)
                    response.as_object()["devices"] = devices;
                if (!local_device_id.empty())
                    response.as_object()["localDeviceId"] = local_device_id;
                if (metasequoia::webview::Validate(response, "server"))
                    PostToSettingsPage(response);
            };
            if (action != "probe" && action != "listDevices" && action != "upload" && action != "download")
            {
                post_sync(request_id, action, false, "未知的同步操作。", json::array{}, false, {});
            }
            else if (g_user_data_sync_busy.exchange(true))
            {
                // 上传会生成完整归档、下载会覆盖本地数据，两者都不能并行。
                post_sync(request_id, action, false, "已有同步操作正在进行，请稍后再试。", json::array{}, false, {});
            }
            else
            {
                try
                {
                    const bool submitted = g_worker->Submit([request_id, action, device_id,
                                                             post_sync]() -> SerialTaskQueue::Completion {
                        std::string message;
                        bool ok = false;
                        json::array devices;
                        bool import_after_download = false;
                        std::filesystem::path downloaded;
                        std::string local_device_id;
                        // 本机设备标识不依赖 store 是否构造成功：probe / upload 失败时也要能标出
                        // 本机那一行并禁用它的「恢复…」，否则用户可以对自己的快照点恢复。
                        {
                            std::string id_message;
                            local_device_id = user_data_sync::LoadOrCreateDeviceId(
                                std::filesystem::path(CommonUtils::get_ime_data_path_w()), id_message);
                        }
                        try
                        {
                            const SyncConfig config = GetConfiguredSync();
                            auto store = MakeSyncStore(config, action == "probe", message);
                            if (!store)
                            {
                                // MakeSyncStore 已经把原因写进 message。
                            }
                            else
                            {
                                user_data_sync::SyncOptions options;
                                options.keep_snapshots = config.keep_snapshots;
                                options.include_models = config.include_models;
                                user_data_sync::SyncService service(
                                    std::move(store), std::filesystem::path(CommonUtils::get_ime_data_path_w()),
                                    options);
                                if (action == "probe")
                                {
                                    ok = service.Probe(message);
                                }
                                else if (action == "listDevices")
                                {
                                    std::vector<user_data_sync::DeviceInfo> listed;
                                    ok = service.ListDevices(listed, message);
                                    for (const user_data_sync::DeviceInfo &info : listed)
                                    {
                                        devices.push_back(json::value{{"deviceId", info.device_id},
                                                                      {"hostname", info.hostname},
                                                                      {"uploadedUnix", info.uploaded_unix},
                                                                      {"size", static_cast<std::int64_t>(info.size)}});
                                    }
                                }
                                else if (action == "upload")
                                {
                                    const SettingsUserDataBackup::Context context =
                                        SettingsUserDataBackup::DefaultContext();
                                    const SettingsUserDataBackup::Hooks hooks =
                                        SettingsUserDataBackup::ProductionHooks();
                                    // 上传不重算凭据：归档里的 config.toml 在写之前就被清洗掉，
                                    // 远端永远不会出现 DPAPI 密文。
                                    const user_data_sync::UploadResult result = service.Upload(
                                        [&context, &hooks, include_models = config.include_models](
                                            const std::filesystem::path &destination, std::string &build_message) {
                                            return SettingsUserDataBackup::ExportSanitized(
                                                context, destination, include_models, hooks,
                                                [](const std::string &text) {
                                                    return user_data_sync::StripCredentials(text);
                                                },
                                                build_message);
                                        },
                                        {});
                                    ok = result.ok;
                                    message = result.message;
                                }
                                else // download
                                {
                                    const user_data_sync::DownloadResult result = service.Download(device_id, {});
                                    ok = result.ok;
                                    message = result.message;
                                    if (result.ok)
                                    {
                                        downloaded = result.archive;
                                        import_after_download = true;
                                    }
                                }
                            }
                        }
                        catch (...)
                        {
                            ok = false;
                            message = "同步操作失败，请重试。";
                        }
                        // 恢复的落位必须在 worker 上做：Import 会停 Server 并等待进程退出，
                        // 对 Server 与 Watchdog 各等最多 15 秒。放到 Completion（UI 线程）会把
                        // 设置窗口冻住整段时间，和 userDataBackupRequest 的既有做法也不一致。
                        if (import_after_download && ok)
                        {
                            std::string import_message;
                            try
                            {
                                SettingsUserDataBackup::MergeImportReport report;
                                ok = SettingsUserDataBackup::ImportMerging(
                                    downloaded, SettingsUserDataBackup::ProductionHooks(), report, import_message);
                                // 合并后的配置已经落盘，设置进程要跟上磁盘。
                                InitImeConfig();
                                if (ok)
                                {
                                    // 日志合并了但没回放时要说清楚：墓碑与远端权重要等下次
                                    // 安装才生效，不能只报"已恢复"。
                                    import_message = report.replay_skipped
                                                         ? "已从云端恢复并导入。部分词条改动要等下次安装时才生效。"
                                                         : "已从云端恢复并导入。";
                                }
                            }
                            catch (...)
                            {
                                ok = false;
                                import_message = "导入下载的备份失败，请重试。";
                            }
                            std::error_code remove_error;
                            std::filesystem::remove(downloaded, remove_error);
                            message = import_message;
                            import_after_download = false;
                        }
                        return [request_id, action, ok, message = std::move(message), devices, local_device_id,
                                post_sync] {
                            g_user_data_sync_busy.store(false);
                            post_sync(request_id, action, ok, message, devices, action == "listDevices",
                                      local_device_id);
                            // 配置被合并过才需要刷新快照；这里无法区分，统一刷一次代价很小。
                            if (action == "download" && ok)
                                PostConfig(true);
                        };
                    });
                    // Submit 在队列已经停止时返回 false。不处理的话 busy 会永久停在 true，
                    // 之后所有同步请求都回「已有同步操作正在进行」。
                    if (!submitted)
                    {
                        g_user_data_sync_busy.store(false);
                        post_sync(request_id, action, false, "设置窗口正在关闭，同步已取消。", json::array{}, false,
                                  {});
                    }
                }
                catch (...)
                {
                    g_user_data_sync_busy.store(false);
                    post_sync(request_id, action, false, "同步操作失败，请重试。", json::array{}, false, {});
                }
            }
        }
        else if (type == "openExternalUrl")
        {
            const std::string url = json::value_to<std::string>(value.at("data"));
            if (url.rfind("https://", 0) == 0)
                ShellExecuteW(hwnd, L"open", string_to_wstring(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        else if (type == "copyText")
        {
            CopyTextToClipboard(hwnd, string_to_wstring(json::value_to<std::string>(value.at("data"))));
        }
        else if (type == "dictionaryRequest")
        {
            const auto data = value.at("data").as_object();
            g_worker->Submit([data]() -> SerialTaskQueue::Completion {
                json::value response;
                try
                {
                    response = SettingsDictionary::HandleRequest(data);
                }
                catch (...)
                {
                    response =
                        json::object{{"ok", false}, {"message", "词库操作失败，请重试"}, {"rows", json::array{}}};
                }
                auto &object = response.as_object();
                object["type"] = "dictionaryResponse";
                object["requestId"] = data.at("requestId");
                object["action"] = data.at("action");
                object["dictionary"] = data.at("dictionary");
                object["protocolVersion"] = metasequoia::webview::Version;
                if (!metasequoia::webview::Validate(response, "server"))
                {
                    // 每个请求都必须有回执：词库面板的批量导入按 requestId 等回执推进下一个文件，
                    // 这里丢掉响应会让面板一直停在「正在导入」，之后的导入全被挡住。
                    // 换成一份只带必填字段的失败回执，它不依赖处理结果，必然通过校验。
                    response = json::object{{"type", "dictionaryResponse"},
                                            {"requestId", data.at("requestId")},
                                            {"action", data.at("action")},
                                            {"dictionary", data.at("dictionary")},
                                            {"ok", false},
                                            {"message", "词库操作失败，请重试"},
                                            {"rows", json::array{}},
                                            {"protocolVersion", metasequoia::webview::Version}};
                    if (!metasequoia::webview::Validate(response, "server"))
                        throw std::runtime_error("Invalid dictionary response");
                }
                auto message = string_to_wstring(json::serialize(response));
                return [message = std::move(message)] { PostToPage(message); };
            });
        }
        else if (type == "defaultImeRequest")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            const std::string action = json::value_to<std::string>(data.at("action"));
            if (action == "openSystemSettings")
                default_input_method::OpenSystemSettings(hwnd);
            // 设为默认会调用 input.dll 并复核注册表，放到工作线程，避免卡住设置窗口。
            g_worker->Submit([request_id, action]() -> SerialTaskQueue::Completion {
                bool ok = true;
                std::string message;
                if (action == "setDefault")
                {
                    ok = default_input_method::SetAsDefault(message);
                    if (ok)
                        message = "已设为默认输入法，水杉输入法在中文（简体）中排第一位。";
                }
                const default_input_method::Status status = default_input_method::QueryStatus();
                json::value response = {{"type", "defaultImeResponse"},
                                        {"requestId", request_id},
                                        {"action", action},
                                        {"ok", ok},
                                        {"message", message},
                                        {"enabled", status.enabled},
                                        {"isDefault", status.is_default},
                                        {"protocolVersion", metasequoia::webview::Version}};
                if (!metasequoia::webview::Validate(response, "server"))
                    throw std::runtime_error("Invalid default IME response");
                auto serialized = string_to_wstring(json::serialize(response));
                return [serialized = std::move(serialized)] { PostToPage(serialized); };
            });
        }
        else if (type == "gameCompatRequest")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            const std::string action = json::value_to<std::string>(data.at("action"));
            const bool enabled = data.contains("enabled") && data.at("enabled").as_bool();
            const std::wstring name =
                data.contains("name") ? string_to_wstring(json::value_to<std::string>(data.at("name"))) : L"";
            // Apply waits for the UAC prompt and the elevated instance; keep it off the window thread.
            g_worker->Submit([request_id, action, enabled, name, hwnd]() -> SerialTaskQueue::Completion {
                bool ok = true;
                std::string message;
                if (action == "apply")
                {
                    ok = game_compat_name::Apply(hwnd, enabled, name, message);
                    if (ok)
                        message = enabled ? "已应用。请完全退出并重新启动游戏后生效。"
                                          : "已恢复原名称。请重新启动游戏后生效。";
                }
                const game_compat_name::Status status = game_compat_name::QueryStatus();
                json::value response = {
                    {"type", "gameCompatResponse"},
                    {"requestId", request_id},
                    {"action", action},
                    {"ok", ok},
                    {"message", message},
                    {"enabled", status.enabled},
                    {"name", wstring_to_string(status.name)},
                    {"registeredName", wstring_to_string(status.registeredName)},
                    {"defaultName", wstring_to_string(std::wstring(game_compat_name::kDefaultName))},
                    {"protocolVersion", metasequoia::webview::Version}};
                if (!metasequoia::webview::Validate(response, "server"))
                    throw std::runtime_error("Invalid game compat response");
                auto serialized = string_to_wstring(json::serialize(response));
                return [serialized = std::move(serialized)] { PostToPage(serialized); };
            });
        }
        else if (type == "profileIconRequest")
        {
            const auto &data = value.at("data").as_object();
            const std::string request_id = json::value_to<std::string>(data.at("requestId"));
            const std::string action = json::value_to<std::string>(data.at("action"));
            const std::string icon = data.contains("icon") ? json::value_to<std::string>(data.at("icon")) : "";
            // The picker is modal on the window thread; conversion and the UAC wait run on the worker.
            std::filesystem::path image;
            bool cancelled = false;
            if (action == "import")
            {
                image = profile_icon::PromptForImage(hwnd);
                cancelled = image.empty();
            }
            const std::filesystem::path assets =
                std::filesystem::path(CommonUtils::get_ime_data_path_w()) / L"assets" / L"settings";
            g_worker->Submit(
                [request_id, action, icon, image, cancelled, assets, hwnd]() -> SerialTaskQueue::Completion {
                    bool ok = true;
                    std::string message;
                    if (action == "apply")
                    {
                        ok = profile_icon::ApplyBuiltin(hwnd, icon, assets, message);
                        if (ok)
                            message = "已更换输入法图标。";
                    }
                    else if (action == "import" && !cancelled)
                    {
                        ok = profile_icon::ApplyCustom(hwnd, image, message);
                        if (ok)
                            message = "已更换为自定义图标。";
                    }
                    const profile_icon::Status status = profile_icon::QueryStatus();
                    json::value response = {{"type", "profileIconResponse"},
                                            {"requestId", request_id},
                                            {"action", action},
                                            {"ok", ok},
                                            {"message", message},
                                            {"cancelled", cancelled},
                                            {"icon", status.choice},
                                            {"iconFile", wstring_to_string(status.iconFile)},
                                            {"protocolVersion", metasequoia::webview::Version}};
                    if (!metasequoia::webview::Validate(response, "server"))
                        throw std::runtime_error("Invalid profile icon response");
                    auto serialized = string_to_wstring(json::serialize(response));
                    return [serialized = std::move(serialized)] { PostToPage(serialized); };
                });
        }
        else if (type == "statsRequest")
        {
            const auto data = value.at("data").as_object();
            g_worker->Submit([data, hwnd]() -> SerialTaskQueue::Completion {
                json::object response;
                try
                {
                    response = HandleStatsRequest(data, hwnd);
                }
                catch (...)
                {
                    response["ok"] = false;
                    response["message"] = "统计操作失败，请重试";
                }
                response["requestId"] = data.at("requestId");
                response["action"] = data.at("action");
                response["type"] = "statsResponse";
                response["protocolVersion"] = metasequoia::webview::Version;
                if (!metasequoia::webview::Validate(response, "server"))
                    throw std::runtime_error("Invalid statistics response");
                auto message = string_to_wstring(json::serialize(response));
                return [message = std::move(message)] { PostToPage(message); };
            });
        }
    }
    catch (const std::exception &)
    {
        // Ignore malformed messages from the page; the next snapshot restores its state.
    }
}

// 隐藏或关闭窗口时按着的键不会再有抬起送到这里，不放掉抓取的话下一次抬起会落到隐藏的窗口上。
void ReleaseMouseCapture(HWND hwnd)
{
    if (GetCapture() == hwnd)
        ReleaseCapture();
}

int TopNonClientInset(HWND hwnd)
{
    const UINT dpi = GetDpiForWindow(hwnd);
    const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE));
    const DWORD ex_style = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
    RECT caption{}, no_caption{};
    AdjustWindowRectExForDpi(&caption, style, FALSE, ex_style, dpi);
    AdjustWindowRectExForDpi(&no_caption, style & ~WS_CAPTION, FALSE, ex_style, dpi);
    return no_caption.top - caption.top + GetSystemMetricsForDpi(SM_CYSIZEFRAME, dpi) +
           GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// 鼠标所在的显示器。
MONITORINFO CurrentMonitorInfo()
{
    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO info{sizeof(info)};
    if (!GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &info))
    {
        info.rcMonitor = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        info.rcWork = info.rcMonitor;
    }
    return info;
}

// 窗口当前的大小。最大化或最小化时取还原后的大小。
SettingsWindowSize MeasureSettingsWindow(HWND hwnd)
{
    WINDOWPLACEMENT placement{sizeof(placement)};
    GetWindowPlacement(hwnd, &placement);
    const bool minimized = IsIconic(hwnd);
    const bool maximized = IsZoomed(hwnd) || (minimized && (placement.flags & WPF_RESTORETOMAXIMIZED));
    RECT rect = placement.rcNormalPosition;
    // 贴边分屏时 rcNormalPosition 仍是贴边之前的大小，要取眼前的。
    if (!minimized && !maximized)
        GetWindowRect(hwnd, &rect);
    return {rect.right - rect.left, rect.bottom - rect.top, static_cast<int>(GetDpiForWindow(hwnd)), maximized};
}

// 按记住的大小或默认大小，把还原状态的窗口摆到当前屏幕（鼠标所在的那块）工作区的中间。
// 返回要不要最大化，由调用方在显示时处理。
bool PlaceSettingsWindow(HWND hwnd)
{
    const MONITORINFO monitor = CurrentMonitorInfo();
    const RECT &work = monitor.rcWork;
    // 先移过去：缩放比例不同时 WM_DPICHANGED 在这里处理完，后面量到的才是这块屏幕的值。
    SetWindowPos(hwnd, nullptr, work.left, work.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);

    // 窗口矩形含左右和底部不可见的缩放边框，从 DWM 的可见边界量出来，居中按看得见的部分算。
    RECT rect{};
    RECT visible{};
    GetWindowRect(hwnd, &rect);
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &visible, sizeof(visible))) ||
        visible.left < rect.left || visible.top < rect.top || visible.right > rect.right ||
        visible.bottom > rect.bottom || IsRectEmpty(&visible))
        visible = rect;

    settings_window_size::Display display;
    display.dpi = static_cast<int>(GetDpiForWindow(hwnd));
    display.screen = {monitor.rcMonitor.right - monitor.rcMonitor.left,
                      monitor.rcMonitor.bottom - monitor.rcMonitor.top};
    display.work = {work.right - work.left, work.bottom - work.top};
    display.frame = {(rect.right - rect.left) - (visible.right - visible.left),
                     (rect.bottom - rect.top) - (visible.bottom - visible.top)};

    std::optional<SettingsWindowSize> remembered;
    if (GetConfiguredBool(BoolConfig::SettingsRememberWindowSize))
        remembered = GetConfiguredSettingsWindowSize();
    const SIZE size =
        settings_window_size::FitToDisplay(remembered ? settings_window_size::ScaleToDpi(*remembered, display.dpi)
                                                      : settings_window_size::DefaultSize(display),
                                           display);
    const int x = work.left + (display.work.cx - (size.cx - display.frame.cx)) / 2 - (visible.left - rect.left);
    const int y = work.top + (display.work.cy - (size.cy - display.frame.cy)) / 2 - (visible.top - rect.top);
    SetWindowPos(hwnd, nullptr, x, y, size.cx, size.cy, SWP_NOZORDER | SWP_NOACTIVATE);

    g_opened_size = MeasureSettingsWindow(hwnd);
    g_opened_size.maximized = remembered && remembered->maximized;
    return g_opened_size.maximized;
}

// 收起窗口之前记下大小；开关关着就清掉旧记录，免得以后再打开时用上很久以前的大小。
void RememberSettingsWindowSize(HWND hwnd)
{
    if (!g_worker || !IsWindowVisible(hwnd))
        return;
    const SettingsWindowSize size = MeasureSettingsWindow(hwnd);
    const bool resized = !settings_window_size::IsSameSize(g_opened_size, size);
    // 排在用户刚拨的开关后面执行，读到的是最新的值。
    g_worker->Submit([size, resized]() -> SerialTaskQueue::Completion {
        try
        {
            if (!GetConfiguredBool(BoolConfig::SettingsRememberWindowSize))
                SetConfiguredSettingsWindowSize(std::nullopt);
            else if (resized)
                SetConfiguredSettingsWindowSize(size);
        }
        catch (...)
        { /* 窗口已经收起，记不下来就下次按原来的大小打开。 */
        }
        return {};
    });
}

// 重新露面：取消延迟退出，恢复渲染与配置轮询。
void CancelLinger(HWND hwnd)
{
    if (!g_lingering)
        return;
    g_lingering = false;
    KillTimer(hwnd, kLingerTimer);
    SetTimer(hwnd, kConfigReloadTimer, 300, nullptr);
}

void ActivateWindow(HWND hwnd)
{
    if (g_closing)
        return;
    if (g_lingering)
    {
        CancelLinger(hwnd);
        // 从驻留中打开和重新启动一样，按记住的大小或默认大小摆到屏幕中间。摆放要在还原状态下做，
        // 过程用 cloak 挡住。
        BOOL cloak = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
        ShowWindow(hwnd, SW_RESTORE);
        if (PlaceSettingsWindow(hwnd))
            ShowWindow(hwnd, SW_SHOWMAXIMIZED);
        UpdateWindow(hwnd);
        cloak = FALSE;
        DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    }
    else if (IsIconic(hwnd))
        ShowWindow(hwnd, SW_RESTORE);
    else
        ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
}

// 驻留时长（毫秒）：0 表示关闭即退出，std::nullopt 表示一直驻留。
std::optional<UINT> SettingsLingerTimeoutMs(const std::string &linger)
{
    if (linger == "forever")
        return std::nullopt;
    if (linger == "off")
        return 0u;
    unsigned minutes = 10;
    if (linger == "1m")
        minutes = 1;
    else if (linger == "5m")
        minutes = 5;
    else if (linger == "30m")
        minutes = 30;
    else if (linger == "60m")
        minutes = 60;
    return minutes * 60u * 1000u;
}

// 用户关闭窗口时走这里：只隐藏，驻留到 appearance.settings_window_linger 指定的时长才真正退出，
// 驻留期间重新打开不用再冷启动。隐藏期间停掉配置轮询，避免白拿 CPU。
void HideSettings(HWND hwnd)
{
    if (g_closing)
        return;
    const std::optional<UINT> linger_ms = SettingsLingerTimeoutMs(g_settings_window_linger);
    if (linger_ms == 0u || g_settings_traditional != g_settings_traditional_applied)
    {
        CloseSettings(hwnd);
        return;
    }
    if (g_lingering)
    {
        ReleaseMouseCapture(hwnd);
        ShowWindow(hwnd, SW_HIDE);
        return;
    }
    RememberSettingsWindowSize(hwnd);
    g_lingering = true;
    // 窗口隐藏时保留的那一帧会在下次打开时先显示出来，带着高亮的标题栏按钮就会闪一下。
    // 窗口自己的关闭按钮已经在点击时清过，这里覆盖 Alt+F4 等不经过它的路径。
    ResetTitlebarHoverAfterVisibilityChange();
    KillTimer(hwnd, kConfigReloadTimer);
    ReleaseMouseCapture(hwnd);
    ShowWindow(hwnd, SW_HIDE);
    if (linger_ms)
        SetTimer(hwnd, kLingerTimer, *linger_ms, nullptr);
}

void CloseSettings(HWND hwnd)
{
    if (g_closing)
        return;
    RememberSettingsWindowSize(hwnd);
    g_closing = true;
    g_lingering = false;
    KillTimer(hwnd, kLingerTimer);
    KillTimer(hwnd, kConfigReloadTimer);
    KillTimer(hwnd, kRestartRefreshTimer);
    ReleaseMouseCapture(hwnd);
    ShowWindow(hwnd, SW_HIDE);
    if (g_worker)
        g_worker->Stop();
    else
        DestroyWindow(hwnd);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM w_param, LPARAM l_param)
{
    // The Direct2D window paints and takes input itself; activation, lingering, the
    // worker and the timers are handled below.
    if (g_native)
    {
        LRESULT result = 0;
        if (g_native->HandleMessage(message, w_param, l_param, result))
            return result;
    }
    switch (message)
    {
    case kActivateExistingWindow:
        ActivateWindow(hwnd);
        return 0;
    case kOpenAboutSection:
        ActivateWindow(hwnd);
        ShowSection("about-settings");
        return 0;
    case kOpenVoiceSection:
        ActivateWindow(hwnd);
        ShowSection("voice");
        return 0;
    case kScanSkinCatalog:
        PostConfig(true);
        return 0;
    case WM_SETTINGCHANGE:
        if (l_param && lstrcmpiW(reinterpret_cast<LPCWSTR>(l_param), L"ImmersiveColorSet") == 0 && g_worker &&
            !g_closing && !g_theme_refresh_pending)
        {
            // 系统主题变化不会修改 config.toml，必须主动重算主题并在 UI 线程应用。
            // 快照里只有 theme_* 原始值，跟随系统时切换前后内容相同，必须强制推给页面才会重算预览。
            // 一次切换会连发几条广播，在途期间只排一次。
            g_theme_refresh_pending = true;
            g_worker->Submit([] {
                SerialTaskQueue::Completion completion;
                try
                {
                    completion = ConfigCompletion(false, true);
                }
                catch (...)
                { /* 不是用户操作，失败不弹框，下次广播或配置变化再同步。 */
                }
                return [completion = std::move(completion)] {
                    g_theme_refresh_pending = false;
                    if (completion)
                        completion();
                };
            });
        }
        break;
    case WM_NCCALCSIZE:
        if (w_param)
        {
            auto *params = reinterpret_cast<NCCALCSIZE_PARAMS *>(l_param);
            const LRESULT result = DefWindowProcW(hwnd, message, w_param, l_param);
            params->rgrc[0].top -= IsZoomed(hwnd) ? GetSystemMetrics(SM_CYCAPTION) : TopNonClientInset(hwnd);
            return result;
        }
        break;
    case WM_ERASEBKGND: {
        RECT client{};
        GetClientRect(hwnd, &client);
        const bool light = g_settings_light;
        // --rs-color-background-page-faded, the window color of the settings design.
        HBRUSH brush = CreateSolidBrush(light ? RGB(248, 248, 248) : RGB(32, 32, 32));
        FillRect(reinterpret_cast<HDC>(w_param), &client, brush);
        DeleteObject(brush);
        return 1;
    }
    case WM_GETMINMAXINFO: {
        auto *info = reinterpret_cast<MINMAXINFO *>(l_param);
        const UINT dpi = GetDpiForWindow(hwnd);
        info->ptMinTrackSize = {MulDiv(settings_window_size::kMinWidthDip, dpi, 96),
                                MulDiv(settings_window_size::kMinHeightDip, dpi, 96)};
        return 0;
    }
    case WM_SIZE: {
        const bool minimized = w_param == SIZE_MINIMIZED;
        if (minimized || g_window_minimized)
            ResetTitlebarHoverAfterVisibilityChange();
        g_window_minimized = minimized;
        break;
    }
    case WM_TIMER:
        if (w_param == kLingerTimer)
        {
            CloseSettings(hwnd);
            return 0;
        }
        if (w_param == kRestartRefreshTimer)
        {
            if (g_restart_refresh_remaining > 0)
                --g_restart_refresh_remaining;
            bool pending = false;
            for (const auto &entry : collocation::GetModelStatuses())
                pending = pending || entry.second.update_pending;
            // 待更新已经被新 Server 落位，或兜底次数用完，就停；仍刷新一次让页面恢复。
            if (!pending || g_restart_refresh_remaining <= 0)
                KillTimer(hwnd, kRestartRefreshTimer);
            if (g_worker && !g_closing)
                PostConfig(false);
            return 0;
        }
        if (w_param == kConfigReloadTimer && g_worker && !g_closing && !g_reload_pending)
        {
            g_reload_pending = true;
            g_worker->Submit([] {
                SerialTaskQueue::Completion completion;
                try
                {
                    if (ReloadImeConfigIfChanged())
                        completion = ConfigCompletion();
                }
                catch (...)
                { /* Retry on the next timer tick; do not poison the queue. */
                }
                return [completion = std::move(completion)] {
                    g_reload_pending = false;
                    if (completion)
                        completion();
                };
            });
        }
        return 0;
    case kWorkerCompleted:
        if (g_worker)
        {
            g_worker->Drain(!g_closing);
            // 第一份快照真正下发之后才探测：此时页面已经有模型列表，探测结果回来只需刷新
            // 快照。线程不碰 g_worker，避免进程退出时的生命周期竞争；窗口先关掉时消息自然丢弃。
            if (!g_model_update_check_started && !g_closing && !g_last_config_message.empty())
            {
                g_model_update_check_started = true;
                const HWND target = hwnd;
                std::thread([target] {
                    collocation::CheckForUpdates();
                    PostMessageW(target, kModelUpdateChecked, 0, 0);
                }).detach();
            }
            if (g_closing && g_worker->Stopped())
            {
                // The settings window leaves without destroying its window: see the
                // end of wWinMain for why the process must skip the TSF teardown.
                PostQuitMessage(0);
            }
        }
        return 0;
    case kModelUpdateChecked:
        // 探测线程只回一条消息，刷新快照仍在 worker 队列上做，UI 线程不被网络阻塞。
        PostConfig(false);
        return 0;
    case WM_CLOSE:
        HideSettings(hwnd);
        return 0;
    case kQuitSettings:
        CloseSettings(hwnd);
        return 0;
    case WM_DESTROY:
        g_closing = true;
        g_lingering = false;
        if (g_worker)
            g_worker->Stop();
        KillTimer(hwnd, kLingerTimer);
        KillTimer(hwnd, kConfigReloadTimer);
        KillTimer(hwnd, kRestartRefreshTimer);
        g_native.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, w_param, l_param);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int show_command)
{
    TraceStartup("wWinMain");
    // Per-user keyboard list entry, started by the installer as the original user; no window, no single-instance
    // check. Must come before the elevated half below: that one writes HKLM and must not touch HKCU.
    if (const int profile_result = input_method_install::RunRegisterProfileIfRequested(command_line);
        profile_result >= 0)
        return profile_result;
    // Per-user HKCU DataDir registration/cleanup, also started by the installer as the original user.
    if (const int data_dir_result = input_method_install::RunDataDirCommandIfRequested(command_line);
        data_dir_result >= 0)
        return data_dir_result;
    // The elevated half of the game-compat switch: write HKLM and exit, no window, no single-instance check.
    if (const int elevated_result = game_compat_name::RunElevatedApplyIfRequested(command_line); elevated_result >= 0)
        return elevated_result;
    // The elevated half of the profile icon choice, same shape as the one above.
    if (const int icon_result = profile_icon::RunElevatedApplyIfRequested(command_line); icon_result >= 0)
        return icon_result;
    const std::wstring arguments = command_line ? command_line : L"";
    UINT open_section_message = kActivateExistingWindow;
    if (arguments.find(L"--about") != std::wstring::npos)
    {
        g_initial_page = "about-settings";
        open_section_message = kOpenAboutSection;
    }
    else if (arguments.find(L"--voice") != std::wstring::npos)
    {
        g_initial_page = "voice";
        open_section_message = kOpenVoiceSection;
    }
    // Older shortcuts may still pass --d2d / --webview2, which used to pick the renderer
    // for one run. There is only the Direct2D window now; both are ignored.
    // The Direct2D window's first frame spends ~200ms bringing up the GPU driver. Start
    // that now, alongside the config load and the page build; the window takes the
    // device when it first paints.
    msimeui::DeviceResources::PrewarmComposition();
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(com_result))
        return 1;

    // METASEQUOIA_IME_SETTINGS_INSTANCE gives a development build its own instance slot,
    // so it can run next to an installed copy that is open at the same time.
    std::wstring mutex_name = kSingleInstanceMutex;
    if (wchar_t suffix[64]{}; GetEnvironmentVariableW(L"METASEQUOIA_IME_SETTINGS_INSTANCE", suffix, 64) > 0)
        mutex_name += std::wstring(L".") + suffix;
    CommonUtils::SingleInstanceGuard single_instance(mutex_name.c_str());
    if (!single_instance.is_valid())
        return 1;
    if (single_instance.already_running())
    {
        HWND existing = FindWindowW(kWindowClass, nullptr);
        if (existing)
        {
            PostMessageW(existing, open_section_message, 0, 0);
            SetForegroundWindow(existing);
        }
        return 0;
    }

    WNDCLASSEXW window_class{sizeof(window_class)};
    window_class.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    window_class.lpfnWndProc = WindowProc;
    window_class.hInstance = instance;
    window_class.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_IME_ICON));
    window_class.hIconSm = LoadIconW(instance, MAKEINTRESOURCEW(IDI_SETTINGS_ICON));
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    window_class.lpszClassName = kWindowClass;
    if (!RegisterClassExW(&window_class))
        return 1;

    // 先落在鼠标所在的屏幕上，拿到它的 DPI；尺寸等配置读完再定，见 PlaceSettingsWindow。
    const RECT work = CurrentMonitorInfo().rcWork;
    HWND hwnd = CreateWindowExW(0, kWindowClass, kWindowTitle, WS_OVERLAPPEDWINDOW, work.left, work.top,
                                work.right - work.left, work.bottom - work.top, nullptr, nullptr, instance, nullptr);
    if (!hwnd)
        return 1;
    g_settings_hwnd = hwnd;
    g_worker = std::make_unique<SerialTaskQueue>([hwnd] { PostMessageW(hwnd, kWorkerCompleted, 0, 0); },
                                                 [] { ShowSettingsFailure(L"设置操作失败，请重试"); },
                                                 [] {
                                                     if (g_worker_com_initialized)
                                                         CoUninitialize();
                                                 });
    auto initial_config = std::make_shared<std::promise<bool>>();
    std::future<bool> initial_light = initial_config->get_future();
    g_worker->Submit([initial_config] {
        g_worker_com_initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        TraceStartup("worker: InitImeConfig begin");
        // 同机其他账户若在 Server 尚未启动前先打开设置窗口，也先补齐出厂配置、皮肤与设置图标资源。
        dictionary_recovery::EnsureUserDataSeeded(CommonUtils::get_ime_data_path_w(),
                                                  dictionary_recovery::ExecutableDirectory());
        InitImeConfig();
        TraceStartup("worker: InitImeConfig end");
        // 上一次退出时没能落位的新版本在这里生效：此时还没有任何会话/映射。
        collocation::ApplyPendingUpdates();
        initial_config->set_value(ResolveConfiguredTheme(GetConfiguredThemeSettings()) == "light");
        return ConfigCompletion();
    });
    // 配置加载通常只要几毫秒，先等它拿到主题再画窗口，免得浅色主题先闪一下深色。
    // 等不到就按深色先亮出来，之后由 ConfigCompletion 切换。
    bool launch_animation = true;
    if (initial_light.wait_for(std::chrono::milliseconds(1000)) == std::future_status::ready)
    {
        try
        {
            g_settings_light = initial_light.get();
            // 拿到主题时 worker 上的 InitImeConfig 已经跑完，这里读配置全局量是安全的。
            launch_animation = GetConfiguredSettingsLaunchAnimation();
            // 繁体显示要在建页面之前装上：控件缓存排好的文字，之后再切换不会重排。
            g_settings_traditional = GetConfiguredSettingsTraditional();
            g_settings_traditional_applied = g_settings_traditional;
            native_settings::ApplySettingsTraditionalDisplay(g_settings_traditional_applied);
        }
        catch (...)
        {
        }
    }

    DWM_WINDOW_CORNER_PREFERENCE corner = DWMWCP_ROUND;
    DWM_SYSTEMBACKDROP_TYPE backdrop = DWMSBT_NONE;
    ApplySettingsChromeTheme(hwnd);
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
    DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    MARGINS margins{};
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    // CreateWindow sends the initial WM_NCCALCSIZE before the DWM/custom-frame
    // attributes above are installed. Force a second frame calculation now;
    // otherwise the native caption remains until the first minimize/restore.
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);

    const bool maximized = PlaceSettingsWindow(hwnd);

    SetTimer(hwnd, kConfigReloadTimer, 300, nullptr);
    // The Direct2D window draws its first frame at once, so there is no splash.
    native_settings::SettingsWindow::Callbacks callbacks;
    callbacks.postToHost = [hwnd](const std::string &message) { HandleClientMessage(hwnd, message); };
    g_native = std::make_unique<native_settings::SettingsWindow>(hwnd, std::move(callbacks), g_initial_page);
    g_native->SetLightTheme(g_settings_light);
    g_native->SetLaunchAnimation(launch_animation);
    TraceStartup("ui: native window built");
    g_initial_page.clear();
    // Cloaked until the first frame is drawn, so the compositor never shows the
    // surface before it is painted (white, whatever the theme).
    BOOL cloak = TRUE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    if (maximized && show_command != SW_SHOWMINIMIZED && show_command != SW_SHOWMINNOACTIVE)
        ShowWindow(hwnd, SW_SHOWMAXIMIZED);
    else
        ShowWindow(hwnd, show_command == SW_HIDE ? SW_SHOWNORMAL : show_command);
    UpdateWindow(hwnd);
    cloak = FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &cloak, sizeof(cloak));
    TraceStartup("ui: native window shown");

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    g_worker.reset(); // Drain accepted writes even if the window was destroyed externally.
    // The Direct2D window is a focused Win32 window, so this thread is an ordinary
    // input client of the IME. Destroying the window or uninitializing COM lets TSF
    // deactivate the text service here, which reports a terminal deactivation, and
    // the Server hides the floating toolbar as if the user had switched input
    // methods. The window the user returns to may not re-activate, so the toolbar
    // stayed hidden until they clicked elsewhere. Every write has been drained
    // above; end the process without that teardown (no DestroyWindow, no
    // CoUninitialize), so the Server only sees the pipes close (a route suspension,
    // which leaves the toolbar alone).
    TerminateProcess(GetCurrentProcess(), static_cast<UINT>(message.wParam));
    return static_cast<int>(message.wParam);
}
