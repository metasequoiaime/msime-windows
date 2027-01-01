#include "config/bool_config_items.h"
#include "window/caret_state_indicator_policy.h"
#include "engine/local_modes/date_time_format.h"
#include "window/candidate_view_model.h"
#include "ime_config.h"
#include "config/config_rules.h"
#include "config/ime_config_internal.h"
#include "config/host_settings_view.h"
#include "engine/contracts/vim_mode_apps.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include "utils/common_utils.h"
#include "global/globals.h"
#include "clipboard/clipboard_history.h"
#include "engine/common/helpcode_utils.h"
#include "engine/core/data_path.h"
#include "engine/core/wubi_profile.h"
#include "engine/contracts/input_state_shortcuts.h"
#include "statistics/stats_store.h"
#include "voice-input/voice_providers.h"
#include "ai/ai_candidate_position.h"
#include "ai/chat_request_params.h"
#include "cloud/bilibili_translation.h"

using namespace ime_config_detail;

namespace ime_config_detail
{
// A custom schema whose file was removed falls back to the default instead of loading an empty table.
bool IsHelpcodeSchemaAvailable(const std::string &schema)
{
    return HelpcodeUtils::is_helpcode_schema_available(metasequoia::data_directory(), schema);
}
} // namespace ime_config_detail

namespace ime_config_detail
{
std::atomic<ActiveInputMode> g_active_input_mode{ActiveInputMode::Configured};
} // namespace ime_config_detail

ime_config_detail::ImeSettings::ImeSettings()
{
    for (std::size_t i = 0; i < bool_values.size(); ++i)
        bool_values[i] = kBoolConfigItems[i].fallback;
    const auto defaults = FanyImeInputStateShortcuts::Defaults();
    for (std::size_t i = 0; i < input_state_shortcuts.size(); ++i)
        input_state_shortcuts[i] = defaults[i];
}

namespace
{
struct SettingsStore
{
    std::mutex pointer_mutex;
    std::shared_ptr<const ImeSettings> current = std::make_shared<ImeSettings>();
};

SettingsStore g_settings_store;

std::shared_ptr<ImeSettings> CopySettings()
{
    return std::make_shared<ImeSettings>(*CurrentImeSettings());
}

void PublishSettings(std::shared_ptr<const ImeSettings> next)
{
    std::lock_guard lock(g_settings_store.pointer_mutex);
    g_settings_store.current.swap(next);
}
} // namespace

namespace
{
struct ConfigFileIdentity
{
    DWORD volume = 0;
    DWORD index_high = 0;
    DWORD index_low = 0;
    DWORD size_high = 0;
    DWORD size_low = 0;
    FILETIME creation_time{};
    FILETIME write_time{};
    LARGE_INTEGER change_time{};
    bool has_change_time = false;

    bool operator==(const ConfigFileIdentity &other) const
    {
        return volume == other.volume && index_high == other.index_high && index_low == other.index_low &&
               size_high == other.size_high && size_low == other.size_low &&
               creation_time.dwHighDateTime == other.creation_time.dwHighDateTime &&
               creation_time.dwLowDateTime == other.creation_time.dwLowDateTime &&
               write_time.dwHighDateTime == other.write_time.dwHighDateTime &&
               write_time.dwLowDateTime == other.write_time.dwLowDateTime && has_change_time == other.has_change_time &&
               (!has_change_time || change_time.QuadPart == other.change_time.QuadPart);
    }
};

// 监视 config.toml 所在目录，但只关心 config.toml 本身。
// 配置目录就是数据目录，打字时用户词库、统计库的 -wal、剪贴板历史都在这里持续写入；
// 用 FindFirstChangeNotification 只能知道「目录里有东西变了」，每次都会触发一次整文件摘要，
// 打字期间等于又回到了每 300ms 整读一遍。ReadDirectoryChangesW 带文件名，可以按名过滤。
class ConfigChangeNotification
{
  public:
    ~ConfigChangeNotification()
    {
        Close();
    }

    void Watch(const std::filesystem::path &file)
    {
        if (directory_ != INVALID_HANDLE_VALUE && file_ == file)
            return;
        Close();
        file_ = file;
        file_name_ = file.filename().wstring();
        directory_ = CreateFileW(file.parent_path().c_str(), FILE_LIST_DIRECTORY,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        if (directory_ == INVALID_HANDLE_VALUE)
            return;
        overlapped_ = {};
        overlapped_.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!overlapped_.hEvent || !Arm())
            Close();
    }

    // 返回 true 表示 config.toml 可能变了；监视本身出错、或通知缓冲溢出丢了文件名时也返回 true，
    // 交给调用方用内容摘要确认，宁可多算一次也不漏。监视建不起来时返回 false，靠 30 秒兜底。
    bool Poll()
    {
        if (directory_ == INVALID_HANDLE_VALUE)
            return false;
        bool relevant = false;
        // 积压的批次一次取完，避免打字期间无关通知排队，把 config.toml 的那条拖到后面的轮询。
        for (int batch = 0; batch < 16; ++batch)
        {
            DWORD bytes = 0;
            if (!GetOverlappedResult(directory_, &overlapped_, &bytes, FALSE))
            {
                if (GetLastError() == ERROR_IO_INCOMPLETE)
                    return relevant;
                WatchAgain();
                return true;
            }
            // 0 字节表示系统缓冲溢出，具体改了哪些文件已经丢了。
            relevant = relevant || bytes == 0 || MentionsWatchedFile(bytes);
            if (!Arm())
            {
                WatchAgain();
                return true;
            }
        }
        return relevant;
    }

    void Stop()
    {
        Close();
    }

    HANDLE Event() const
    {
        return directory_ == INVALID_HANDLE_VALUE ? nullptr : overlapped_.hEvent;
    }

  private:
    bool Arm()
    {
        ResetEvent(overlapped_.hEvent);
        return ReadDirectoryChangesW(directory_, buffer_, sizeof(buffer_), FALSE,
                                     FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE |
                                         FILE_NOTIFY_CHANGE_SIZE,
                                     nullptr, &overlapped_, nullptr) != FALSE;
    }

    bool MentionsWatchedFile(DWORD bytes) const
    {
        const unsigned char *cursor = buffer_;
        const auto *end = cursor + (std::min)(static_cast<DWORD>(sizeof(buffer_)), bytes);
        while (cursor + sizeof(FILE_NOTIFY_INFORMATION) <= end)
        {
            const auto *info = reinterpret_cast<const FILE_NOTIFY_INFORMATION *>(cursor);
            const int length = static_cast<int>(info->FileNameLength / sizeof(wchar_t));
            if (CompareStringOrdinal(info->FileName, length, file_name_.c_str(), static_cast<int>(file_name_.size()),
                                     TRUE) == CSTR_EQUAL)
                return true;
            if (info->NextEntryOffset == 0)
                break;
            cursor += info->NextEntryOffset;
        }
        return false;
    }

    void Close()
    {
        if (directory_ != INVALID_HANDLE_VALUE)
        {
            // 缓冲区和 OVERLAPPED 是成员，必须等挂起的读取真正结束再释放句柄。
            if (overlapped_.hEvent && CancelIoEx(directory_, &overlapped_))
            {
                DWORD ignored = 0;
                GetOverlappedResult(directory_, &overlapped_, &ignored, TRUE);
            }
            CloseHandle(directory_);
        }
        if (overlapped_.hEvent)
            CloseHandle(overlapped_.hEvent);
        directory_ = INVALID_HANDLE_VALUE;
        overlapped_ = {};
    }

    void WatchAgain()
    {
        const auto file = file_;
        Close();
        Watch(file);
    }

    HANDLE directory_ = INVALID_HANDLE_VALUE;
    OVERLAPPED overlapped_{};
    std::filesystem::path file_;
    std::wstring file_name_;
    alignas(DWORD) unsigned char buffer_[8192]{};
};

std::optional<ConfigFileIdentity> ReadConfigFileIdentity(const std::filesystem::path &path)
{
    const HANDLE handle =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return std::nullopt;

    BY_HANDLE_FILE_INFORMATION info{};
    FILE_BASIC_INFO basic{};
    const bool valid = GetFileInformationByHandle(handle, &info);
    // ChangeTime 在 FAT/exFAT 等文件系统上取不到，那时只用基本信息，摘要兜底。
    const bool has_change_time = valid && GetFileInformationByHandleEx(handle, FileBasicInfo, &basic, sizeof(basic));
    CloseHandle(handle);
    if (!valid)
        return std::nullopt;

    return ConfigFileIdentity{info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow,
                              info.nFileSizeHigh,        info.nFileSizeLow,   info.ftCreationTime,
                              info.ftLastWriteTime,      basic.ChangeTime,    has_change_time};
}

uint64_t HashText(const std::string &text)
{
    // FNV-1a：只为判断「内容有没有变」，不做安全用途。
    uint64_t hash = 1469598103934665603ull;
    for (const unsigned char byte : text)
    {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

constexpr auto kConfigHashCheckInterval = std::chrono::seconds(30);
constexpr DWORD kConfigWatchSettleMs = 150;
constexpr DWORD kConfigUnwatchedPollMs = 300;

struct ConfigLoader
{
    std::filesystem::path path;
    std::mutex reload_mutex;
    std::mutex state_mutex;
    std::optional<ConfigFileIdentity> last_identity;
    std::optional<uint64_t> last_content_hash;
    ConfigChangeNotification change_notification;
    std::chrono::steady_clock::time_point next_hash_check;
    // ai_providers.json 的修改时间。服务商注册表不在 config.toml 里，只看 config.toml 的修改时间会漏掉它的变化。
    std::optional<std::filesystem::file_time_type> provider_store_last_write_time;
    bool provider_store_seen = false;
    bool clipboard_history_loaded = false;
    std::atomic<std::thread::id> editing_thread;
    bool notify_pending = false;
#ifdef MSIME_CONFIG_TEST_HOOKS
    std::atomic<uint64_t> hash_reads{0};
    std::atomic<uint64_t> load_reads{0};
#endif
};

ConfigLoader g_loader;

struct EditingMark
{
    EditingMark()
    {
        g_loader.editing_thread = std::this_thread::get_id();
    }
    ~EditingMark()
    {
        g_loader.editing_thread = std::thread::id{};
    }
};

struct VoiceTokenSeeds
{
    bool asr = false;
    bool polish = false;
};
} // namespace

namespace ime_config_detail
{
std::shared_ptr<const ImeSettings> CurrentImeSettings()
{
    std::lock_guard lock(g_settings_store.pointer_mutex);
    return g_settings_store.current;
}

bool EditImeSettings(const std::function<bool(ImeSettings &)> &edit)
{
    bool result = false;
    bool notify = false;
    {
        std::lock_guard writer_lock(g_loader.reload_mutex);
        const auto draft = CopySettings();
        const EditingMark editing;
        result = edit(*draft);
        notify = std::exchange(g_loader.notify_pending, false);
        PublishSettings(draft);
    }
    if (notify)
        NotifyImeServerConfigChanged();
    return result;
}

void AnnounceConfigWrite()
{
    if (g_loader.editing_thread.load() == std::this_thread::get_id())
        g_loader.notify_pending = true;
    else
        NotifyImeServerConfigChanged();
}

SchemeType ActiveInputScheme(const ImeSettings &settings)
{
    const ActiveInputMode active = g_active_input_mode.load(std::memory_order_relaxed);
    const bool japanese = active == ActiveInputMode::Japanese ||
                          (active == ActiveInputMode::Configured && settings.input_mode == "japanese");
    return japanese ? SchemeType::JapaneseRomaji : settings.input_scheme;
}
} // namespace ime_config_detail

namespace ime_config_detail
{
bool IsValidCandidateSkinId(const std::string &skin)
{
    if (skin.empty() || skin.size() > 64 || !std::isalnum(static_cast<unsigned char>(skin.front())))
    {
        return false;
    }
    return std::all_of(skin.begin(), skin.end(), [](unsigned char ch) {
        return std::islower(ch) || std::isdigit(ch) || ch == '.' || ch == '_' || ch == '-';
    });
}

// AI 联想徽标样式白名单：存 "robot"/"whale" 而不是字面 emoji。
// 直接查展示层的映射表，避免两份样式列表各自维护。
bool IsValidCandidateAiBadgeStyle(const std::string &style)
{
    return AiSuggestionBadgeGlyph(style) != nullptr;
}

bool IsValidTranslationTargetLanguage(const std::string &language)
{
    static constexpr std::string_view kLanguages[] = {"en", "fr", "ja", "es", "ru", "de", "ko", "th", "vi", "it"};
    return std::find(std::begin(kLanguages), std::end(kLanguages), language) != std::end(kLanguages);
}
} // namespace ime_config_detail

namespace
{
const std::vector<std::string_view> &AiAssistantProviders()
{
    return AiAssistant::ProviderStore::BuiltinProviderIds();
}

// 服务商已下线的旧默认模型。用户配置里残留这些值时按空槽位处理，跟随当前默认值。
bool IsRetiredDefaultModel(std::string_view provider, std::string_view model)
{
    return (provider == "groq" && model == "llama-3.3-70b-versatile") ||
           (provider == "moonshot" && model == "kimi-k2-0905-preview");
}
} // namespace

namespace ime_config_detail
{
std::string AiAssistantTokenSlotKey(std::string_view provider)
{
    const std::string id = VoiceInput::NormalizeProviderId(provider);
    for (const auto known : AiAssistantProviders())
    {
        if (id == known)
            return "token_" + id;
    }
    return {};
}

namespace
{
bool IsKnownAiProvider(const std::string &id, const std::vector<AiAssistant::AiProvider> &providers)
{
    return !AiAssistantTokenSlotKey(id).empty() ||
           std::any_of(providers.begin(), providers.end(),
                       [&id](const AiAssistant::AiProvider &entry) { return entry.id == id; });
}
} // namespace

std::string ResolveAiProviderId(std::string_view written, const std::vector<AiAssistant::AiProvider> &providers)
{
    const std::string id = VoiceInput::NormalizeProviderId(written);
    return IsKnownAiProvider(id, providers) ? id : std::string("deepseek");
}

std::string ResolveAiGenerateProviderId(std::string_view written, const std::string &provider,
                                        const std::vector<AiAssistant::AiProvider> &providers)
{
    const std::string id = VoiceInput::NormalizeProviderId(written);
    if (IsKnownAiProvider(id, providers) && id != "jev")
        return id;
    return provider == "jev" ? std::string("deepseek") : provider;
}
} // namespace ime_config_detail

namespace
{
template <typename Node> bool TomlFlexibleBool(const Node &node, bool fallback)
{
    if (const auto value = node.template value<bool>())
        return *value;
    if (const auto text = node.template value<std::string>())
    {
        std::string value = *text;
        for (char &ch : value)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (value == "true" || value == "1" || value == "yes" || value == "on")
            return true;
        if (value == "false" || value == "0" || value == "no" || value == "off")
            return false;
    }
    return fallback;
}

// 记下「这份内容」与「读它之前看到的文件身份」。身份必须在读内容之前取：
// 外部编辑器（记事本等）不持有 ConfigFileLock，若它恰好在读和记之间写入，
// 先取身份能保证下一次轮询看到身份变化并重载；反过来先读内容再取身份，
// 记下的身份和摘要都会是新文件的，而内存里是旧配置，这次修改就永远漏掉了。
void RememberConfigSnapshot(const std::optional<ConfigFileIdentity> &identity_before_read, const std::string &text)
{
    std::lock_guard lock(g_loader.state_mutex);
    g_loader.change_notification.Watch(g_loader.path);
    g_loader.last_identity = identity_before_read;
    if (identity_before_read)
        g_loader.last_content_hash = HashText(text);
    else
        g_loader.last_content_hash.reset();
    g_loader.next_hash_check = std::chrono::steady_clock::now() + kConfigHashCheckInterval;
}
} // namespace

namespace ime_config_detail
{
uint64_t HashFileContents(const std::filesystem::path &path)
{
    // ReadFileText 在文件缺失时返回空串。
    return HashText(ReadFileText(path));
}

void RememberConfigWrite(const std::string &replaced_text, const std::string &written_text)
{
    {
        std::lock_guard lock(g_loader.state_mutex);
        if (g_loader.last_content_hash != HashText(replaced_text))
            return;
    }
    // 写入方刚把 written_text 原子替换进去，直接用它算摘要，不必再整读一遍文件。
    // 替换后到这里之间若有外部写入，身份会对上新文件而摘要对不上，由 30 秒的摘要复核捡回。
    RememberConfigSnapshot(ReadConfigFileIdentity(g_loader.path), written_text);
}

void RememberProviderStoreWriteTime()
{
    std::error_code error;
    const auto write_time = std::filesystem::last_write_time(AiAssistant::ProviderStore::StorePath(), error);
    std::lock_guard lock(g_loader.state_mutex);
    g_loader.provider_store_last_write_time = error ? std::nullopt : std::optional(write_time);
    g_loader.provider_store_seen = true;
}

#ifdef MSIME_CONFIG_TEST_HOOKS
void SimulateMissedConfigNotificationForTesting()
{
    std::lock_guard lock(g_loader.state_mutex);
    g_loader.change_notification.Stop();
    g_loader.last_identity = ReadConfigFileIdentity(g_loader.path);
    g_loader.next_hash_check = {};
}

uint64_t ConfigHashReadsForTesting()
{
    return g_loader.hash_reads.load();
}

uint64_t ConfigLoadReadsForTesting()
{
    return g_loader.load_reads.load();
}
#endif
} // namespace ime_config_detail

namespace
{
bool LoadImeConfig(VoiceTokenSeeds *seeds = nullptr)
{
    ConfigFileLock lock;
    if (!lock)
        return false;
    std::optional<ConfigFileIdentity> identity_before_read;
    std::string text;
    try
    {
        // Read via the wide path and parse the text. toml::parse_file(g_loader.path.string()) would run the
        // path through the ANSI code page; on a non-ASCII (e.g. Chinese) config path that corrupts it, and on
        // a code page that cannot represent the characters path::string() throws, crashing the process.
        // 先取文件身份再读内容，理由见 RememberConfigSnapshot。
        identity_before_read = ReadConfigFileIdentity(g_loader.path);
        std::ifstream input(g_loader.path, std::ios::binary);
        if (!input)
            return false;
        text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
#ifdef MSIME_CONFIG_TEST_HOOKS
        g_loader.load_reads.fetch_add(1);
#endif
        auto tbl = toml::parse(text);
        const auto draft = CopySettings();
        ImeSettings &settings = *draft;
        bool reset_active_mode = false;
        RevealStoredCredentials(tbl);
        AcceptHostSpellings(tbl);
        LoadBoolConfigItems(tbl, settings);
        LoadChoiceConfigItems(tbl, settings);

        const int page_size = tbl["appearance"]["page_size"].value_or(6);
        settings.candidate_page_size = page_size >= 3 && page_size <= 9 ? page_size : 6;
        settings.candidate_font = tbl["appearance"]["font"].value_or(std::string("Noto Sans SC"));
        if (settings.candidate_font.empty())
            settings.candidate_font = "Noto Sans SC";
        settings.candidate_japanese_font = tbl["appearance"]["japanese_font"].value_or(std::string("Noto Sans JP"));
        if (settings.candidate_japanese_font.empty())
            settings.candidate_japanese_font = "Noto Sans JP";
        settings.candidate_english_font = tbl["appearance"]["english_font"].value_or(std::string("Segoe UI"));
        if (settings.candidate_english_font.empty())
            settings.candidate_english_font = "Segoe UI";
        settings.candidate_default_font = tbl["appearance"]["default_font"].value_or(std::string("Microsoft YaHei"));
        if (settings.candidate_default_font.empty())
            settings.candidate_default_font = "Microsoft YaHei";
        // Absence means an old profile; an explicit empty array means system fallback only.
        settings.candidate_fallback_fonts = {settings.candidate_font, settings.candidate_default_font};
        if (const auto *fonts = tbl["appearance"]["fallback_fonts"].as_array())
        {
            settings.candidate_fallback_fonts.clear();
            for (const auto &node : *fonts)
            {
                if (auto font = node.value<std::string>();
                    font && !font->empty() && font->size() <= 256 &&
                    !std::any_of(font->begin(), font->end(), [](unsigned char ch) { return ch < 32 || ch == 127; }) &&
                    std::find(settings.candidate_fallback_fonts.begin(), settings.candidate_fallback_fonts.end(),
                              *font) == settings.candidate_fallback_fonts.end())
                {
                    settings.candidate_fallback_fonts.push_back(*font);
                    if (settings.candidate_fallback_fonts.size() == 32)
                        break;
                }
            }
        }
        {
            const int font_size = tbl["appearance"]["font_size"].value_or(16);
            settings.candidate_font_size =
                font_size >= kCandidateFontSizeMin && font_size <= kCandidateFontSizeMax ? font_size : 16;
        }
        {
            const int font_size =
                tbl["appearance"]["candidate_window_preedit_font_size"].value_or(settings.candidate_font_size);
            settings.candidate_window_preedit_font_size =
                font_size >= kCandidateFontSizeMin && font_size <= kCandidateFontSizeMax ? font_size
                                                                                         : settings.candidate_font_size;
        }
        {
            const std::string font = tbl["appearance"]["translation_font"].value_or(std::string());
            settings.candidate_translation_font = font.size() <= 64 ? font : std::string();
            const int font_size = tbl["appearance"]["translation_font_size"].value_or(0);
            settings.candidate_translation_font_size =
                font_size >= kCandidateTranslationFontSizeMin && font_size <= kCandidateFontSizeMax ? font_size : 0;
        }
        {
            const std::string color = tbl["appearance"]["cand_text_color"].value_or(std::string("auto"));
            settings.candidate_text_color = color.empty() ? "auto" : color;
            const std::string first_color =
                tbl["appearance"]["first_candidate_text_color"].value_or(std::string("auto"));
            settings.first_candidate_text_color = first_color.empty() ? "auto" : first_color;
        }
        settings.session_backend = tbl["input"]["session_backend"].value_or(std::string("legacy"));
        settings.input_scheme = ParseScheme(tbl["input"]["schema"].value_or(std::string("shuangpin")));
        {
            const std::string mode = tbl["input"]["mode"].value_or(std::string("chinese"));
            const std::string configured_mode = mode == "japanese" ? "japanese" : "chinese";
            const std::string target_name =
                tbl["keybindings"]["language_switch_target"].value_or(std::string("follow"));
            const FanyImeMultilingualInput::Target target = FanyImeMultilingualInput::TargetFromConfigName(target_name);
            const bool japanese_shortcut = tbl["keybindings"]["toggle_japanese_ctrl_shift_r"].value_or(false);
            // An unrelated settings reload must not undo a runtime language switch.
            // Explicit language/target preference changes start from the saved mode,
            // and with no runtime switch left there is no way back from another one.
            if ((target == FanyImeMultilingualInput::Target::Follow && !japanese_shortcut) ||
                target != settings.language_switch_target || configured_mode != settings.input_mode)
                reset_active_mode = true;
            settings.input_mode = configured_mode;
            settings.language_switch_target = target;
        }
        {
            const std::string schema = tbl["input"]["japanese_schema"].value_or(std::string("romaji"));
            settings.japanese_kana_layout = schema == "jis_kana";
            settings.japanese_inline_style =
                japanese::ParsePreeditStyle(tbl["input"]["japanese_inline_style"].value_or(std::string("kana")));
            settings.japanese_candidate_style =
                japanese::ParsePreeditStyle(tbl["input"]["japanese_candidate_style"].value_or(std::string("kana")));
        }
        const std::string character_set = tbl["input"]["character_set"].value_or(std::string("simplified"));
        settings.character_set = character_set == "traditional" ? "traditional" : "simplified";
        {
            const std::string mode = tbl["input"]["default_ime_mode"].value_or(std::string("chinese"));
            settings.default_ime_mode = mode == "english" ? "english" : "chinese";
        }
        {
            // 自定义方案每次加载配置都重读文件；文件删了或写错就回落小鹤，而不是带着半张表输入。
            const std::string schema = tbl["input"]["shuangpin_schema"].value_or(std::string("xiaohe"));
            settings.shuangpin_schema = LoadShuangpinSchema(schema) ? schema : "xiaohe";
        }
        {
            // 不认识的码表版本（手改写错、或更新的版本加的）按 86 五笔读，不带着一张不存在的表输入。
            const std::string schema = tbl["input"]["wubi_schema"].value_or(std::string("wubi86"));
            settings.wubi_schema = metasequoia::wubi_profile_from_name(schema) ? schema : "wubi86";
        }
        settings.second_third_semicolon_quote = tbl["input"]["second_third_semicolon_quote"].value_or(false);
        settings.shuangpin_preedit_mode = tbl["input"]["shuangpin_preedit_mode"].value_or(std::string("quanpin"));
        settings.shuangpin_helpcode_enabled = tbl["helpcode"]["shuangpin_helpcode"].value_or(true);
        settings.shuangpin_helpcode_direct = tbl["helpcode"]["shuangpin_helpcode_direct"].value_or(true);
        settings.shuangpin_helpcode_trigger_backtick =
            tbl["helpcode"]["shuangpin_helpcode_trigger_backtick"].value_or(false);
        settings.shuangpin_helpcode_trigger_semicolon =
            tbl["helpcode"]["shuangpin_helpcode_trigger_semicolon"].value_or(true);
        settings.shuangpin_helpcode_trigger_uppercase =
            tbl["helpcode"]["shuangpin_helpcode_trigger_uppercase"].value_or(false);
        // 三个都关是合法状态（句中辅助码把最后一个键拿走了），不补默认：补出来的键可能正被句中辅助码占着。
        settings.shuangpin_mid_sentence_helpcode_enabled =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode"].value_or(false);
        settings.shuangpin_mid_sentence_helpcode_backtick =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode_backtick"].value_or(true);
        settings.shuangpin_mid_sentence_helpcode_semicolon =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode_semicolon"].value_or(false);
        settings.shuangpin_mid_sentence_helpcode_uppercase =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode_uppercase"].value_or(false);
        settings.shuangpin_direct_helpcode_enabled = tbl["helpcode"]["shuangpin_direct_helpcode"].value_or(false);
        settings.shuangpin_direct_helpcode_slash = tbl["helpcode"]["shuangpin_direct_helpcode_slash"].value_or(true);
        settings.shuangpin_direct_helpcode_uppercase =
            tbl["helpcode"]["shuangpin_direct_helpcode_uppercase"].value_or(false);
        settings.shuangpin_direct_helpcode_end_trigger =
            tbl["helpcode"]["shuangpin_direct_helpcode_end_trigger"].value_or(false);
        // 至少留一个（设置页取消不掉最后一个）；手改成两个都关时按默认的 / 生效，不改写配置文件。
        settings.shuangpin_direct_helpcode_slash =
            config_rules::DirectHelpcodeKeysAsLoaded(
                {settings.shuangpin_direct_helpcode_slash, settings.shuangpin_direct_helpcode_uppercase})
                .slash;
        // 两者互斥（设置页开一个会关另一个）。互斥之前存下的配置可能两个都开着，那时实际生效的本来就是
        // 直接辅助码；这里只在内存里把句中辅助码视为关闭，让设置页显示与行为一致，不改写用户的配置文件。
        settings.shuangpin_mid_sentence_helpcode_enabled = config_rules::MidSentenceHelpcodeAsLoaded(
            settings.shuangpin_mid_sentence_helpcode_enabled, settings.shuangpin_direct_helpcode_enabled);
        settings.quanpin_helpcode_enabled = tbl["helpcode"]["quanpin_helpcode"].value_or(true);
        const std::string shuangpin_helpcode_schema =
            tbl["helpcode"]["shuangpin_helpcode_schema"].value_or(std::string("ziranma"));
        settings.shuangpin_helpcode_schema =
            IsHelpcodeSchemaAvailable(shuangpin_helpcode_schema) ? shuangpin_helpcode_schema : "ziranma";
        const std::string quanpin_helpcode_schema =
            tbl["helpcode"]["quanpin_helpcode_schema"].value_or(std::string("ziranma"));
        settings.quanpin_helpcode_schema =
            IsHelpcodeSchemaAvailable(quanpin_helpcode_schema) ? quanpin_helpcode_schema : "ziranma";
        settings.fuzzy_pinyin_enabled = tbl["input"]["fuzzy_pinyin"].value_or(false);
        settings.fuzzy_seeded = tbl["input"]["fuzzy_seeded"].value_or(false);
        settings.fuzzy_pinyin_rules = 0;
        for (const auto &entry : kFuzzyPinyinRuleKeys)
        {
            if (tbl["input"][entry.key].value_or(false))
                settings.fuzzy_pinyin_rules |= static_cast<std::uint32_t>(entry.rule);
        }
        settings.caret_state_indicator_position = tbl["general"]["caret_state_indicator_position"].value_or(
            std::string(FanyImeUi::kDefaultCaretStatePosition));
        if (!FanyImeUi::IsValidCaretStatePosition(settings.caret_state_indicator_position))
            settings.caret_state_indicator_position = FanyImeUi::kDefaultCaretStatePosition;
        // Read the old candidate-only key as a migration fallback. New writes
        // use the unified key.
        settings.diagnostic_log_enabled = tbl["general"]["diagnostic_log"].value_or(
            tbl["general"]["candidate_window_diagnostic_log"].value_or(false));
        {
            // 读侧对缺键与非法值一律回落 forever：一个手写坏值不能让自动清理误删数据。
            const std::string retention = tbl["statistics"]["retention"].value_or(std::string("forever"));
            MsimeStats::Retention parsed = MsimeStats::Retention::Forever;
            settings.statistics_retention = MsimeStats::ParseRetention(retention, parsed) ? retention : "forever";
        }
        settings.floating_toolbar_items.fullwidth = tbl["general"]["floating_toolbar_fullwidth"].value_or(true);
        settings.floating_toolbar_items.punctuation = tbl["general"]["floating_toolbar_punctuation"].value_or(true);
        settings.floating_toolbar_items.character_set = tbl["general"]["floating_toolbar_character_set"].value_or(true);
        settings.floating_toolbar_items.emoji = tbl["general"]["floating_toolbar_emoji"].value_or(true);
        settings.floating_toolbar_items.screen_keyboard =
            tbl["general"]["floating_toolbar_screen_keyboard"].value_or(false);
        settings.floating_toolbar_items.handwriting = tbl["general"]["floating_toolbar_handwriting"].value_or(false);
        settings.floating_toolbar_items.settings = tbl["general"]["floating_toolbar_settings"].value_or(true);
        {
            const double scale = tbl["general"]["floating_toolbar_scale"].value_or(1.0);
            settings.floating_toolbar_scale =
                scale >= kFloatingToolbarScaleMin && scale <= kFloatingToolbarScaleMax ? scale : 1.0;
            const int font_size =
                tbl["general"]["floating_toolbar_font_size"].value_or(kFloatingToolbarFontSizeDefault);
            settings.floating_toolbar_font_size =
                font_size >= kFloatingToolbarFontSizeMin && font_size <= kFloatingToolbarFontSizeMax
                    ? font_size
                    : kFloatingToolbarFontSizeDefault;
            const int auto_hide_delay =
                tbl["general"]["floating_toolbar_auto_hide_delay"].value_or(kFloatingToolbarAutoHideDelayDefault);
            settings.floating_toolbar_auto_hide_delay = auto_hide_delay >= kFloatingToolbarAutoHideDelayMin &&
                                                                auto_hide_delay <= kFloatingToolbarAutoHideDelayMax
                                                            ? auto_hide_delay
                                                            : kFloatingToolbarAutoHideDelayDefault;
            // [x, y] in screen pixels; anything else (the shipped [] included) means
            // "no recorded position" and the toolbar starts in the default corner.
            settings.floating_toolbar_position_valid = false;
            if (const toml::array *position = tbl["general"]["floating_toolbar_position"].as_array();
                position && position->size() == 2)
            {
                const std::optional<int> x = (*position)[0].value<int>();
                const std::optional<int> y = (*position)[1].value<int>();
                if (x && y && (*position)[0].is_integer() && (*position)[1].is_integer())
                {
                    settings.floating_toolbar_position_valid = true;
                    settings.floating_toolbar_position_x = *x;
                    settings.floating_toolbar_position_y = *y;
                }
            }
        }
        // [宽, 高, DPI, 是否最大化]；格式不对的（包括出厂的 []）一律当作没有记录。
        settings.settings_window_size.reset();
        if (const toml::array *size = tbl["appearance"]["settings_window_size"].as_array(); size && size->size() == 4)
        {
            std::array<int, 4> values{};
            bool valid = true;
            for (std::size_t i = 0; i < values.size(); ++i)
            {
                const std::optional<int> value = (*size)[i].value<int>();
                valid = valid && (*size)[i].is_integer() && value;
                values[i] = value.value_or(0);
            }
            const auto [width, height, dpi, maximized] = values;
            constexpr int kMaxExtent = 32767;
            if (valid && width > 0 && width <= kMaxExtent && height > 0 && height <= kMaxExtent && dpi >= 96 &&
                dpi <= 960 && (maximized == 0 || maximized == 1))
                settings.settings_window_size = SettingsWindowSize{width, height, dpi, maximized == 1};
        }
        settings.candidate_translations_enabled = tbl["general"]["candidate_translations"].value_or(false);
        // 拆开之前一个开关管中英两边：没有新键的配置跟着旧开关走。
        settings.english_candidate_translations_enabled =
            tbl["general"]["english_candidate_translations"].value_or(settings.candidate_translations_enabled);
        // 英文候选的译文显示另有一套；没有新键的配置跟着中文候选那边的走。
        settings.english_candidate_translation_show_pos =
            tbl["general"]["english_candidate_translation_show_pos"].value_or(
                settings.bool_values[static_cast<std::size_t>(BoolConfig::CandidateTranslationShowPos)]);
        settings.english_candidate_translation_single_sense =
            tbl["general"]["english_candidate_translation_single_sense"].value_or(
                settings.bool_values[static_cast<std::size_t>(BoolConfig::CandidateTranslationSingleSense)]);
        // 原来的 input.english_candidate_detail（高亮候选下方的音标与释义）拆成了这个开关和英文候选翻译。
        settings.english_candidate_phonetics = tbl["general"]["english_candidate_phonetics"].value_or(
            tbl["input"]["english_candidate_detail"].value_or(false));
        {
            const int min_chars =
                tbl["general"]["cn_en_mixed_input_min_chars"].value_or(kEnglishMixedInputMinCharsDefault);
            settings.english_mixed_input_min_chars =
                min_chars >= kEnglishMixedInputMinCharsMin && min_chars <= kEnglishMixedInputMinCharsMax
                    ? min_chars
                    : kEnglishMixedInputMinCharsDefault;
        }
        {
            const int count =
                tbl["general"]["cn_en_mixed_input_first_page_count"].value_or(kEnglishMixedInputFirstPageCountDefault);
            settings.english_mixed_input_first_page_count =
                count >= kEnglishMixedInputFirstPageCountMin && count <= kEnglishMixedInputFirstPageCountMax
                    ? count
                    : kEnglishMixedInputFirstPageCountDefault;
        }
        {
            const auto chars = tbl["association"]["prefix_completion_min_chars"].value_or(
                static_cast<std::int64_t>(metasequoia::kPrefixCompletionDefaultMinimumChars));
            settings.assoc_prefix_completion_min_chars =
                chars >= static_cast<std::int64_t>(metasequoia::kPrefixCompletionMinimumCharsLowest) &&
                        chars <= static_cast<std::int64_t>(metasequoia::kPrefixCompletionMinimumCharsHighest)
                    ? static_cast<std::size_t>(chars)
                    : metasequoia::kPrefixCompletionDefaultMinimumChars;
        }
        settings.assoc_sentence_collocation_model =
            tbl["association"]["sentence_collocation_model"].value_or(std::string());
        settings.assoc_sentence_collocation_weight = tbl["association"]["sentence_collocation_weight"].value_or(1.0);
        settings.assoc_sentence_collocation_max_length =
            tbl["association"]["sentence_collocation_max_length"].value_or(6);
        settings.assoc_sentence_collocation_min_length =
            tbl["association"]["sentence_collocation_min_length"].value_or(2);
        settings.assoc_sentence_collocation_penalty =
            tbl["association"]["sentence_collocation_penalty"].value_or(-14.0);
        settings.assoc_sentence_collocation_non_penalty =
            tbl["association"]["sentence_collocation_non_penalty"].value_or(-6.0);
        settings.assoc_sentence_collocation_weak_penalty =
            tbl["association"]["sentence_collocation_weak_penalty"].value_or(-100.0);
        settings.assoc_sentence_collocation_rear_penalty =
            tbl["association"]["sentence_collocation_rear_penalty"].value_or(-18.0);
        // 改名前的 unicode_mode 作迁移兜底；升级合并已把它搬到新键，新写入只用新键。
        settings.radical_mode_enabled =
            tbl["utility"]["radical_mode"].value_or(tbl["utility"]["unicode_mode"].value_or(true));
        const auto date_time_format = [&tbl](const char *key) {
            std::string pattern = tbl["utility"][key].value_or(std::string());
            const bool usable = metasequoia::local_modes::check_date_time_format(pattern) ==
                                metasequoia::local_modes::DateTimeFormatError::None;
            return usable ? pattern : std::string();
        };
        {
            std::string date_format = date_time_format("date_time_date_format");
            std::string time_format = date_time_format("date_time_time_format");
            settings.date_time_date_format = std::move(date_format);
            settings.date_time_time_format = std::move(time_format);
        }
        const bool previous_clipboard_history = settings.clipboard_history_enabled;
        settings.clipboard_history_enabled = TomlFlexibleBool(tbl["utility"]["clipboard_history"], false);
        settings.language_bar_enabled = tbl["language_bar"]["enabled"].value_or(true);
        settings.language_bar_show_ime_mode = tbl["language_bar"]["show_ime_mode"].value_or(true);
        settings.language_bar_show_double_single_byte = tbl["language_bar"]["show_double_single_byte"].value_or(true);
        settings.language_bar_show_punctuation = tbl["language_bar"]["show_punctuation"].value_or(true);
        settings.dr_dict_enabled = tbl["dr_dict"]["enabled"].value_or(false);
        settings.dr_dict_lookup_candidate_hotkey = tbl["dr_dict"]["lookup_candidate_ctrl_shift_enter"].value_or(false);
        const auto legacy_paging_mode = tbl["general"]["paging_mode"].value<std::string>();
        const config_rules::PagingKeys old_paging = config_rules::PagingKeysFromOldMode(legacy_paging_mode);
        settings.paging_minus_equal_enabled = tbl["general"]["paging_minus_equal"].value_or(old_paging.minus_equal);
        settings.paging_comma_period_enabled = tbl["general"]["paging_comma_period"].value_or(old_paging.comma_period);
        settings.paging_brackets_enabled = tbl["general"]["paging_brackets"].value_or(false);
        settings.paging_tab_enabled = tbl["general"]["paging_tab"].value_or(old_paging.tab);
        settings.word_to_character_enabled = tbl["input"]["word_to_character"].value_or(false);
        settings.word_to_character_keys = tbl["input"]["word_to_character_keys"].value_or(std::string("brackets"));
        if (settings.word_to_character_keys != "minus_equal")
            settings.word_to_character_keys = "brackets";
        settings.word_to_character_enabled = config_rules::WordToCharacterBesidePaging(
            settings.word_to_character_enabled, settings.word_to_character_keys, settings.paging_brackets_enabled,
            "brackets");
        settings.word_to_character_enabled = config_rules::WordToCharacterBesidePaging(
            settings.word_to_character_enabled, settings.word_to_character_keys, settings.paging_minus_equal_enabled,
            "minus_equal");
        settings.enumeration_comma_backslash_enabled = tbl["input"]["enumeration_comma_backslash"].value_or(true);
        settings.enumeration_comma_slash_enabled = tbl["input"]["enumeration_comma_slash"].value_or(true);
        // 至少留一个出顿号的键：手改成两个都关时按默认处理。
        const config_rules::EnumerationCommaKeys comma = config_rules::EnumerationCommaKeysAsLoaded(
            {settings.enumeration_comma_backslash_enabled, settings.enumeration_comma_slash_enabled});
        settings.enumeration_comma_backslash_enabled = comma.backslash;
        settings.enumeration_comma_slash_enabled = comma.slash;
        {
            const std::string punctuation_lock = tbl["input"]["punctuation_lock"].value_or(std::string("follow"));
            settings.punctuation_lock =
                punctuation_lock == "chinese" || punctuation_lock == "english" ? punctuation_lock : "follow";
        }
        {
            // Prefer explicit bool keys; fall back to legacy switch_language array.
            std::optional<std::vector<std::string>> old_list;
            if (const auto *legacy = tbl["keybindings"]["switch_language"].as_array())
            {
                old_list.emplace();
                for (const auto &item : *legacy)
                {
                    if (const auto value = item.value<std::string>())
                        old_list->push_back(*value);
                }
            }
            const config_rules::LanguageSwitchKeys old_keys = config_rules::SwitchLanguageKeysFromOldList(old_list);
            settings.switch_language_shift_enabled =
                tbl["keybindings"]["switch_language_shift"].value_or(old_keys.shift);
            settings.switch_language_ctrl_enabled = tbl["keybindings"]["switch_language_ctrl"].value_or(false);
            settings.switch_language_ctrl_alt_space_enabled =
                tbl["keybindings"]["switch_language_ctrl_alt_space"].value_or(old_keys.ctrl_alt_space);
            settings.japanese_shortcut_enabled = tbl["keybindings"]["toggle_japanese_ctrl_shift_r"].value_or(false);
            settings.character_set_shortcut_enabled =
                tbl["keybindings"]["toggle_character_set_ctrl_shift_f"].value_or(true);
            settings.commit_pinyin_shift_enter_enabled = tbl["keybindings"]["commit_pinyin_shift_enter"].value_or(true);
            for (std::size_t i = 0; i < settings.input_state_shortcuts.size(); ++i)
            {
                const auto &definition = FanyImeInputStateShortcuts::Definitions[i];
                const auto value = tbl["keybindings"][definition.key];
                settings.input_state_shortcuts[i] = value ? value.value_or(std::string(FanyImeKeyChord::InvalidValue))
                                                          : std::string(definition.defaultBinding);
            }
        }
        {
            const auto valid_mode = [](const std::string &mode) {
                return mode == "disabled" || mode == "pin" || mode == "halve" || mode == "linear" || mode == "promote";
            };
            const std::string mode = tbl["frequency_adjustment"]["mode"].value_or(std::string("promote"));
            settings.frequency_adjustment.mode = valid_mode(mode) ? mode : "promote";
            const std::string wubi_mode = tbl["frequency_adjustment"]["wubi_mode"].value_or(std::string("disabled"));
            settings.frequency_adjustment.wubi_mode = valid_mode(wubi_mode) ? wubi_mode : "disabled";
            const auto japanese_mode = tbl["frequency_adjustment"]["japanese_mode"].value_or(std::string("promote"));
            settings.frequency_adjustment.japanese_mode = valid_mode(japanese_mode) ? japanese_mode : "promote";
            const int trigger = tbl["frequency_adjustment"]["trigger_count"].value_or(1);
            const int step = tbl["frequency_adjustment"]["linear_step"].value_or(1);
            settings.frequency_adjustment.trigger_count = trigger >= 1 && trigger <= 10 ? trigger : 1;
            settings.frequency_adjustment.linear_step = step >= 1 && step <= 10 ? step : 1;
        }
        {
            const double ratio = tbl["appearance"]["candidate_window_fixed_width_ratio"].value_or(
                kCandidateWindowFixedWidthRatioDefault);
            settings.candidate_window_fixed_width_ratio =
                ratio >= kCandidateWindowFixedWidthRatioMin && ratio <= kCandidateWindowFixedWidthRatioMax
                    ? ratio
                    : kCandidateWindowFixedWidthRatioDefault;
        }
        {
            const double ratio = tbl["appearance"]["candidate_window_fixed_height_ratio"].value_or(
                kCandidateWindowFixedHeightRatioDefault);
            settings.candidate_window_fixed_height_ratio =
                ratio >= kCandidateWindowFixedHeightRatioMin && ratio <= kCandidateWindowFixedHeightRatioMax
                    ? ratio
                    : kCandidateWindowFixedHeightRatioDefault;
        }
        const std::string skin = tbl["appearance"]["candidate_skin"].value_or(std::string("fluent"));
        settings.candidate_skin = IsValidCandidateSkinId(skin) ? skin : "fluent";
        {
            // 非法值回退到出厂 🤖，AI 候选不会因此失去来源标识
            const std::string ai_badge_style =
                tbl["appearance"]["candidate_ai_badge_style"].value_or(std::string("robot"));
            settings.candidate_ai_badge_style = IsValidCandidateAiBadgeStyle(ai_badge_style) ? ai_badge_style : "robot";
        }
        {
            const std::string theme_mode = tbl["appearance"]["theme_mode"].value_or(std::string("system"));
            if (theme_mode == "light" || theme_mode == "system" || theme_mode == "auto")
                settings.theme_mode = theme_mode == "auto" ? "system" : theme_mode;
            else
                settings.theme_mode = "dark";
        }
        {
            const std::string tsf_preedit_style = tbl["appearance"]["tsf_preedit_style"].value_or(
                tbl["input"]["tsf_preedit_style"].value_or(std::string("raw")));
            settings.tsf_preedit_style = GlobalSettings::normalizeTsfPreeditStyle(tsf_preedit_style);
            settings.tsf_preedit_shuangpin_quanpin = tbl["appearance"]["tsf_preedit_shuangpin_quanpin"].value_or(false);
        }
        // Parse into a local and publish it in one step, so readers never observe half-rewritten strings or maps.
        VoiceInputConfig voice;
        VoiceTokenSeeds voice_seeds;
        voice.enabled = tbl["voice_input"]["voice_input"].value_or(false);
        voice.hotkey_ralt = tbl["voice_input"]["hotkey_ralt"].value_or(true);
        voice.hotkey_ctrl_f9 = tbl["voice_input"]["hotkey_ctrl_f9"].value_or(true);
        voice.hotkey_ctrl_win = tbl["voice_input"]["hotkey_ctrl_win"].value_or(false);
        voice.hotkey_rctrl_ralt = tbl["voice_input"]["hotkey_rctrl_ralt"].value_or(false);
        voice.hotkey_hold_space_lock = tbl["voice_input"]["hotkey_hold_space_lock"].value_or(true);
        voice.custom_hotkey_hold = tbl["voice_input"]["custom_hotkey_hold"].value_or(std::string());
        voice.custom_hotkey_toggle = tbl["voice_input"]["custom_hotkey_toggle"].value_or(std::string());
        voice.asr_provider = tbl["voice_input"]["asr_provider"].value_or(std::string("local"));
        voice.asr_app_key = tbl["voice_input"]["asr_app_key"].value_or(std::string());
        voice.doubao_auth_mode = VoiceInput::NormalizeDoubaoAuthMode(
            tbl["voice_input"]["doubao_auth_mode"].value_or(std::string()), voice.asr_app_key);
        voice.asr_token = tbl["voice_input"]["asr_token"].value_or(std::string());
        for (const auto provider : VoiceInput::AsrProviders())
        {
            const std::string id(provider);
            voice.asr_tokens[id] =
                VoiceInput::UsableToken(tbl["voice_input"][VoiceInput::AsrTokenSlotKey(id)].value_or(std::string()));
        }
        {
            const std::string provider = VoiceInput::NormalizeProviderId(voice.asr_provider);
            std::string &stored = voice.asr_tokens[provider];
            if (VoiceInput::IsPlaceholderToken(stored) && !VoiceInput::IsPlaceholderToken(voice.asr_token))
            {
                stored = voice.asr_token;
                voice_seeds.asr = true;
            }
            voice.asr_token = stored;
        }
        voice.asr_endpoint = tbl["voice_input"]["asr_endpoint"].value_or(
            voice.asr_provider == "doubao" ? std::string("wss://openspeech.bytedance.com/api/v3/sauc/bigmodel_async")
                                           : std::string("https://api.siliconflow.cn/v1/audio/transcriptions"));
        if (voice.asr_provider == "doubao" &&
            voice.asr_endpoint == "https://api.siliconflow.cn/v1/audio/transcriptions")
        {
            voice.asr_endpoint = "wss://openspeech.bytedance.com/api/v3/sauc/bigmodel_async";
        }
        voice.asr_resource_id =
            tbl["voice_input"]["asr_resource_id"].value_or(std::string("volc.seedasr.sauc.duration"));
        voice.doubao_enable_itn = tbl["voice_input"]["doubao_enable_itn"].value_or(true);
        voice.doubao_enable_punc = tbl["voice_input"]["doubao_enable_punc"].value_or(true);
        voice.doubao_enable_ddc = tbl["voice_input"]["doubao_enable_ddc"].value_or(false);
        voice.doubao_enable_nonstream = tbl["voice_input"]["doubao_enable_nonstream"].value_or(true);
        voice.doubao_boosting_table_id = tbl["voice_input"]["doubao_boosting_table_id"].value_or(std::string());
        voice.asr_model = tbl["voice_input"]["asr_model"].value_or(std::string());
        voice.local_asr_model = tbl["voice_input"]["local_asr_model"].value_or(std::string("x-asr-zh-en-streaming"));
        voice.polish_provider = tbl["voice_input"]["polish_provider"].value_or(std::string("siliconflow"));
        voice.polish_token = tbl["voice_input"]["polish_token"].value_or(std::string());
        for (const auto provider : VoiceInput::PolishProviders())
        {
            const std::string id(provider);
            voice.polish_tokens[id] =
                VoiceInput::UsableToken(tbl["voice_input"][VoiceInput::PolishTokenSlotKey(id)].value_or(std::string()));
        }
        {
            const std::string provider = VoiceInput::NormalizeProviderId(voice.polish_provider);
            std::string &stored = voice.polish_tokens[provider];
            if (VoiceInput::IsPlaceholderToken(stored) && !VoiceInput::IsPlaceholderToken(voice.polish_token))
            {
                stored = voice.polish_token;
                voice_seeds.polish = true;
            }
            voice.polish_token = stored;
        }
        voice.polish_endpoint = tbl["voice_input"]["polish_endpoint"].value_or(
            std::string("https://api.siliconflow.cn/v1/chat/completions"));
        voice.polish_model = tbl["voice_input"]["polish_model"].value_or(std::string());
        // 设置页选 Groq 时会把当时的默认模型写盘，下线后按空值处理。
        if (IsRetiredDefaultModel(VoiceInput::NormalizeProviderId(voice.polish_provider), voice.polish_model))
            voice.polish_model.clear();
        voice.polish_thinking = tbl["voice_input"]["polish_thinking"].value_or(std::string("disabled"));
        if (!VoiceInput::IsValidThinkingLevel(voice.polish_thinking))
            voice.polish_thinking = "disabled";
        voice.polish_timeout_ms =
            std::clamp(tbl["voice_input"]["polish_timeout_ms"].value_or(VoiceInput::kPolishTimeoutDefaultMs),
                       VoiceInput::kPolishTimeoutMinMs, VoiceInput::kPolishTimeoutMaxMs);
        voice.polish_prompt = tbl["voice_input"]["polish_prompt"].value_or(std::string());
        voice.polish_prompt_id = tbl["voice_input"]["polish_prompt_id"].value_or(std::string("cleanup"));
        if (voice.polish_prompt_id == "custom")
            voice.polish_prompt_id = "custom_1";
        if (voice.polish_prompt_id != "cleanup" && voice.polish_prompt_id != "faithful" &&
            voice.polish_prompt_id != "zh2en" && voice.polish_prompt_id != "casual" &&
            voice.polish_prompt_id != "custom_1" && voice.polish_prompt_id != "custom_2" &&
            voice.polish_prompt_id != "custom_3")
        {
            voice.polish_prompt_id = "cleanup";
        }
        voice.polish_prompt_custom_1 = tbl["voice_input"]["polish_prompt_custom_1"].value_or(std::string());
        if (voice.polish_prompt_custom_1.empty())
            voice.polish_prompt_custom_1 = voice.polish_prompt;
        voice.polish_prompt_custom_2 = tbl["voice_input"]["polish_prompt_custom_2"].value_or(std::string());
        voice.polish_prompt_custom_3 = tbl["voice_input"]["polish_prompt_custom_3"].value_or(std::string());
        voice.language = tbl["voice_input"]["language"].value_or(std::string("zh-cn"));
        // notification_sound is retained as a fallback for configs written by older versions.
        const bool legacy_notification_sound = tbl["voice_input"]["notification_sound"].value_or(true);
        voice.start_sound = tbl["voice_input"]["start_sound"].value_or(legacy_notification_sound);
        voice.end_sound = tbl["voice_input"]["end_sound"].value_or(legacy_notification_sound);
        voice.mute_system_audio = tbl["voice_input"]["mute_system_audio"].value_or(false);
        voice.duck_volume_percent = std::clamp(tbl["voice_input"]["duck_volume_percent"].value_or(0), 0, 90);
        voice.polish_text = tbl["voice_input"]["polish_text"].value_or(false);
        voice.stream_inline_preedit = tbl["voice_input"]["stream_inline_preedit"].value_or(false);
        voice.commit_mode = tbl["voice_input"]["commit_mode"].value_or(std::string("tsf"));
        if (voice.commit_mode != "tsf" && voice.commit_mode != "sendinput" && voice.commit_mode != "ctrl_v")
        {
            voice.commit_mode = "tsf";
        }
        voice.copy_to_clipboard = tbl["voice_input"]["copy_to_clipboard"].value_or(false);
        settings.voice = std::move(voice);
        settings.ai.enabled = tbl["ai_assistant"]["enabled"].value_or(false);
        // The provider registry lives in the data directory (ai_providers.json) and has to be read
        // before the active provider is validated: an id the user added there is not one of the
        // built-in slots, and checking only those would reset it to deepseek on every load.
        if (const auto stored = AiAssistant::ProviderStore::Load())
        {
            settings.ai.providers = *stored;
        }
        else
        {
            settings.ai.providers = AiAssistant::ProviderStore::SeedBuiltins();
            AiAssistant::ProviderStore::Save(settings.ai.providers);
        }
        RememberProviderStoreWriteTime();
        const auto written_provider = tbl["ai_assistant"]["provider"].value<std::string>();
        settings.ai.provider =
            ResolveAiProviderId(written_provider.value_or(std::string("deepseek")), settings.ai.providers);
        // 生成式记的上次服务商只在它是合法 id 时才算数，旧配置里没有这个键时跟随当前 provider。
        settings.ai.generate_provider =
            ResolveAiGenerateProviderId(tbl["ai_assistant"]["generate_provider"].value_or(std::string()),
                                        settings.ai.provider, settings.ai.providers);
        settings.ai.token = tbl["ai_assistant"]["token"].value_or(std::string());
        settings.ai.tokens.clear();
        for (const auto provider : AiAssistantProviders())
        {
            const std::string id(provider);
            settings.ai.tokens[id] =
                VoiceInput::UsableToken(tbl["ai_assistant"][AiAssistantTokenSlotKey(id)].value_or(std::string()));
        }
        // Registry providers keep their token in config.toml as well, as token_<id>: that key is
        // DPAPI-protected and survives template merges as a credential.
        for (const auto &entry : settings.ai.providers)
        {
            if (!AiAssistant::ProviderStore::IsBuiltinProvider(entry.id))
                settings.ai.tokens[entry.id] =
                    VoiceInput::UsableToken(tbl["ai_assistant"]["token_" + entry.id].value_or(std::string()));
        }
        {
            std::string &stored = settings.ai.tokens[settings.ai.provider];
            if (stored.empty() && written_provider != std::string())
                stored = VoiceInput::UsableToken(settings.ai.token);
            settings.ai.token = stored;
        }
        settings.ai.endpoint =
            tbl["ai_assistant"]["endpoint"].value_or(std::string("https://api.deepseek.com/chat/completions"));
        settings.ai.model = tbl["ai_assistant"]["model"].value_or(std::string("deepseek-v4-flash"));
        const AiAssistantConfig ai_defaults;
        settings.ai.endpoints = ai_defaults.endpoints;
        settings.ai.models = ai_defaults.models;
        for (const auto provider : AiAssistantProviders())
        {
            const std::string id(provider);
            const auto load_slot = [&](const std::string &key, const std::string &legacy, std::string &target) {
                // 空值和服务商已下线的旧默认模型都表示「用默认值」：早于 #610 的版本会把默认值原样写盘。
                const auto usable = [&](const std::string &value) {
                    return !value.empty() && !(key == "model" && IsRetiredDefaultModel(id, value));
                };
                const std::string stored = tbl["ai_assistant"][key + "_" + id].value_or(std::string());
                if (usable(stored))
                    target = stored;
                else if (id == settings.ai.provider && usable(legacy))
                    target = legacy;
            };
            load_slot("endpoint", settings.ai.endpoint, settings.ai.endpoints[id]);
            load_slot("model", settings.ai.model, settings.ai.models[id]);
        }
        settings.ai.endpoint = settings.ai.endpoints[settings.ai.provider];
        settings.ai.model = settings.ai.models[settings.ai.provider];
        // Registry-only providers have no endpoint_/model_ slot that survives an upgrade; their
        // values come from the store.
        AiAssistant::ProviderStore::ResolveActive(settings.ai.active, settings.ai.endpoint, settings.ai.model,
                                                  settings.ai.provider, settings.ai.providers);
        const int ai_limit = tbl["ai_assistant"]["candidate_limit"].value_or(3);
        settings.ai.candidate_limit = ai_limit >= 1 && ai_limit <= 10 ? ai_limit : 3;
        settings.ai.candidate_position =
            std::string(AiAssistant::CandidatePositionSetting(AiAssistant::ParseCandidatePosition(
                tbl["ai_assistant"]["candidate_position"].value_or(std::string("page_end")))));
        settings.ai.thinking = tbl["ai_assistant"]["thinking"].value_or(std::string("disabled"));
        if (!VoiceInput::IsValidThinkingLevel(settings.ai.thinking))
            settings.ai.thinking = "disabled";
        // 旧配置里没有这个键，缺省按 auto：本机地址与未知服务不带 response_format，
        // 原生实现照旧带上，升级后行为对已有的云端用户不变。
        settings.ai.json_mode =
            ChatCompletions::NormalizeJsonMode(tbl["ai_assistant"]["json_mode"].value_or(std::string("auto")));
        const std::string legacy_ai_prompt = tbl["ai_assistant"]["prompt"].value_or(settings.ai.prompt);
        settings.ai.prompt_id = tbl["ai_assistant"]["prompt_id"].value_or(std::string("custom_1"));
        if (settings.ai.prompt_id != "custom_1" && settings.ai.prompt_id != "custom_2" &&
            settings.ai.prompt_id != "custom_3")
            settings.ai.prompt_id = "custom_1";
        settings.ai.prompt_custom_1 = tbl["ai_assistant"]["prompt_custom_1"].value_or(std::string());
        if (settings.ai.prompt_custom_1.empty())
            settings.ai.prompt_custom_1 = legacy_ai_prompt;
        settings.ai.prompt_custom_2 = tbl["ai_assistant"]["prompt_custom_2"].value_or(std::string());
        settings.ai.prompt_custom_3 = tbl["ai_assistant"]["prompt_custom_3"].value_or(std::string());
        settings.ai.prompt = settings.ai.prompt_id == "custom_2"   ? settings.ai.prompt_custom_2
                             : settings.ai.prompt_id == "custom_3" ? settings.ai.prompt_custom_3
                                                                   : settings.ai.prompt_custom_1;
        settings.tencent_tmt.enabled = tbl["tencent_tmt"]["enabled"].value_or(false);
        settings.tencent_tmt.secret_id = tbl["tencent_tmt"]["secret_id"].value_or(std::string());
        settings.tencent_tmt.secret_key = tbl["tencent_tmt"]["secret_key"].value_or(std::string());
        settings.tencent_tmt.region = tbl["tencent_tmt"]["region"].value_or(std::string("ap-guangzhou"));
        if (settings.tencent_tmt.region.empty())
            settings.tencent_tmt.region = "ap-guangzhou";
        settings.tencent_tmt.target_language = tbl["tencent_tmt"]["target_language"].value_or(std::string("en"));
        if (!IsValidTranslationTargetLanguage(settings.tencent_tmt.target_language))
            settings.tencent_tmt.target_language = "en";
        settings.aliyun_mt.enabled = tbl["aliyun_mt"]["enabled"].value_or(false);
        settings.aliyun_mt.secret_id = tbl["aliyun_mt"]["secret_id"].value_or(std::string());
        settings.aliyun_mt.secret_key = tbl["aliyun_mt"]["secret_key"].value_or(std::string());
        settings.custom_translation.enabled = tbl["custom_translation"]["enabled"].value_or(false);
        settings.custom_translation.endpoint = tbl["custom_translation"]["endpoint"].value_or(std::string());
        settings.custom_translation.api_key = tbl["custom_translation"]["api_key"].value_or(std::string());
        settings.niutrans.enabled = tbl["niutrans"]["enabled"].value_or(false);
        settings.niutrans.app_id = tbl["niutrans"]["app_id"].value_or(std::string());
        settings.niutrans.apikey = tbl["niutrans"]["apikey"].value_or(std::string());
        settings.bilibili_translate.model = BilibiliTranslation::NormalizeModel(
            tbl["bilibili_translate"]["model"].value_or(std::string(BilibiliTranslation::kDefaultModel)));
        // [translation].provider 是唯一来源；旧配置缺这个键时从各提供方的 enabled 布尔推导，
        // 再把布尔按 provider 归一，保证旧版读回时选择不丢。
        settings.translation_english_target_language =
            tbl["translation"]["english_target_language"].value_or(std::string("zh"));
        if (!IsValidEnglishTranslationTargetLanguage(settings.translation_english_target_language))
            settings.translation_english_target_language = "zh";
        settings.translation_provider = tbl["translation"]["provider"].value_or(std::string());
        if (IsValidTranslationProvider(settings.translation_provider))
        {
            // 用户在设置页明确选过，腾讯云的旧门禁跟着选择走。
            settings.tencent_tmt.enabled = settings.translation_provider == "tencent";
        }
        else
        {
            // 推导出腾讯云时保留 tencent_tmt.enabled 原值：旧版要它为 true 才会发请求，
            // 升级不能替用户把候选词发给腾讯云。
            if (settings.niutrans.enabled)
                settings.translation_provider = "niutrans";
            else if (settings.aliyun_mt.enabled)
                settings.translation_provider = "aliyun";
            else if (settings.custom_translation.enabled)
                settings.translation_provider = "custom";
            else
                settings.translation_provider = "tencent";
        }
        settings.niutrans.enabled = settings.translation_provider == "niutrans";
        settings.aliyun_mt.enabled = settings.translation_provider == "aliyun";
        settings.custom_translation.enabled = settings.translation_provider == "custom";
        // 英文候选单独选的服务；没有（拆分之前的配置）就跟中文候选用同一家。
        settings.translation_english_provider = tbl["translation"]["english_provider"].value_or(std::string());
        settings.translation_english_provider_explicit =
            IsValidTranslationProvider(settings.translation_english_provider);
        if (!settings.translation_english_provider_explicit)
            settings.translation_english_provider = settings.translation_provider;
        DeriveTranslationConfig(settings);
        {
            NetworkProxyConfig proxy;
            proxy.mode = tbl["network"]["proxy_mode"].value_or(std::string("system"));
            if (proxy.mode != "system" && proxy.mode != "none" && proxy.mode != "custom")
                proxy.mode = "system";
            proxy.server = NormalizeNetworkProxyServer(tbl["network"]["proxy_server"].value_or(std::string()));
            settings.network_proxy = std::move(proxy);
        }
        {
            SyncConfig sync;
            sync.enabled = tbl["sync"]["enabled"].value_or(false);
            sync.backend = tbl["sync"]["backend"].value_or(std::string("off"));
            if (sync.backend != "off" && sync.backend != "webdav" && sync.backend != "s3")
                sync.backend = "off";
            sync.auto_upload_minutes = static_cast<int>(tbl["sync"]["auto_upload_minutes"].value_or(0));
            if (sync.auto_upload_minutes < 0)
                sync.auto_upload_minutes = 0;
            if (sync.auto_upload_minutes > 1440)
                sync.auto_upload_minutes = 1440;
            sync.keep_snapshots = static_cast<int>(tbl["sync"]["keep_snapshots"].value_or(5));
            if (sync.keep_snapshots < 1)
                sync.keep_snapshots = 1;
            if (sync.keep_snapshots > 20)
                sync.keep_snapshots = 20;
            sync.include_models = tbl["sync"]["include_models"].value_or(false);
            sync.webdav_url = tbl["sync"]["webdav_url"].value_or(std::string());
            sync.webdav_username = tbl["sync"]["webdav_username"].value_or(std::string());
            sync.webdav_password = tbl["sync"]["webdav_password"].value_or(std::string());
            sync.s3_endpoint = tbl["sync"]["s3_endpoint"].value_or(std::string());
            sync.s3_region = tbl["sync"]["s3_region"].value_or(std::string("us-east-1"));
            if (sync.s3_region.empty())
                sync.s3_region = "us-east-1";
            sync.s3_bucket = tbl["sync"]["s3_bucket"].value_or(std::string());
            sync.s3_path_style = tbl["sync"]["s3_path_style"].value_or(true);
            sync.s3_prefix = tbl["sync"]["s3_prefix"].value_or(std::string("msime"));
            sync.s3_access_key = tbl["sync"]["s3_access_key"].value_or(std::string());
            sync.s3_secret_key = tbl["sync"]["s3_secret_key"].value_or(std::string());
            settings.sync = std::move(sync);
        }
        settings.vim_mode_apps = FanyImeVimModeApps::Parse(text);
        RememberConfigSnapshot(identity_before_read, text);
        const bool clipboard_history = settings.clipboard_history_enabled;
        PublishSettings(draft);
        if (reset_active_mode)
            g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
        RefreshEffectiveTsfPreeditStyle();
        if (!clipboard_history && (previous_clipboard_history || !g_loader.clipboard_history_loaded))
            ClipboardHistory::Clear();
        g_loader.clipboard_history_loaded = true;
        ClipboardMonitor::Sync(clipboard_history);
        if (seeds)
            *seeds = voice_seeds;
        PublishLoadedHostSettings();
        return true;
    }
    catch (const toml::parse_error &)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
        // 记下这份解析失败的内容，等文件再变时才重试；否则手改出语法错误后，
        // 每次轮询都会因为身份不一致而整读并解析一遍。
        RememberConfigSnapshot(identity_before_read, text);
        return false;
    }
}

void PersistSeededVoiceInputTokenSlots(const VoiceTokenSeeds &seeds)
{
    VoiceInputConfig voice = CurrentImeSettings()->voice;
    if (seeds.asr)
    {
        const std::string id = VoiceInput::NormalizeProviderId(voice.asr_provider);
        const std::string key = VoiceInput::AsrTokenSlotKey(id);
        if (!key.empty())
            WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(voice.asr_tokens[id]));
    }
    if (seeds.polish)
    {
        const std::string id = VoiceInput::NormalizeProviderId(voice.polish_provider);
        const std::string key = VoiceInput::PolishTokenSlotKey(id);
        if (!key.empty())
            WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(voice.polish_tokens[id]));
    }
}

void MigrateLegacyVoiceInputConfig(VoiceInputConfig &voice)
{
    if (!voice.asr_token.empty())
        return;
    const std::filesystem::path legacy_path =
        std::filesystem::path(CommonUtils::get_local_appdata_path_w()) / L"MetasequoiaVoiceInput" / L"config.toml";
    if (!std::filesystem::exists(legacy_path))
        return;
    try
    {
        std::ifstream legacy_input(legacy_path, std::ios::binary);
        const std::string legacy_text((std::istreambuf_iterator<char>(legacy_input)), std::istreambuf_iterator<char>());
        const toml::table legacy = toml::parse(legacy_text);
        const std::string asr_token = legacy["asr_api"]["token"].value_or(std::string());
        if (asr_token.empty())
            return;
        const auto migrate_string = [](const std::string &key, const std::string &value, std::string &target) {
            if (WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(value)))
                target = value;
        };
        const auto migrate_bool = [](const std::string &key, bool value, bool &target) {
            if (WriteConfiguredValue("voice_input", key, value ? "true" : "false"))
                target = value;
        };
        migrate_string("asr_provider", legacy["asr_api"]["provider"].value_or(std::string("siliconflow")),
                       voice.asr_provider);
        migrate_string("asr_token", asr_token, voice.asr_token);
        migrate_string("asr_endpoint", legacy["asr_api"]["endpoint"].value_or(voice.asr_endpoint), voice.asr_endpoint);
        migrate_string("polish_provider", legacy["polish_api"]["provider"].value_or(std::string("siliconflow")),
                       voice.polish_provider);
        migrate_string("polish_token", legacy["polish_api"]["token"].value_or(std::string()), voice.polish_token);
        migrate_string("polish_endpoint", legacy["polish_api"]["endpoint"].value_or(voice.polish_endpoint),
                       voice.polish_endpoint);
        migrate_string("language", legacy["settings"]["language"].value_or(std::string("zh-cn")), voice.language);
        const bool notification_sound = legacy["settings"]["notification_sound"].value_or(true);
        migrate_bool("start_sound", notification_sound, voice.start_sound);
        migrate_bool("end_sound", notification_sound, voice.end_sound);
        migrate_bool("polish_text", legacy["settings"]["polish_text"].value_or(false), voice.polish_text);
    }
    catch (const toml::parse_error &)
    {
#ifdef FANY_DEBUG
        (void)0;
#endif
    }
}
} // namespace

namespace ime_config_detail
{
SchemeType ParseScheme(const std::string &value)
{
    if (value == "quanpin")
    {
        return SchemeType::Quanpin;
    }
    if (value == "wubi")
    {
        return SchemeType::Wubi;
    }
    if (value == "zhuyin")
    {
        return SchemeType::Zhuyin;
    }
    return SchemeType::Shuangpin;
}
} // namespace ime_config_detail

void InvalidateImeConfigWriteTime()
{
    std::lock_guard lock(g_loader.state_mutex);
    g_loader.last_identity.reset();
    g_loader.last_content_hash.reset();
    g_loader.next_hash_check = {};
    g_loader.provider_store_seen = false;
}

void InitImeConfig()
{
    g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
    // Build the path from the wide accessor: std::filesystem::path(std::string) decodes with the
    // system ANSI code page, which corrupts a non-ASCII (e.g. Chinese) user profile path on a
    // non-UTF-8 ACP machine and makes every config read/write fail ("设置保存失败").
    g_loader.path = std::filesystem::path(CommonUtils::get_ime_config_dir_w()) / L"config.toml";
    std::error_code create_error;
    std::filesystem::create_directories(g_loader.path.parent_path(), create_error);
    CommonUtils::ensure_ime_data_writable();
    RecoverLegacyAcpMangledConfig();
    SyncConfigWithInstalledTemplate();
    VoiceTokenSeeds seeds;
    bool loaded = false;
    {
        std::lock_guard writer_lock(g_loader.reload_mutex);
        loaded = LoadImeConfig(&seeds);
    }
    if (loaded)
    {
        EditImeSettings([&seeds](ImeSettings &settings) {
            VoiceInputConfig &voice = settings.voice;
            MigrateLegacyVoiceInputConfig(voice);
            if (VoiceInput::NormalizeProviderId(voice.asr_provider) == "siliconflow" &&
                voice.asr_model == "TeleAI/TeleSpeechASR")
            {
                const std::string model = VoiceInput::DefaultAsrModel("siliconflow");
                if (WriteConfiguredValue("voice_input", "asr_model", EscapeTomlBasicString(model)))
                    voice.asr_model = model;
            }
            const std::string asr_id = VoiceInput::NormalizeProviderId(voice.asr_provider);
            if (VoiceInput::IsPlaceholderToken(voice.asr_tokens[asr_id]) &&
                !VoiceInput::IsPlaceholderToken(voice.asr_token))
            {
                voice.asr_tokens[asr_id] = voice.asr_token;
                seeds.asr = true;
            }
            const std::string polish_id = VoiceInput::NormalizeProviderId(voice.polish_provider);
            if (VoiceInput::IsPlaceholderToken(voice.polish_tokens[polish_id]) &&
                !VoiceInput::IsPlaceholderToken(voice.polish_token))
            {
                voice.polish_tokens[polish_id] = voice.polish_token;
                seeds.polish = true;
            }
            return true;
        });
        PersistSeededVoiceInputTokenSlots(seeds);
        ProtectPlaintextCredentials();
    }
}

namespace
{
bool ReloadIfChangedLocked()
{
    bool config_changed = false;
    bool store_changed = false;
    {
        std::lock_guard state_lock(g_loader.state_mutex);
        // 每次轮询只看文件身份（卷、文件索引、大小、创建/修改/变更时间），不读内容。
        // 原子替换会换文件索引；就地写入即便把修改时间改回原值，NTFS 的 ChangeTime 也会变。
        const bool config_notified = g_loader.change_notification.Poll();
        const auto identity = ReadConfigFileIdentity(g_loader.path);
        config_changed = identity && (!g_loader.last_identity || !(*identity == *g_loader.last_identity));
        const auto now = std::chrono::steady_clock::now();
        if (!config_changed && (config_notified || now >= g_loader.next_hash_check))
        {
            // 身份没变时，只在收到 config.toml 的变更通知、或到了 30 秒复核点时才整读算摘要：
            // 前者覆盖取不到 ChangeTime 的文件系统，后者兜住丢失的通知。
            // 不能每次轮询都算摘要，那会让空闲的 Server 每 300ms 整读一遍配置（#1689）。
            if (now >= g_loader.next_hash_check)
                g_loader.next_hash_check = now + kConfigHashCheckInterval;
#ifdef MSIME_CONFIG_TEST_HOOKS
            g_loader.hash_reads.fetch_add(1);
#endif
            config_changed =
                g_loader.last_content_hash && HashFileContents(g_loader.path) != *g_loader.last_content_hash;
        }
        if (!config_changed && g_loader.provider_store_seen)
        {
            std::error_code store_error;
            const auto store_time =
                std::filesystem::last_write_time(AiAssistant::ProviderStore::StorePath(), store_error);
            const auto current = store_error ? std::nullopt : std::optional(store_time);
            store_changed = current != g_loader.provider_store_last_write_time;
        }
    }
    if (!config_changed && !store_changed)
    {
        return false;
    }
    return LoadImeConfig();
}

ImeConfigRevision ReadLoadedLocked(const std::function<void()> &read)
{
    read();
    std::lock_guard state_lock(g_loader.state_mutex);
    return {g_loader.last_content_hash, g_loader.provider_store_last_write_time};
}
} // namespace

bool ReloadImeConfigIfChanged()
{
    // 界面线程、统计管道线程、语音浮层等多个线程都会调用这里，串行化避免同一次变更重载两遍。
    std::lock_guard reload_lock(g_loader.reload_mutex);
    return ReloadIfChangedLocked();
}

bool ImeConfigReloadPending()
{
    std::lock_guard state_lock(g_loader.state_mutex);
    const auto identity = ReadConfigFileIdentity(g_loader.path);
    if (identity && (!g_loader.last_identity || !(*identity == *g_loader.last_identity)))
        return true;
    if (!g_loader.provider_store_seen)
        return false;
    std::error_code error;
    const auto store_time = std::filesystem::last_write_time(AiAssistant::ProviderStore::StorePath(), error);
    return (error ? std::nullopt : std::optional(store_time)) != g_loader.provider_store_last_write_time;
}

void WatchImeConfigFiles(void *stop, const std::function<void()> &changed)
{
    ConfigChangeNotification config;
    ConfigChangeNotification providers;
    bool announced = false;
    std::chrono::steady_clock::time_point checked;
    // Notifications restart the wait, so the due time is compared with the clock rather than left to the timeout.
    // The floor paces repeats while the caller has not yet run the check.
    const auto check_due = [&checked] {
        std::lock_guard state_lock(g_loader.state_mutex);
        return (std::max)(g_loader.next_hash_check, checked + std::chrono::seconds(1));
    };
    for (;;)
    {
        config.Watch(GetImeConfigPath());
        providers.Watch(AiAssistant::ProviderStore::StorePath());
        if (!announced)
        {
            changed();
            announced = true;
        }
        const HANDLE handles[] = {stop, config.Event(), providers.Event()};
        const bool watching = handles[1] && handles[2];
        DWORD timeout = kConfigUnwatchedPollMs;
        if (watching)
        {
            const auto left =
                std::chrono::ceil<std::chrono::milliseconds>(check_due() - std::chrono::steady_clock::now());
            timeout = static_cast<DWORD>(
                std::clamp<long long>(left.count(), 0, std::chrono::milliseconds(kConfigHashCheckInterval).count()));
        }
        const DWORD result = WaitForMultipleObjects(watching ? 3 : 1, handles, FALSE, timeout);
        if (result == WAIT_OBJECT_0 || result == WAIT_FAILED)
            return;
        // Lets a multi-step save finish, and caps the rate while the data directory is being written.
        if (result != WAIT_TIMEOUT && WaitForSingleObject(stop, kConfigWatchSettleMs) == WAIT_OBJECT_0)
            return;
        if (result == WAIT_TIMEOUT || (watching && std::chrono::steady_clock::now() >= check_due()))
        {
            // A deleted and recreated directory leaves the old handle silent, so watch it afresh.
            config.Stop();
            providers.Stop();
            config.Watch(GetImeConfigPath());
            providers.Watch(AiAssistant::ProviderStore::StorePath());
            changed();
            checked = std::chrono::steady_clock::now();
            continue;
        }
        const bool config_changed = config.Poll();
        if (providers.Poll() || config_changed)
            changed();
    }
}

ImeConfigRevision ReadLoadedImeConfig(const std::function<void()> &read)
{
    std::lock_guard reload_lock(g_loader.reload_mutex);
    return ReadLoadedLocked(read);
}

std::optional<ImeConfigRevision> TryReloadAndReadImeConfig(const std::function<void()> &read)
{
    std::unique_lock reload_lock(g_loader.reload_mutex, std::try_to_lock);
    if (!reload_lock)
        return std::nullopt;
    ReloadIfChangedLocked();
    return ReadLoadedLocked(read);
}

const std::filesystem::path &GetImeConfigPath()
{
    return g_loader.path;
}

std::string GetConfiguredSessionBackend()
{
    return CurrentImeSettings()->session_backend;
}
