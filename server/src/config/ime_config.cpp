#include "window/caret_state_indicator_policy.h"
#include "engine/local_modes/date_time_format.h"
#include "window/candidate_view_model.h"
#include "ime_config.h"
#include "config/ime_config_internal.h"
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
#include <shared_mutex>
#include <string>
#include <string_view>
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

namespace
{
std::string g_session_backend = "legacy";
} // namespace

namespace ime_config_detail
{
SchemeType g_input_scheme = SchemeType::Shuangpin;
std::string g_input_mode = "chinese";
std::atomic<bool> g_configured_input_mode_japanese{false};
std::atomic<ActiveInputMode> g_active_input_mode{ActiveInputMode::Configured};
std::atomic<FanyImeMultilingualInput::Target> g_language_switch_target{FanyImeMultilingualInput::Target::Follow};
std::atomic_bool g_japanese_kana_layout{false};
std::atomic<bool> g_japanese_edit_by_kana{true};
std::atomic<bool> g_japanese_comma_period_paging{false};
std::atomic<bool> g_japanese_bracket_candidates{false};
std::atomic<japanese::PreeditStyle> g_japanese_inline_style{japanese::PreeditStyle::Kana};
std::atomic<japanese::PreeditStyle> g_japanese_candidate_style{japanese::PreeditStyle::Kana};
std::string g_character_set = "simplified";
std::string g_default_ime_mode = "chinese";
std::string g_ime_mode_scope = "app";
bool g_switch_language_shift_enabled = true;
bool g_switch_language_ctrl_enabled = false;
bool g_switch_language_ctrl_alt_space_enabled = true;
std::atomic<bool> g_japanese_shortcut_enabled{false};
bool g_character_set_shortcut_enabled = true;
bool g_commit_pinyin_shift_enter_enabled = true;
InputStateShortcutValues g_input_state_shortcuts = [] {
    InputStateShortcutValues values;
    const auto defaults = FanyImeInputStateShortcuts::Defaults();
    for (std::size_t i = 0; i < values.size(); ++i)
        values[i] = defaults[i];
    return values;
}();
int g_candidate_page_size = 8;
std::string g_candidate_font = "Noto Sans SC";
std::string g_candidate_english_font = "Segoe UI";
std::string g_candidate_default_font = "Microsoft YaHei";
std::vector<std::string> g_candidate_fallback_fonts = {"Noto Sans SC", "Microsoft YaHei"};
int g_candidate_font_size = 16;
int g_candidate_window_preedit_font_size = 16;
std::string g_candidate_translation_font;
int g_candidate_translation_font_size = 0;
std::atomic_bool g_diagnostic_log_enabled{false};
std::atomic_bool g_tsf_diagnostic_log_enabled{false};
// 本机输入统计，默认关闭。关闭是整个统计链路的门控：线程收到帧也只丢弃，
// 不会创建 stats.db，这是隐私契约里可观察的那一半。
std::atomic_bool g_statistics_enabled{false};
// 统计保留策略（forever|30d|90d|180d|365d），默认永久保留。
std::string g_statistics_retention = "forever";
std::string g_candidate_text_color = "auto";
std::string g_first_candidate_text_color = "auto";
bool g_first_candidate_background = true;
std::string g_shuangpin_schema = "xiaohe";
std::string g_wubi_schema = "wubi86";
// 五笔拼音混输是独立开关：同一串字母同时给五笔码表和全拼，五笔候选在前。与 z 键角色无关。
bool g_wubi_mixed_pinyin = false;
// 混输时在拼音候选后显示该词的五笔全码，方便学五笔。默认关闭：新增显示内容不改变升级用户的现有观感。
bool g_wubi_code_hint = false;
// 造词时 Esc 只清掉还没选的拼音、保留已选的词（小狼毫风格），第二次 Esc 才整体取消。默认关闭。
bool g_escape_keeps_selected_word = false;
// 回车上屏英文时顺带写入英文词库。默认开启，保持原有行为。
bool g_enter_learns_english_word = true;
// 英文候选模式下空格、数字键或鼠标上屏后自动补一个空格。默认开启。
bool g_english_commit_with_space = true;
// 汉字与 ASCII 英文字母/数字相邻上屏时补半角空格。默认关闭，升级用户零行为变化。
bool g_chinese_ascii_spacing = false;
// 开着上面那个开关时，把一条候选内部的汉字与 ASCII 字母/数字也隔开。默认关闭。
bool g_chinese_ascii_spacing_within_word = false;
// 二三候选键：; 与 '、左右 Shift、左右 Ctrl 三组可以同时开。默认都关，升级用户的分号、单引号、Shift 和 Ctrl 保持原样。
bool g_second_third_semicolon_quote = false;
bool g_second_third_shift = false;
bool g_second_third_ctrl = false;
// 全拼下单引号是隔音符；开了这项才让它也选第三候选（分号不受影响）。默认关闭。
bool g_quanpin_quote_selects_third = false;
// 英文候选模式下在高亮候选下方显示音标与释义。默认开启。
// 五笔 z 键角色两态：off | wildcard。非法值回落 off（升级用户零变化）。
std::string g_wubi_z_mode = "off";
// 四码唯一自动上屏与顶字是两个独立开关，与混输、z 键角色都无关：前者决定第四键落下即上屏，
// 后者决定完整四码后再敲字母时是否上屏首选并把字母留作下一组合开头。两者默认都开，
// 保持开关落地前的无条件行为，升级用户零感知。
bool g_wubi_four_code_auto_commit = true;
bool g_wubi_fifth_code_top_commit = true;
std::string g_shuangpin_preedit_mode = "quanpin";
std::string g_tsf_preedit_style = "raw";
// 双拼方案下行内 / 候选窗预编辑显示转换后的全拼（原始按键去掉分词符号），默认关闭。
bool g_tsf_preedit_shuangpin_quanpin = false;
bool g_candidate_window_preedit_shuangpin_quanpin = false;
bool g_shuangpin_helpcode_enabled = true;
bool g_shuangpin_helpcode_direct = true;
bool g_shuangpin_helpcode_trigger_backtick = false;
bool g_shuangpin_helpcode_trigger_semicolon = true;
bool g_shuangpin_helpcode_trigger_uppercase = false;
bool g_shuangpin_mid_sentence_helpcode_enabled = false;
bool g_shuangpin_mid_sentence_helpcode_backtick = true;
bool g_shuangpin_mid_sentence_helpcode_semicolon = false;
bool g_shuangpin_mid_sentence_helpcode_uppercase = false;
bool g_shuangpin_direct_helpcode_enabled = false;
bool g_shuangpin_direct_helpcode_slash = true;
bool g_shuangpin_direct_helpcode_uppercase = false;
bool g_shuangpin_direct_helpcode_end_trigger = false;
bool g_quanpin_helpcode_enabled = true;
bool g_paging_helpcode_minus_equal = false;
bool g_paging_helpcode_comma_period = false;
bool g_paging_helpcode_brackets = false;
bool g_paging_helpcode_tab = false;
bool g_paging_helpcode_page_up_down = false;
std::string g_shuangpin_helpcode_schema = "lantian";
std::string g_quanpin_helpcode_schema = "lantian";
bool g_show_shuangpin_helpcode_in_candidate_window = true;
bool g_show_quanpin_helpcode_in_candidate_window = true;
// The legacy single "quanpin.autocorrect" key is deliberately not read anymore:
// all four correction types default to off and users opt in from the settings page.
// The two legacy switches may still be set by users who had them on; the deletion and
// insertion keys are new and get no inheritance from them (upgrade default: off).
bool g_quanpin_autocorrect_transposition = false;
bool g_quanpin_autocorrect_neighbor = false;
bool g_quanpin_autocorrect_deletion = false;
bool g_quanpin_autocorrect_insertion = false;
// Whether correction-sourced candidates show the trailing "*" marker. On by default.
bool g_quanpin_autocorrect_marker = true;
// Whether fuzzy pinyin candidates annotate changed readings with their canonical spelling. On by
// default; display-only, never changes committed text.
bool g_fuzzy_pinyin_hint = true;
// Bitmask of FuzzyPinyinRule bits. All off by default so upgrades never change behavior.
std::uint32_t g_fuzzy_pinyin_rules = 0;
// Master switch, off by default. It gates GetConfiguredFuzzyPinyinOptions only; the rule
// bitmask above keeps its value so temporary disable/enable preserves the user's choices.
bool g_fuzzy_pinyin_enabled = false;
// First-enable seed marker: once set, toggling the master switch never rewrites the rule
// keys. Internal key — never sent to the settings page; if the template loses it, the
// upgrade merge drops it and every user gets re-seeded on the next master-switch flip.
bool g_fuzzy_seeded = false;
bool g_floating_toolbar_enabled = true;
bool g_caret_state_indicator_enabled = false;
bool g_caret_state_indicator_on_focus = false;
std::string g_caret_state_indicator_position = FanyImeUi::kDefaultCaretStatePosition;
FloatingToolbarItemsConfig g_floating_toolbar_items;
double g_floating_toolbar_scale = 1.0;
int g_floating_toolbar_font_size = kFloatingToolbarFontSizeDefault;
bool g_floating_toolbar_auto_hide = false;
int g_floating_toolbar_auto_hide_delay = kFloatingToolbarAutoHideDelayDefault;
bool g_floating_toolbar_shadow = true;
bool g_floating_toolbar_position_valid = false;
int g_floating_toolbar_position_x = 0;
int g_floating_toolbar_position_y = 0;
bool g_english_candidates_enabled = false;
bool g_candidate_translations_enabled = false;
std::atomic_bool g_english_candidate_translations_enabled{false};
std::atomic_bool g_candidate_translation_show_pos{true};
std::atomic_bool g_candidate_translation_single_sense{false};
std::atomic_bool g_english_candidate_translation_show_pos{true};
std::atomic_bool g_english_candidate_translation_single_sense{false};
std::atomic_bool g_candidate_translation_phonetics{false};
std::atomic_bool g_english_candidate_phonetics{false};
int g_english_mixed_input_min_chars = kEnglishMixedInputMinCharsDefault;
int g_english_mixed_input_first_page_count = kEnglishMixedInputFirstPageCountDefault;
bool g_cloud_candidates_enabled = true;
// 整句候选来源与去重补位开关：词格、Google 和神经速度档默认开，神经效果档与去重补位默认关。
bool g_assoc_sentence_wordlattice = false;
bool g_assoc_sentence_google = true;
bool g_assoc_sentence_neural_desktop = false;
bool g_assoc_sentence_neural_keyboard = true;
bool g_assoc_context_candidate_rerank = false;
bool g_assoc_prefix_completion = true;
std::size_t g_assoc_prefix_completion_min_chars = metasequoia::kPrefixCompletionDefaultMinimumChars;
bool g_assoc_sentence_show_next_on_duplicate = false;
// octagram 语法模型（八股文 .gram）：总开关默认关；模型 id 默认空（空 = 未选择任何模型）。
// 奖励权重与六参数不进设置页，供配置文件高级调参；默认对齐万象现行（wanxiang.schema.yaml）。
bool g_assoc_sentence_collocation_enabled = false;
std::string g_assoc_sentence_collocation_model;
double g_assoc_sentence_collocation_weight = 1.0;
int g_assoc_sentence_collocation_max_length = 6;
int g_assoc_sentence_collocation_min_length = 2;
double g_assoc_sentence_collocation_penalty = -14.0;
double g_assoc_sentence_collocation_non_penalty = -6.0;
double g_assoc_sentence_collocation_weak_penalty = -100.0;
double g_assoc_sentence_collocation_rear_penalty = -18.0;
// 候选窗整句候选后的来源标签（〔Trigram〕〔神经K〕等），默认不显示。
bool g_assoc_sentence_source_badge = false;
bool g_emoji_mixed_input_enabled = false;
bool g_kaomoji_mixed_input_enabled = false;
bool g_symbol_mixed_input_enabled = false;
bool g_radical_mode_enabled = true;
bool g_quick_phrase_candidates_enabled = false;
bool g_quick_phrase_frequency_enabled = true;
bool g_mixed_candidates_enabled = true;
bool g_date_time_candidates_enabled = false;
bool g_date_time_menu_enabled = true;
std::mutex g_date_time_format_mutex;
std::string g_date_time_date_format; // guarded by g_date_time_format_mutex
std::string g_date_time_time_format; // guarded by g_date_time_format_mutex
bool g_date_time_mode_enabled = true;
bool g_emoji_mode_enabled = false;
bool g_kaomoji_mode_enabled = false;
bool g_symbol_mode_enabled = true;
bool g_jianpin_mode_enabled = true;
bool g_y_mode_enabled = true;
bool g_r_mode_enabled = true;
bool g_v_mode_enabled = true;
bool g_clipboard_history_enabled = false;
bool g_language_bar_enabled = true;
bool g_language_bar_show_ime_mode = true;
bool g_language_bar_show_double_single_byte = true;
bool g_language_bar_show_punctuation = true;
// DR Dict 词典联动：右键菜单「查词典」与两个查词快捷键，默认全部关闭。候选窗右键菜单在界面线程上读，
// 快捷键在工作线程上读，所以用原子量。
std::atomic<bool> g_dr_dict_enabled{false};
std::atomic<bool> g_dr_dict_lookup_candidate_hotkey{false};
std::atomic<bool> g_dr_dict_lookup_preedit_hotkey{false};
std::atomic<bool> g_dr_dict_english_popup{true};
bool g_paging_minus_equal_enabled = true;
bool g_paging_comma_period_enabled = false;
bool g_paging_brackets_enabled = false;
bool g_paging_tab_enabled = true;
bool g_paging_page_up_down_enabled = true;
// Off by default: the wheel only reaches the candidate host when Windows'
// "scroll inactive windows on hover" is on, so the feature is opt-in.
bool g_paging_mouse_wheel_enabled = false;
bool g_candidate_arrow_navigation_enabled = true;
bool g_candidate_horizontal_arrow_navigation_enabled = false;
bool g_word_to_character_enabled = false;
std::string g_word_to_character_keys = "brackets";
bool g_smart_punctuation_enabled = false;
bool g_smart_punctuation_space_convert_enabled = false;
bool g_smart_punctuation_direct_digit_enabled = false;
bool g_smart_punctuation_direct_letter_enabled = false;
bool g_smart_punctuation_repeat_to_chinese_enabled = false;
bool g_paired_punctuation_enabled = true;
bool g_fullwidth_follows_language = false;
bool g_chinese_fullwidth = false;
bool g_japanese_fullwidth = false;
bool g_discard_spelling_on_blur_enabled = false;
bool g_enumeration_comma_backslash_enabled = true;
bool g_enumeration_comma_slash_enabled = true;
std::string g_punctuation_lock = "follow";
std::string g_candidate_window_layout = "vertical";
bool g_candidate_window_follow_cursor = true;
bool g_candidate_window_fit_content = false;
bool g_candidate_window_single_line = false;
bool g_candidate_window_fixed_width = false;
double g_candidate_window_fixed_width_ratio = kCandidateWindowFixedWidthRatioDefault;
bool g_candidate_window_fixed_height = false;
double g_candidate_window_fixed_height_ratio = kCandidateWindowFixedHeightRatioDefault;
std::string g_candidate_skin = "fluent";
std::string g_candidate_window_preedit_style = "pinyin";
std::string g_candidate_ai_badge_style = "robot";
std::string g_settings_window_linger = "off";
bool g_settings_launch_animation = true;
bool g_settings_traditional = false;
// 发现新版本时由后台自动下载安装包并校验。出厂关闭：自动下载会占带宽和磁盘，
// 属于要用户主动打开的行为。
bool g_auto_download_update = false;
std::string g_theme_mode = "system";
std::string g_theme_settings = "follow";
std::string g_theme_cand = "follow";
std::string g_theme_ftb = "follow";
std::string g_theme_menu = "follow";
std::string g_theme_emoji = "follow";
std::string g_theme_screen_keyboard = "follow";
std::string g_theme_handwriting = "follow";
std::string g_theme_voice = "follow";
// LoadImeConfig rewrites g_voice_input from the IPC worker thread while the voice control thread and the low-level
// keyboard hook read it, so every access goes through this process-local lock. Unlike ConfigFileLock it is never held
// across file I/O or IPC: a hook that blocks on a cross-process wait would stall typing system-wide.
std::shared_mutex g_voice_input_mutex;
VoiceInputConfig g_voice_input; // guarded by g_voice_input_mutex
} // namespace ime_config_detail

namespace
{
bool g_persist_asr_token_slot = false;
bool g_persist_polish_token_slot = false;
} // namespace

namespace ime_config_detail
{
AiAssistantConfig g_ai_assistant;
TencentTmtConfig g_tencent_tmt;
AliyunMtConfig g_aliyun_mt;
CustomTranslationConfig g_custom_translation;
NiuTransConfig g_niutrans;
BilibiliTranslateConfig g_bilibili_translate;
std::string g_translation_provider = "tencent";
std::string g_translation_english_target_language = "zh";
std::string g_translation_english_provider = "tencent";
bool g_translation_english_provider_explicit = false;
std::mutex g_network_proxy_mutex;
NetworkProxyConfig g_network_proxy;
FrequencyAdjustmentConfig g_frequency_adjustment;
std::filesystem::path g_config_path;
} // namespace ime_config_detail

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

std::optional<ConfigFileIdentity> g_config_last_identity;
std::optional<uint64_t> g_config_last_content_hash;
ConfigChangeNotification g_config_change_notification;
std::mutex g_config_reload_mutex;
std::mutex g_config_state_mutex;
constexpr auto kConfigHashCheckInterval = std::chrono::seconds(30);
std::chrono::steady_clock::time_point g_next_config_hash_check;
#ifdef MSIME_CONFIG_TEST_HOOKS
std::atomic<uint64_t> g_config_hash_reads{0};
std::atomic<uint64_t> g_config_load_reads{0};
#endif
// ai_providers.json 的修改时间。服务商注册表不在 config.toml 里，只看 config.toml 的修改时间会漏掉它的变化。
std::optional<std::filesystem::file_time_type> g_provider_store_last_write_time;
bool g_provider_store_seen = false;
} // namespace

namespace ime_config_detail
{
VoiceInputConfig SnapshotVoiceInput()
{
    std::shared_lock<std::shared_mutex> lock(g_voice_input_mutex);
    return g_voice_input;
}
} // namespace ime_config_detail

namespace
{
void PublishVoiceInput(VoiceInputConfig voice)
{
    std::unique_lock<std::shared_mutex> lock(g_voice_input_mutex);
    g_voice_input = std::move(voice);
}
} // namespace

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

bool IsValidSettingsWindowLinger(const std::string &linger)
{
    return linger == "off" || linger == "1m" || linger == "5m" || linger == "10m" || linger == "30m" ||
           linger == "60m" || linger == "forever";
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
    std::lock_guard lock(g_config_state_mutex);
    g_config_change_notification.Watch(g_config_path);
    g_config_last_identity = identity_before_read;
    if (identity_before_read)
        g_config_last_content_hash = HashText(text);
    else
        g_config_last_content_hash.reset();
    g_next_config_hash_check = std::chrono::steady_clock::now() + kConfigHashCheckInterval;
}
} // namespace

namespace ime_config_detail
{
uint64_t HashFileContents(const std::filesystem::path &path)
{
    // ReadFileText 在文件缺失时返回空串。
    return HashText(ReadFileText(path));
}

void RememberConfigWriteTime(const std::string &written_text)
{
    // 写入方刚把 written_text 原子替换进去，直接用它算摘要，不必再整读一遍文件。
    // 替换后到这里之间若有外部写入，身份会对上新文件而摘要对不上，由 30 秒的摘要复核捡回。
    RememberConfigSnapshot(ReadConfigFileIdentity(g_config_path), written_text);
}

void RememberProviderStoreWriteTime()
{
    std::error_code error;
    const auto write_time = std::filesystem::last_write_time(AiAssistant::ProviderStore::StorePath(), error);
    std::lock_guard lock(g_config_state_mutex);
    g_provider_store_last_write_time = error ? std::nullopt : std::optional(write_time);
    g_provider_store_seen = true;
}

#ifdef MSIME_CONFIG_TEST_HOOKS
void SimulateMissedConfigNotificationForTesting()
{
    std::lock_guard lock(g_config_state_mutex);
    g_config_change_notification.Stop();
    g_config_last_identity = ReadConfigFileIdentity(g_config_path);
    g_next_config_hash_check = {};
}

uint64_t ConfigHashReadsForTesting()
{
    return g_config_hash_reads.load();
}

uint64_t ConfigLoadReadsForTesting()
{
    return g_config_load_reads.load();
}
#endif
} // namespace ime_config_detail

namespace
{
bool LoadImeConfig()
{
    ConfigFileLock lock;
    if (!lock)
        return false;
    std::optional<ConfigFileIdentity> identity_before_read;
    std::string text;
    try
    {
        // Read via the wide path and parse the text. toml::parse_file(g_config_path.string()) would run the
        // path through the ANSI code page; on a non-ASCII (e.g. Chinese) config path that corrupts it, and on
        // a code page that cannot represent the characters path::string() throws, crashing the process.
        // 先取文件身份再读内容，理由见 RememberConfigSnapshot。
        identity_before_read = ReadConfigFileIdentity(g_config_path);
        std::ifstream input(g_config_path, std::ios::binary);
        if (!input)
            return false;
        text.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
#ifdef MSIME_CONFIG_TEST_HOOKS
        g_config_load_reads.fetch_add(1);
#endif
        auto tbl = toml::parse(text);
        RevealStoredCredentials(tbl);

        const int page_size = tbl["appearance"]["page_size"].value_or(6);
        g_candidate_page_size = page_size >= 3 && page_size <= 9 ? page_size : 6;
        g_candidate_font = tbl["appearance"]["font"].value_or(std::string("Noto Sans SC"));
        if (g_candidate_font.empty())
            g_candidate_font = "Noto Sans SC";
        g_candidate_english_font = tbl["appearance"]["english_font"].value_or(std::string("Segoe UI"));
        if (g_candidate_english_font.empty())
            g_candidate_english_font = "Segoe UI";
        g_candidate_default_font = tbl["appearance"]["default_font"].value_or(std::string("Microsoft YaHei"));
        if (g_candidate_default_font.empty())
            g_candidate_default_font = "Microsoft YaHei";
        // Absence means an old profile; an explicit empty array means system fallback only.
        g_candidate_fallback_fonts = {g_candidate_font, g_candidate_default_font};
        if (const auto *fonts = tbl["appearance"]["fallback_fonts"].as_array())
        {
            g_candidate_fallback_fonts.clear();
            for (const auto &node : *fonts)
            {
                if (auto font = node.value<std::string>();
                    font && !font->empty() && font->size() <= 256 &&
                    !std::any_of(font->begin(), font->end(), [](unsigned char ch) { return ch < 32 || ch == 127; }) &&
                    std::find(g_candidate_fallback_fonts.begin(), g_candidate_fallback_fonts.end(), *font) ==
                        g_candidate_fallback_fonts.end())
                {
                    g_candidate_fallback_fonts.push_back(*font);
                    if (g_candidate_fallback_fonts.size() == 32)
                        break;
                }
            }
        }
        {
            const int font_size = tbl["appearance"]["font_size"].value_or(16);
            g_candidate_font_size =
                font_size >= kCandidateFontSizeMin && font_size <= kCandidateFontSizeMax ? font_size : 16;
        }
        {
            const int font_size =
                tbl["appearance"]["candidate_window_preedit_font_size"].value_or(g_candidate_font_size);
            g_candidate_window_preedit_font_size =
                font_size >= kCandidateFontSizeMin && font_size <= kCandidateFontSizeMax ? font_size
                                                                                         : g_candidate_font_size;
        }
        {
            const std::string font = tbl["appearance"]["translation_font"].value_or(std::string());
            g_candidate_translation_font = font.size() <= 64 ? font : std::string();
            const int font_size = tbl["appearance"]["translation_font_size"].value_or(0);
            g_candidate_translation_font_size =
                font_size >= kCandidateTranslationFontSizeMin && font_size <= kCandidateFontSizeMax ? font_size : 0;
        }
        {
            const std::string color = tbl["appearance"]["cand_text_color"].value_or(std::string("auto"));
            g_candidate_text_color = color.empty() ? "auto" : color;
            const std::string first_color =
                tbl["appearance"]["first_candidate_text_color"].value_or(std::string("auto"));
            g_first_candidate_text_color = first_color.empty() ? "auto" : first_color;
            g_first_candidate_background = tbl["appearance"]["first_candidate_background"].value_or(true);
        }
        g_session_backend = tbl["input"]["session_backend"].value_or(std::string("legacy"));
        g_input_scheme = ParseScheme(tbl["input"]["schema"].value_or(std::string("shuangpin")));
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
                target != g_language_switch_target.load(std::memory_order_relaxed) || configured_mode != g_input_mode)
                g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
            g_input_mode = configured_mode;
            g_configured_input_mode_japanese.store(configured_mode == "japanese", std::memory_order_relaxed);
            g_language_switch_target.store(target, std::memory_order_relaxed);
        }
        {
            const std::string schema = tbl["input"]["japanese_schema"].value_or(std::string("romaji"));
            g_japanese_kana_layout.store(schema == "jis_kana");
            g_japanese_edit_by_kana.store(tbl["input"]["japanese_edit_by_kana"].value_or(true));
            g_japanese_comma_period_paging.store(tbl["input"]["japanese_comma_period_paging"].value_or(false));
            g_japanese_bracket_candidates.store(tbl["input"]["japanese_bracket_candidates"].value_or(false));
            g_japanese_inline_style.store(
                japanese::ParsePreeditStyle(tbl["input"]["japanese_inline_style"].value_or(std::string("kana"))));
            g_japanese_candidate_style.store(
                japanese::ParsePreeditStyle(tbl["input"]["japanese_candidate_style"].value_or(std::string("kana"))));
        }
        const std::string character_set = tbl["input"]["character_set"].value_or(std::string("simplified"));
        g_character_set = character_set == "traditional" ? "traditional" : "simplified";
        {
            const std::string mode = tbl["input"]["default_ime_mode"].value_or(std::string("chinese"));
            g_default_ime_mode = mode == "english" ? "english" : "chinese";
        }
        {
            const std::string scope = tbl["input"]["ime_mode_scope"].value_or(std::string("app"));
            g_ime_mode_scope = scope == "global" ? "global" : "app";
        }
        {
            // 自定义方案每次加载配置都重读文件；文件删了或写错就回落小鹤，而不是带着半张表输入。
            const std::string schema = tbl["input"]["shuangpin_schema"].value_or(std::string("xiaohe"));
            g_shuangpin_schema = LoadShuangpinSchema(schema) ? schema : "xiaohe";
        }
        {
            // 不认识的码表版本（手改写错、或更新的版本加的）按 86 五笔读，不带着一张不存在的表输入。
            const std::string schema = tbl["input"]["wubi_schema"].value_or(std::string("wubi86"));
            g_wubi_schema = metasequoia::wubi_profile_from_name(schema) ? schema : "wubi86";
        }
        g_wubi_mixed_pinyin = tbl["input"]["wubi_mixed_pinyin"].value_or(false);
        g_wubi_code_hint = tbl["input"]["wubi_code_hint"].value_or(false);
        g_escape_keeps_selected_word = tbl["input"]["escape_keeps_selected_word"].value_or(false);
        g_enter_learns_english_word = tbl["input"]["enter_learns_english_word"].value_or(true);
        g_english_commit_with_space = tbl["input"]["english_commit_with_space"].value_or(true);
        g_chinese_ascii_spacing = tbl["input"]["chinese_ascii_spacing"].value_or(false);
        g_chinese_ascii_spacing_within_word = tbl["input"]["chinese_ascii_spacing_within_word"].value_or(false);
        g_second_third_semicolon_quote = tbl["input"]["second_third_semicolon_quote"].value_or(false);
        g_second_third_shift = tbl["input"]["second_third_shift"].value_or(false);
        g_second_third_ctrl = tbl["input"]["second_third_ctrl"].value_or(false);
        g_quanpin_quote_selects_third = tbl["input"]["quanpin_quote_selects_third"].value_or(false);
        const std::string z_mode = tbl["input"]["wubi_z_mode"].value_or(std::string("off"));
        g_wubi_z_mode = z_mode == "wildcard" ? "wildcard" : "off";
        g_wubi_four_code_auto_commit = tbl["input"]["wubi_four_code_auto_commit"].value_or(true);
        g_wubi_fifth_code_top_commit = tbl["input"]["wubi_fifth_code_top_commit"].value_or(true);
        g_shuangpin_preedit_mode = tbl["input"]["shuangpin_preedit_mode"].value_or(std::string("quanpin"));
        g_shuangpin_helpcode_enabled = tbl["helpcode"]["shuangpin_helpcode"].value_or(true);
        g_shuangpin_helpcode_direct = tbl["helpcode"]["shuangpin_helpcode_direct"].value_or(true);
        g_shuangpin_helpcode_trigger_backtick = tbl["helpcode"]["shuangpin_helpcode_trigger_backtick"].value_or(false);
        g_shuangpin_helpcode_trigger_semicolon = tbl["helpcode"]["shuangpin_helpcode_trigger_semicolon"].value_or(true);
        g_shuangpin_helpcode_trigger_uppercase =
            tbl["helpcode"]["shuangpin_helpcode_trigger_uppercase"].value_or(false);
        // 三个都关是合法状态（句中辅助码把最后一个键拿走了），不补默认：补出来的键可能正被句中辅助码占着。
        g_shuangpin_mid_sentence_helpcode_enabled = tbl["helpcode"]["shuangpin_mid_sentence_helpcode"].value_or(false);
        g_shuangpin_mid_sentence_helpcode_backtick =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode_backtick"].value_or(true);
        g_shuangpin_mid_sentence_helpcode_semicolon =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode_semicolon"].value_or(false);
        g_shuangpin_mid_sentence_helpcode_uppercase =
            tbl["helpcode"]["shuangpin_mid_sentence_helpcode_uppercase"].value_or(false);
        g_shuangpin_direct_helpcode_enabled = tbl["helpcode"]["shuangpin_direct_helpcode"].value_or(false);
        g_shuangpin_direct_helpcode_slash = tbl["helpcode"]["shuangpin_direct_helpcode_slash"].value_or(true);
        g_shuangpin_direct_helpcode_uppercase = tbl["helpcode"]["shuangpin_direct_helpcode_uppercase"].value_or(false);
        g_shuangpin_direct_helpcode_end_trigger =
            tbl["helpcode"]["shuangpin_direct_helpcode_end_trigger"].value_or(false);
        // 至少留一个（设置页取消不掉最后一个）；手改成两个都关时按默认的 / 生效，不改写配置文件。
        if (!g_shuangpin_direct_helpcode_slash && !g_shuangpin_direct_helpcode_uppercase)
        {
            g_shuangpin_direct_helpcode_slash = true;
        }
        // 两者互斥（设置页开一个会关另一个）。互斥之前存下的配置可能两个都开着，那时实际生效的本来就是
        // 直接辅助码；这里只在内存里把句中辅助码视为关闭，让设置页显示与行为一致，不改写用户的配置文件。
        if (g_shuangpin_direct_helpcode_enabled)
        {
            g_shuangpin_mid_sentence_helpcode_enabled = false;
        }
        g_quanpin_helpcode_enabled = tbl["helpcode"]["quanpin_helpcode"].value_or(true);
        g_paging_helpcode_minus_equal = tbl["helpcode"]["paging_helpcode_minus_equal"].value_or(false);
        g_paging_helpcode_comma_period = tbl["helpcode"]["paging_helpcode_comma_period"].value_or(false);
        g_paging_helpcode_brackets = tbl["helpcode"]["paging_helpcode_brackets"].value_or(false);
        g_paging_helpcode_tab = tbl["helpcode"]["paging_helpcode_tab"].value_or(false);
        g_paging_helpcode_page_up_down = tbl["helpcode"]["paging_helpcode_page_up_down"].value_or(false);
        const std::string shuangpin_helpcode_schema =
            tbl["helpcode"]["shuangpin_helpcode_schema"].value_or(std::string("lantian"));
        g_shuangpin_helpcode_schema =
            IsHelpcodeSchemaAvailable(shuangpin_helpcode_schema) ? shuangpin_helpcode_schema : "lantian";
        const std::string quanpin_helpcode_schema =
            tbl["helpcode"]["quanpin_helpcode_schema"].value_or(std::string("lantian"));
        g_quanpin_helpcode_schema =
            IsHelpcodeSchemaAvailable(quanpin_helpcode_schema) ? quanpin_helpcode_schema : "lantian";
        g_show_shuangpin_helpcode_in_candidate_window =
            tbl["helpcode"]["show_sp_helpcode_in_candidate_window"].value_or(true);
        g_show_quanpin_helpcode_in_candidate_window =
            tbl["helpcode"]["show_qp_helpcode_in_candidate_window"].value_or(true);
        g_quanpin_autocorrect_transposition = tbl["quanpin"]["autocorrect_transposition"].value_or(false);
        g_quanpin_autocorrect_neighbor = tbl["quanpin"]["autocorrect_neighbor"].value_or(false);
        g_quanpin_autocorrect_deletion = tbl["quanpin"]["autocorrect_deletion"].value_or(false);
        g_quanpin_autocorrect_insertion = tbl["quanpin"]["autocorrect_insertion"].value_or(false);
        g_quanpin_autocorrect_marker = tbl["quanpin"]["autocorrect_marker"].value_or(true);
        g_fuzzy_pinyin_enabled = tbl["input"]["fuzzy_pinyin"].value_or(false);
        g_fuzzy_seeded = tbl["input"]["fuzzy_seeded"].value_or(false);
        g_fuzzy_pinyin_hint = tbl["input"]["fuzzy_pinyin_hint"].value_or(true);
        g_fuzzy_pinyin_rules = 0;
        for (const auto &entry : kFuzzyPinyinRuleKeys)
        {
            if (tbl["input"][entry.key].value_or(false))
                g_fuzzy_pinyin_rules |= static_cast<std::uint32_t>(entry.rule);
        }
        g_floating_toolbar_enabled = tbl["general"]["floating_toolbar"].value_or(true);
        g_caret_state_indicator_enabled = tbl["general"]["caret_state_indicator"].value_or(false);
        g_caret_state_indicator_on_focus = tbl["general"]["caret_state_indicator_on_focus"].value_or(false);
        g_caret_state_indicator_position = tbl["general"]["caret_state_indicator_position"].value_or(
            std::string(FanyImeUi::kDefaultCaretStatePosition));
        if (!FanyImeUi::IsValidCaretStatePosition(g_caret_state_indicator_position))
            g_caret_state_indicator_position = FanyImeUi::kDefaultCaretStatePosition;
        // Read the old candidate-only key as a migration fallback. New writes
        // use the unified key.
        g_diagnostic_log_enabled.store(tbl["general"]["diagnostic_log"].value_or(
                                           tbl["general"]["candidate_window_diagnostic_log"].value_or(false)),
                                       std::memory_order_relaxed);
        g_tsf_diagnostic_log_enabled.store(tbl["general"]["tsf_diagnostic_log"].value_or(false),
                                           std::memory_order_relaxed);
        g_statistics_enabled.store(tbl["statistics"]["enabled"].value_or(false), std::memory_order_relaxed);
        {
            // 读侧对缺键与非法值一律回落 forever：一个手写坏值不能让自动清理误删数据。
            const std::string retention = tbl["statistics"]["retention"].value_or(std::string("forever"));
            MsimeStats::Retention parsed = MsimeStats::Retention::Forever;
            g_statistics_retention = MsimeStats::ParseRetention(retention, parsed) ? retention : "forever";
        }
        g_floating_toolbar_items.fullwidth = tbl["general"]["floating_toolbar_fullwidth"].value_or(true);
        g_floating_toolbar_items.punctuation = tbl["general"]["floating_toolbar_punctuation"].value_or(true);
        g_floating_toolbar_items.character_set = tbl["general"]["floating_toolbar_character_set"].value_or(true);
        g_floating_toolbar_items.emoji = tbl["general"]["floating_toolbar_emoji"].value_or(true);
        g_floating_toolbar_items.screen_keyboard = tbl["general"]["floating_toolbar_screen_keyboard"].value_or(false);
        g_floating_toolbar_items.handwriting = tbl["general"]["floating_toolbar_handwriting"].value_or(false);
        g_floating_toolbar_items.settings = tbl["general"]["floating_toolbar_settings"].value_or(true);
        {
            const double scale = tbl["general"]["floating_toolbar_scale"].value_or(1.0);
            g_floating_toolbar_scale =
                scale >= kFloatingToolbarScaleMin && scale <= kFloatingToolbarScaleMax ? scale : 1.0;
            const int font_size =
                tbl["general"]["floating_toolbar_font_size"].value_or(kFloatingToolbarFontSizeDefault);
            g_floating_toolbar_font_size =
                font_size >= kFloatingToolbarFontSizeMin && font_size <= kFloatingToolbarFontSizeMax
                    ? font_size
                    : kFloatingToolbarFontSizeDefault;
            g_floating_toolbar_auto_hide = tbl["general"]["floating_toolbar_auto_hide"].value_or(false);
            const int auto_hide_delay =
                tbl["general"]["floating_toolbar_auto_hide_delay"].value_or(kFloatingToolbarAutoHideDelayDefault);
            g_floating_toolbar_auto_hide_delay = auto_hide_delay >= kFloatingToolbarAutoHideDelayMin &&
                                                         auto_hide_delay <= kFloatingToolbarAutoHideDelayMax
                                                     ? auto_hide_delay
                                                     : kFloatingToolbarAutoHideDelayDefault;
            g_floating_toolbar_shadow = tbl["general"]["floating_toolbar_shadow"].value_or(true);
            // [x, y] in screen pixels; anything else (the shipped [] included) means
            // "no recorded position" and the toolbar starts in the default corner.
            g_floating_toolbar_position_valid = false;
            if (const toml::array *position = tbl["general"]["floating_toolbar_position"].as_array();
                position && position->size() == 2)
            {
                const std::optional<int> x = (*position)[0].value<int>();
                const std::optional<int> y = (*position)[1].value<int>();
                if (x && y && (*position)[0].is_integer() && (*position)[1].is_integer())
                {
                    g_floating_toolbar_position_valid = true;
                    g_floating_toolbar_position_x = *x;
                    g_floating_toolbar_position_y = *y;
                }
            }
        }
        g_english_candidates_enabled = tbl["general"]["cn_en_mixed_input"].value_or(false);
        g_candidate_translations_enabled = tbl["general"]["candidate_translations"].value_or(false);
        // 拆开之前一个开关管中英两边：没有新键的配置跟着旧开关走。
        g_english_candidate_translations_enabled.store(
            tbl["general"]["english_candidate_translations"].value_or(g_candidate_translations_enabled),
            std::memory_order_relaxed);
        g_candidate_translation_show_pos.store(tbl["general"]["candidate_translation_show_pos"].value_or(true),
                                               std::memory_order_relaxed);
        g_candidate_translation_single_sense.store(tbl["general"]["candidate_translation_single_sense"].value_or(false),
                                                   std::memory_order_relaxed);
        // 英文候选的译文显示另有一套；没有新键的配置跟着中文候选那边的走。
        g_english_candidate_translation_show_pos.store(
            tbl["general"]["english_candidate_translation_show_pos"].value_or(
                g_candidate_translation_show_pos.load(std::memory_order_relaxed)),
            std::memory_order_relaxed);
        g_english_candidate_translation_single_sense.store(
            tbl["general"]["english_candidate_translation_single_sense"].value_or(
                g_candidate_translation_single_sense.load(std::memory_order_relaxed)),
            std::memory_order_relaxed);
        g_candidate_translation_phonetics.store(tbl["general"]["candidate_translation_phonetics"].value_or(false),
                                                std::memory_order_relaxed);
        // 原来的 input.english_candidate_detail（高亮候选下方的音标与释义）拆成了这个开关和英文候选翻译。
        g_english_candidate_phonetics.store(tbl["general"]["english_candidate_phonetics"].value_or(
                                                tbl["input"]["english_candidate_detail"].value_or(false)),
                                            std::memory_order_relaxed);
        {
            const int min_chars =
                tbl["general"]["cn_en_mixed_input_min_chars"].value_or(kEnglishMixedInputMinCharsDefault);
            g_english_mixed_input_min_chars =
                min_chars >= kEnglishMixedInputMinCharsMin && min_chars <= kEnglishMixedInputMinCharsMax
                    ? min_chars
                    : kEnglishMixedInputMinCharsDefault;
        }
        {
            const int count =
                tbl["general"]["cn_en_mixed_input_first_page_count"].value_or(kEnglishMixedInputFirstPageCountDefault);
            g_english_mixed_input_first_page_count =
                count >= kEnglishMixedInputFirstPageCountMin && count <= kEnglishMixedInputFirstPageCountMax
                    ? count
                    : kEnglishMixedInputFirstPageCountDefault;
        }
        g_cloud_candidates_enabled = tbl["general"]["cloud_candidates"].value_or(true);
        g_assoc_sentence_wordlattice = tbl["association"]["sentence_wordlattice"].value_or(false);
        g_assoc_sentence_google = tbl["association"]["sentence_google"].value_or(true);
        g_assoc_sentence_neural_desktop = tbl["association"]["sentence_neural_desktop"].value_or(false);
        g_assoc_sentence_neural_keyboard = tbl["association"]["sentence_neural_keyboard"].value_or(true);
        g_assoc_context_candidate_rerank = tbl["association"]["context_candidate_rerank"].value_or(false);
        g_assoc_prefix_completion = tbl["association"]["prefix_completion"].value_or(true);
        {
            const auto chars = tbl["association"]["prefix_completion_min_chars"].value_or(
                static_cast<std::int64_t>(metasequoia::kPrefixCompletionDefaultMinimumChars));
            g_assoc_prefix_completion_min_chars =
                chars >= static_cast<std::int64_t>(metasequoia::kPrefixCompletionMinimumCharsLowest) &&
                        chars <= static_cast<std::int64_t>(metasequoia::kPrefixCompletionMinimumCharsHighest)
                    ? static_cast<std::size_t>(chars)
                    : metasequoia::kPrefixCompletionDefaultMinimumChars;
        }
        g_assoc_sentence_show_next_on_duplicate = tbl["association"]["sentence_show_next_on_duplicate"].value_or(false);
        g_assoc_sentence_collocation_enabled = tbl["association"]["sentence_collocation_enabled"].value_or(false);
        g_assoc_sentence_collocation_model = tbl["association"]["sentence_collocation_model"].value_or(std::string());
        g_assoc_sentence_collocation_weight = tbl["association"]["sentence_collocation_weight"].value_or(1.0);
        g_assoc_sentence_collocation_max_length = tbl["association"]["sentence_collocation_max_length"].value_or(6);
        g_assoc_sentence_collocation_min_length = tbl["association"]["sentence_collocation_min_length"].value_or(2);
        g_assoc_sentence_collocation_penalty = tbl["association"]["sentence_collocation_penalty"].value_or(-14.0);
        g_assoc_sentence_collocation_non_penalty =
            tbl["association"]["sentence_collocation_non_penalty"].value_or(-6.0);
        g_assoc_sentence_collocation_weak_penalty =
            tbl["association"]["sentence_collocation_weak_penalty"].value_or(-100.0);
        g_assoc_sentence_collocation_rear_penalty =
            tbl["association"]["sentence_collocation_rear_penalty"].value_or(-18.0);
        g_assoc_sentence_source_badge = tbl["association"]["sentence_source_badge"].value_or(false);
        g_emoji_mixed_input_enabled = tbl["general"]["emoji_mixed_input"].value_or(false);
        g_kaomoji_mixed_input_enabled = tbl["general"]["kaomoji_mixed_input"].value_or(false);
        g_symbol_mixed_input_enabled = tbl["general"]["symbol_mixed_input"].value_or(false);
        // 改名前的 unicode_mode 作迁移兜底；升级合并已把它搬到新键，新写入只用新键。
        g_radical_mode_enabled = tbl["utility"]["radical_mode"].value_or(tbl["utility"]["unicode_mode"].value_or(true));
        g_quick_phrase_candidates_enabled = tbl["utility"]["quick_phrase_candidates"].value_or(false);
        g_quick_phrase_frequency_enabled = tbl["utility"]["quick_phrase_frequency"].value_or(true);
        g_mixed_candidates_enabled = tbl["utility"]["mixed_candidates"].value_or(true);
        g_date_time_candidates_enabled = tbl["utility"]["date_time_candidates"].value_or(false);
        g_date_time_menu_enabled = tbl["utility"]["date_time_menu"].value_or(true);
        const auto date_time_format = [&tbl](const char *key) {
            std::string pattern = tbl["utility"][key].value_or(std::string());
            const bool usable = metasequoia::local_modes::check_date_time_format(pattern) ==
                                metasequoia::local_modes::DateTimeFormatError::None;
            return usable ? pattern : std::string();
        };
        {
            std::string date_format = date_time_format("date_time_date_format");
            std::string time_format = date_time_format("date_time_time_format");
            std::lock_guard<std::mutex> format_lock(g_date_time_format_mutex);
            g_date_time_date_format = std::move(date_format);
            g_date_time_time_format = std::move(time_format);
        }
        g_date_time_mode_enabled = tbl["utility"]["date_time_mode"].value_or(true);
        g_emoji_mode_enabled = tbl["utility"]["emoji_mode"].value_or(false);
        g_kaomoji_mode_enabled = tbl["utility"]["kaomoji_mode"].value_or(false);
        g_symbol_mode_enabled = tbl["utility"]["symbol_mode"].value_or(true);
        g_jianpin_mode_enabled = tbl["utility"]["jianpin_mode"].value_or(true);
        g_y_mode_enabled = tbl["utility"]["y_mode"].value_or(true);
        g_r_mode_enabled = tbl["utility"]["r_mode"].value_or(true);
        g_v_mode_enabled = tbl["utility"]["v_mode"].value_or(true);
        {
            const bool previous_clipboard_history = g_clipboard_history_enabled;
            static bool clipboard_history_loaded = false;
            g_clipboard_history_enabled = TomlFlexibleBool(tbl["utility"]["clipboard_history"], false);
            if (!g_clipboard_history_enabled && (previous_clipboard_history || !clipboard_history_loaded))
                ClipboardHistory::Clear();
            clipboard_history_loaded = true;
            ClipboardMonitor::Sync(g_clipboard_history_enabled);
        }
        g_language_bar_enabled = tbl["language_bar"]["enabled"].value_or(true);
        g_language_bar_show_ime_mode = tbl["language_bar"]["show_ime_mode"].value_or(true);
        g_language_bar_show_double_single_byte = tbl["language_bar"]["show_double_single_byte"].value_or(true);
        g_language_bar_show_punctuation = tbl["language_bar"]["show_punctuation"].value_or(true);
        g_dr_dict_enabled.store(tbl["dr_dict"]["enabled"].value_or(false), std::memory_order_relaxed);
        g_dr_dict_lookup_candidate_hotkey.store(tbl["dr_dict"]["lookup_candidate_ctrl_shift_enter"].value_or(false),
                                                std::memory_order_relaxed);
        g_dr_dict_lookup_preedit_hotkey.store(tbl["dr_dict"]["lookup_preedit_ctrl_alt_enter"].value_or(false),
                                              std::memory_order_relaxed);
        g_dr_dict_english_popup.store(tbl["dr_dict"]["english_popup"].value_or(true), std::memory_order_relaxed);
        const auto legacy_paging_mode = tbl["general"]["paging_mode"].value<std::string>();
        g_paging_minus_equal_enabled =
            tbl["general"]["paging_minus_equal"].value_or(!legacy_paging_mode || *legacy_paging_mode == "-/=");
        g_paging_comma_period_enabled =
            tbl["general"]["paging_comma_period"].value_or(legacy_paging_mode && *legacy_paging_mode == ",/.");
        g_paging_brackets_enabled = tbl["general"]["paging_brackets"].value_or(false);
        g_paging_tab_enabled =
            tbl["general"]["paging_tab"].value_or(legacy_paging_mode && *legacy_paging_mode == "Shift+Tab/Tab");
        g_paging_page_up_down_enabled = tbl["general"]["paging_page_up_down"].value_or(true);
        g_paging_mouse_wheel_enabled = tbl["general"]["paging_mouse_wheel"].value_or(false);
        g_candidate_arrow_navigation_enabled = tbl["general"]["candidate_arrow_navigation"].value_or(true);
        g_candidate_horizontal_arrow_navigation_enabled =
            tbl["general"]["candidate_horizontal_arrow_navigation"].value_or(false);
        g_word_to_character_enabled = tbl["input"]["word_to_character"].value_or(false);
        g_word_to_character_keys = tbl["input"]["word_to_character_keys"].value_or(std::string("brackets"));
        if (g_word_to_character_keys != "minus_equal")
            g_word_to_character_keys = "brackets";
        if ((g_word_to_character_keys == "brackets" ? g_paging_brackets_enabled : g_paging_minus_equal_enabled) &&
            g_word_to_character_enabled)
        {
            g_word_to_character_enabled = false;
        }
        g_smart_punctuation_enabled = tbl["input"]["smart_punctuation"].value_or(false);
        g_smart_punctuation_space_convert_enabled = tbl["input"]["smart_punctuation_space_convert"].value_or(false);
        g_smart_punctuation_direct_digit_enabled = tbl["input"]["smart_punctuation_direct_digit"].value_or(false);
        g_smart_punctuation_direct_letter_enabled = tbl["input"]["smart_punctuation_direct_letter"].value_or(false);
        g_smart_punctuation_repeat_to_chinese_enabled =
            tbl["input"]["smart_punctuation_repeat_to_chinese"].value_or(false);
        g_paired_punctuation_enabled = tbl["input"]["paired_punctuation"].value_or(true);
        g_fullwidth_follows_language = tbl["input"]["fullwidth_follows_language"].value_or(false);
        g_chinese_fullwidth = tbl["input"]["fullwidth_chinese"].value_or(false);
        g_japanese_fullwidth = tbl["input"]["fullwidth_japanese"].value_or(false);
        g_discard_spelling_on_blur_enabled = tbl["input"]["discard_spelling_on_blur"].value_or(false);
        g_enumeration_comma_backslash_enabled = tbl["input"]["enumeration_comma_backslash"].value_or(true);
        g_enumeration_comma_slash_enabled = tbl["input"]["enumeration_comma_slash"].value_or(true);
        // 至少留一个出顿号的键：手改成两个都关时按默认处理。
        if (!g_enumeration_comma_backslash_enabled && !g_enumeration_comma_slash_enabled)
        {
            g_enumeration_comma_backslash_enabled = true;
            g_enumeration_comma_slash_enabled = true;
        }
        {
            const std::string punctuation_lock = tbl["input"]["punctuation_lock"].value_or(std::string("follow"));
            g_punctuation_lock =
                punctuation_lock == "chinese" || punctuation_lock == "english" ? punctuation_lock : "follow";
        }
        {
            // Prefer explicit bool keys; fall back to legacy switch_language array.
            const auto legacy = tbl["keybindings"]["switch_language"].as_array();
            bool legacy_shift = true;
            bool legacy_ctrl_alt_space = true;
            if (legacy)
            {
                legacy_shift = false;
                legacy_ctrl_alt_space = false;
                for (const auto &item : *legacy)
                {
                    const auto value = item.value<std::string>();
                    if (!value)
                        continue;
                    if (*value == "Shift")
                        legacy_shift = true;
                    else if (*value == "Ctrl+Alt+Space" || *value == "Ctrl+Space")
                        legacy_ctrl_alt_space = true;
                }
            }
            g_switch_language_shift_enabled = tbl["keybindings"]["switch_language_shift"].value_or(legacy_shift);
            g_switch_language_ctrl_enabled = tbl["keybindings"]["switch_language_ctrl"].value_or(false);
            g_switch_language_ctrl_alt_space_enabled =
                tbl["keybindings"]["switch_language_ctrl_alt_space"].value_or(legacy_ctrl_alt_space);
            g_japanese_shortcut_enabled = tbl["keybindings"]["toggle_japanese_ctrl_shift_r"].value_or(false);
            g_character_set_shortcut_enabled = tbl["keybindings"]["toggle_character_set_ctrl_shift_f"].value_or(true);
            g_commit_pinyin_shift_enter_enabled = tbl["keybindings"]["commit_pinyin_shift_enter"].value_or(true);
            for (std::size_t i = 0; i < g_input_state_shortcuts.size(); ++i)
            {
                const auto &definition = FanyImeInputStateShortcuts::Definitions[i];
                const auto value = tbl["keybindings"][definition.key];
                g_input_state_shortcuts[i] = value ? value.value_or(std::string(FanyImeKeyChord::InvalidValue))
                                                   : std::string(definition.defaultBinding);
            }
        }
        {
            const auto valid_mode = [](const std::string &mode) {
                return mode == "disabled" || mode == "pin" || mode == "halve" || mode == "linear" || mode == "promote";
            };
            const std::string mode = tbl["frequency_adjustment"]["mode"].value_or(std::string("promote"));
            g_frequency_adjustment.mode = valid_mode(mode) ? mode : "promote";
            const std::string wubi_mode = tbl["frequency_adjustment"]["wubi_mode"].value_or(std::string("disabled"));
            g_frequency_adjustment.wubi_mode = valid_mode(wubi_mode) ? wubi_mode : "disabled";
            const auto japanese_mode = tbl["frequency_adjustment"]["japanese_mode"].value_or(std::string("promote"));
            g_frequency_adjustment.japanese_mode = valid_mode(japanese_mode) ? japanese_mode : "promote";
            const int trigger = tbl["frequency_adjustment"]["trigger_count"].value_or(1);
            const int step = tbl["frequency_adjustment"]["linear_step"].value_or(1);
            g_frequency_adjustment.trigger_count = trigger >= 1 && trigger <= 10 ? trigger : 1;
            g_frequency_adjustment.linear_step = step >= 1 && step <= 10 ? step : 1;
        }
        const std::string layout = tbl["appearance"]["candidate_window_layout"].value_or(std::string("vertical"));
        g_candidate_window_layout = layout == "horizontal" ? "horizontal" : "vertical";
        g_candidate_window_follow_cursor = tbl["appearance"]["candidate_window_follow_cursor"].value_or(true);
        g_candidate_window_fit_content = tbl["appearance"]["candidate_window_fit_content"].value_or(false);
        g_candidate_window_single_line = tbl["appearance"]["candidate_window_single_line"].value_or(false);
        g_candidate_window_fixed_width = tbl["appearance"]["candidate_window_fixed_width"].value_or(false);
        {
            const double ratio = tbl["appearance"]["candidate_window_fixed_width_ratio"].value_or(
                kCandidateWindowFixedWidthRatioDefault);
            g_candidate_window_fixed_width_ratio =
                ratio >= kCandidateWindowFixedWidthRatioMin && ratio <= kCandidateWindowFixedWidthRatioMax
                    ? ratio
                    : kCandidateWindowFixedWidthRatioDefault;
        }
        g_candidate_window_fixed_height = tbl["appearance"]["candidate_window_fixed_height"].value_or(false);
        {
            const double ratio = tbl["appearance"]["candidate_window_fixed_height_ratio"].value_or(
                kCandidateWindowFixedHeightRatioDefault);
            g_candidate_window_fixed_height_ratio =
                ratio >= kCandidateWindowFixedHeightRatioMin && ratio <= kCandidateWindowFixedHeightRatioMax
                    ? ratio
                    : kCandidateWindowFixedHeightRatioDefault;
        }
        const std::string skin = tbl["appearance"]["candidate_skin"].value_or(std::string("fluent"));
        g_candidate_skin = IsValidCandidateSkinId(skin) ? skin : "fluent";
        {
            const std::string preedit_style =
                tbl["appearance"]["candidate_window_preedit_style"].value_or(std::string("pinyin"));
            g_candidate_window_preedit_style = preedit_style == "empty" ? "empty" : "pinyin";
        }
        g_candidate_window_preedit_shuangpin_quanpin =
            tbl["appearance"]["candidate_window_preedit_shuangpin_quanpin"].value_or(false);
        {
            // 非法值回退到出厂 🤖，AI 候选不会因此失去来源标识
            const std::string ai_badge_style =
                tbl["appearance"]["candidate_ai_badge_style"].value_or(std::string("robot"));
            g_candidate_ai_badge_style = IsValidCandidateAiBadgeStyle(ai_badge_style) ? ai_badge_style : "robot";
        }
        {
            const std::string linger = tbl["appearance"]["settings_window_linger"].value_or(std::string("off"));
            g_settings_window_linger = IsValidSettingsWindowLinger(linger) ? linger : "off";
        }
        g_settings_launch_animation = tbl["appearance"]["settings_launch_animation"].value_or(true);
        g_settings_traditional = tbl["appearance"]["settings_traditional"].value_or(false);
        g_auto_download_update = tbl["appearance"]["auto_download_update"].value_or(false);
        {
            const std::string theme_mode = tbl["appearance"]["theme_mode"].value_or(std::string("system"));
            if (theme_mode == "light" || theme_mode == "system" || theme_mode == "auto")
                g_theme_mode = theme_mode == "auto" ? "system" : theme_mode;
            else
                g_theme_mode = "dark";
        }
        auto normalize_surface = [](const std::string &value) -> std::string {
            if (value == "light" || value == "dark" || value == "follow")
                return value;
            return "follow";
        };
        g_theme_settings = normalize_surface(tbl["appearance"]["theme_settings"].value_or(std::string("follow")));
        g_theme_cand = normalize_surface(tbl["appearance"]["theme_cand"].value_or(std::string("follow")));
        g_theme_ftb = normalize_surface(tbl["appearance"]["theme_ftb"].value_or(std::string("follow")));
        g_theme_menu = normalize_surface(tbl["appearance"]["theme_menu"].value_or(std::string("follow")));
        g_theme_emoji = normalize_surface(tbl["appearance"]["theme_emoji"].value_or(std::string("follow")));
        g_theme_screen_keyboard =
            normalize_surface(tbl["appearance"]["theme_screen_keyboard"].value_or(std::string("follow")));
        g_theme_handwriting = normalize_surface(tbl["appearance"]["theme_handwriting"].value_or(std::string("follow")));
        g_theme_voice = normalize_surface(tbl["appearance"]["theme_voice"].value_or(std::string("follow")));
        {
            const std::string tsf_preedit_style = tbl["appearance"]["tsf_preedit_style"].value_or(
                tbl["input"]["tsf_preedit_style"].value_or(std::string("raw")));
            g_tsf_preedit_style = GlobalSettings::normalizeTsfPreeditStyle(tsf_preedit_style);
            g_tsf_preedit_shuangpin_quanpin = tbl["appearance"]["tsf_preedit_shuangpin_quanpin"].value_or(false);
            RefreshEffectiveTsfPreeditStyle();
        }
        // Parse into a local and publish it in one step, so readers never observe half-rewritten strings or maps.
        VoiceInputConfig voice;
        voice.enabled = tbl["voice_input"]["voice_input"].value_or(false);
        voice.hotkey_ralt = tbl["voice_input"]["hotkey_ralt"].value_or(true);
        voice.hotkey_ctrl_f9 = tbl["voice_input"]["hotkey_ctrl_f9"].value_or(true);
        voice.hotkey_ctrl_win = tbl["voice_input"]["hotkey_ctrl_win"].value_or(false);
        voice.hotkey_rctrl_ralt = tbl["voice_input"]["hotkey_rctrl_ralt"].value_or(false);
        voice.hotkey_hold_space_lock = tbl["voice_input"]["hotkey_hold_space_lock"].value_or(true);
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
                g_persist_asr_token_slot = true;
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
        voice.doubao_enable_nonstream = tbl["voice_input"]["doubao_enable_nonstream"].value_or(false);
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
                g_persist_polish_token_slot = true;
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
        PublishVoiceInput(std::move(voice));
        g_ai_assistant.enabled = tbl["ai_assistant"]["enabled"].value_or(false);
        // The provider registry lives in the data directory (ai_providers.json) and has to be read
        // before the active provider is validated: an id the user added there is not one of the
        // built-in slots, and checking only those would reset it to deepseek on every load.
        if (const auto stored = AiAssistant::ProviderStore::Load())
        {
            g_ai_assistant.providers = *stored;
        }
        else
        {
            g_ai_assistant.providers = AiAssistant::ProviderStore::SeedBuiltins();
            AiAssistant::ProviderStore::Save(g_ai_assistant.providers);
        }
        RememberProviderStoreWriteTime();
        const auto written_provider = tbl["ai_assistant"]["provider"].value<std::string>();
        g_ai_assistant.provider =
            ResolveAiProviderId(written_provider.value_or(std::string("deepseek")), g_ai_assistant.providers);
        // 生成式记的上次服务商只在它是合法 id 时才算数，旧配置里没有这个键时跟随当前 provider。
        g_ai_assistant.generate_provider =
            ResolveAiGenerateProviderId(tbl["ai_assistant"]["generate_provider"].value_or(std::string()),
                                        g_ai_assistant.provider, g_ai_assistant.providers);
        g_ai_assistant.token = tbl["ai_assistant"]["token"].value_or(std::string());
        g_ai_assistant.tokens.clear();
        for (const auto provider : AiAssistantProviders())
        {
            const std::string id(provider);
            g_ai_assistant.tokens[id] =
                VoiceInput::UsableToken(tbl["ai_assistant"][AiAssistantTokenSlotKey(id)].value_or(std::string()));
        }
        // Registry providers keep their token in config.toml as well, as token_<id>: that key is
        // DPAPI-protected and survives template merges as a credential.
        for (const auto &entry : g_ai_assistant.providers)
        {
            if (!AiAssistant::ProviderStore::IsBuiltinProvider(entry.id))
                g_ai_assistant.tokens[entry.id] =
                    VoiceInput::UsableToken(tbl["ai_assistant"]["token_" + entry.id].value_or(std::string()));
        }
        {
            std::string &stored = g_ai_assistant.tokens[g_ai_assistant.provider];
            if (stored.empty() && written_provider != std::string())
                stored = VoiceInput::UsableToken(g_ai_assistant.token);
            g_ai_assistant.token = stored;
        }
        g_ai_assistant.endpoint =
            tbl["ai_assistant"]["endpoint"].value_or(std::string("https://api.deepseek.com/chat/completions"));
        g_ai_assistant.model = tbl["ai_assistant"]["model"].value_or(std::string("deepseek-v4-flash"));
        const AiAssistantConfig ai_defaults;
        g_ai_assistant.endpoints = ai_defaults.endpoints;
        g_ai_assistant.models = ai_defaults.models;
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
                else if (id == g_ai_assistant.provider && usable(legacy))
                    target = legacy;
            };
            load_slot("endpoint", g_ai_assistant.endpoint, g_ai_assistant.endpoints[id]);
            load_slot("model", g_ai_assistant.model, g_ai_assistant.models[id]);
        }
        g_ai_assistant.endpoint = g_ai_assistant.endpoints[g_ai_assistant.provider];
        g_ai_assistant.model = g_ai_assistant.models[g_ai_assistant.provider];
        // Registry-only providers have no endpoint_/model_ slot that survives an upgrade; their
        // values come from the store.
        AiAssistant::ProviderStore::ResolveActive(g_ai_assistant.active, g_ai_assistant.endpoint, g_ai_assistant.model,
                                                  g_ai_assistant.provider, g_ai_assistant.providers);
        const int ai_limit = tbl["ai_assistant"]["candidate_limit"].value_or(3);
        g_ai_assistant.candidate_limit = ai_limit >= 1 && ai_limit <= 10 ? ai_limit : 3;
        g_ai_assistant.candidate_position =
            std::string(AiAssistant::CandidatePositionSetting(AiAssistant::ParseCandidatePosition(
                tbl["ai_assistant"]["candidate_position"].value_or(std::string("page_end")))));
        g_ai_assistant.thinking = tbl["ai_assistant"]["thinking"].value_or(std::string("disabled"));
        if (!VoiceInput::IsValidThinkingLevel(g_ai_assistant.thinking))
            g_ai_assistant.thinking = "disabled";
        // 旧配置里没有这个键，缺省按 auto：本机地址与未知服务不带 response_format，
        // 原生实现照旧带上，升级后行为对已有的云端用户不变。
        g_ai_assistant.json_mode =
            ChatCompletions::NormalizeJsonMode(tbl["ai_assistant"]["json_mode"].value_or(std::string("auto")));
        const std::string legacy_ai_prompt = tbl["ai_assistant"]["prompt"].value_or(g_ai_assistant.prompt);
        g_ai_assistant.prompt_id = tbl["ai_assistant"]["prompt_id"].value_or(std::string("custom_1"));
        if (g_ai_assistant.prompt_id != "custom_1" && g_ai_assistant.prompt_id != "custom_2" &&
            g_ai_assistant.prompt_id != "custom_3")
            g_ai_assistant.prompt_id = "custom_1";
        g_ai_assistant.prompt_custom_1 = tbl["ai_assistant"]["prompt_custom_1"].value_or(std::string());
        if (g_ai_assistant.prompt_custom_1.empty())
            g_ai_assistant.prompt_custom_1 = legacy_ai_prompt;
        g_ai_assistant.prompt_custom_2 = tbl["ai_assistant"]["prompt_custom_2"].value_or(std::string());
        g_ai_assistant.prompt_custom_3 = tbl["ai_assistant"]["prompt_custom_3"].value_or(std::string());
        g_ai_assistant.prompt = g_ai_assistant.prompt_id == "custom_2"   ? g_ai_assistant.prompt_custom_2
                                : g_ai_assistant.prompt_id == "custom_3" ? g_ai_assistant.prompt_custom_3
                                                                         : g_ai_assistant.prompt_custom_1;
        g_tencent_tmt.enabled = tbl["tencent_tmt"]["enabled"].value_or(false);
        g_tencent_tmt.secret_id = tbl["tencent_tmt"]["secret_id"].value_or(std::string());
        g_tencent_tmt.secret_key = tbl["tencent_tmt"]["secret_key"].value_or(std::string());
        g_tencent_tmt.region = tbl["tencent_tmt"]["region"].value_or(std::string("ap-guangzhou"));
        if (g_tencent_tmt.region.empty())
            g_tencent_tmt.region = "ap-guangzhou";
        g_tencent_tmt.target_language = tbl["tencent_tmt"]["target_language"].value_or(std::string("en"));
        if (!IsValidTranslationTargetLanguage(g_tencent_tmt.target_language))
            g_tencent_tmt.target_language = "en";
        g_aliyun_mt.enabled = tbl["aliyun_mt"]["enabled"].value_or(false);
        g_aliyun_mt.secret_id = tbl["aliyun_mt"]["secret_id"].value_or(std::string());
        g_aliyun_mt.secret_key = tbl["aliyun_mt"]["secret_key"].value_or(std::string());
        g_custom_translation.enabled = tbl["custom_translation"]["enabled"].value_or(false);
        g_custom_translation.endpoint = tbl["custom_translation"]["endpoint"].value_or(std::string());
        g_custom_translation.api_key = tbl["custom_translation"]["api_key"].value_or(std::string());
        g_niutrans.enabled = tbl["niutrans"]["enabled"].value_or(false);
        g_niutrans.app_id = tbl["niutrans"]["app_id"].value_or(std::string());
        g_niutrans.apikey = tbl["niutrans"]["apikey"].value_or(std::string());
        g_bilibili_translate.model = BilibiliTranslation::NormalizeModel(
            tbl["bilibili_translate"]["model"].value_or(std::string(BilibiliTranslation::kDefaultModel)));
        // [translation].provider 是唯一来源；旧配置缺这个键时从各提供方的 enabled 布尔推导，
        // 再把布尔按 provider 归一，保证旧版读回时选择不丢。
        g_translation_english_target_language =
            tbl["translation"]["english_target_language"].value_or(std::string("zh"));
        if (!IsValidEnglishTranslationTargetLanguage(g_translation_english_target_language))
            g_translation_english_target_language = "zh";
        g_translation_provider = tbl["translation"]["provider"].value_or(std::string());
        if (IsValidTranslationProvider(g_translation_provider))
        {
            // 用户在设置页明确选过，腾讯云的旧门禁跟着选择走。
            g_tencent_tmt.enabled = g_translation_provider == "tencent";
        }
        else
        {
            // 推导出腾讯云时保留 tencent_tmt.enabled 原值：旧版要它为 true 才会发请求，
            // 升级不能替用户把候选词发给腾讯云。
            if (g_niutrans.enabled)
                g_translation_provider = "niutrans";
            else if (g_aliyun_mt.enabled)
                g_translation_provider = "aliyun";
            else if (g_custom_translation.enabled)
                g_translation_provider = "custom";
            else
                g_translation_provider = "tencent";
        }
        g_niutrans.enabled = g_translation_provider == "niutrans";
        g_aliyun_mt.enabled = g_translation_provider == "aliyun";
        g_custom_translation.enabled = g_translation_provider == "custom";
        // 英文候选单独选的服务；没有（拆分之前的配置）就跟中文候选用同一家。
        g_translation_english_provider = tbl["translation"]["english_provider"].value_or(std::string());
        g_translation_english_provider_explicit = IsValidTranslationProvider(g_translation_english_provider);
        if (!g_translation_english_provider_explicit)
            g_translation_english_provider = g_translation_provider;
        PublishTranslationConfig();
        {
            NetworkProxyConfig proxy;
            proxy.mode = tbl["network"]["proxy_mode"].value_or(std::string("system"));
            if (proxy.mode != "system" && proxy.mode != "none" && proxy.mode != "custom")
                proxy.mode = "system";
            proxy.server = NormalizeNetworkProxyServer(tbl["network"]["proxy_server"].value_or(std::string()));
            std::lock_guard<std::mutex> proxy_lock(g_network_proxy_mutex);
            g_network_proxy = std::move(proxy);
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
            std::lock_guard<std::mutex> sync_lock(g_sync_mutex);
            g_sync = std::move(sync);
        }
        RememberConfigSnapshot(identity_before_read, text);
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

void PersistSeededVoiceInputTokenSlots()
{
    VoiceInputConfig voice = SnapshotVoiceInput();
    if (g_persist_asr_token_slot)
    {
        const std::string id = VoiceInput::NormalizeProviderId(voice.asr_provider);
        const std::string key = VoiceInput::AsrTokenSlotKey(id);
        if (!key.empty())
            WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(voice.asr_tokens[id]));
        g_persist_asr_token_slot = false;
    }
    if (g_persist_polish_token_slot)
    {
        const std::string id = VoiceInput::NormalizeProviderId(voice.polish_provider);
        const std::string key = VoiceInput::PolishTokenSlotKey(id);
        if (!key.empty())
            WriteConfiguredValue("voice_input", key, EscapeTomlBasicString(voice.polish_tokens[id]));
        g_persist_polish_token_slot = false;
    }
}

void MigrateLegacyVoiceInputConfig()
{
    VoiceInputConfig voice = SnapshotVoiceInput();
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
        PublishVoiceInput(std::move(voice));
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
    std::lock_guard lock(g_config_state_mutex);
    g_config_last_identity.reset();
    g_config_last_content_hash.reset();
    g_next_config_hash_check = {};
    g_provider_store_seen = false;
}

void InitImeConfig()
{
    g_active_input_mode.store(ActiveInputMode::Configured, std::memory_order_relaxed);
    // Build the path from the wide accessor: std::filesystem::path(std::string) decodes with the
    // system ANSI code page, which corrupts a non-ASCII (e.g. Chinese) user profile path on a
    // non-UTF-8 ACP machine and makes every config read/write fail ("设置保存失败").
    g_config_path = std::filesystem::path(CommonUtils::get_ime_config_dir_w()) / L"config.toml";
    std::error_code create_error;
    std::filesystem::create_directories(g_config_path.parent_path(), create_error);
    CommonUtils::ensure_ime_data_writable();
    RecoverLegacyAcpMangledConfig();
    SyncConfigWithInstalledTemplate();
    if (LoadImeConfig())
    {
        MigrateLegacyVoiceInputConfig();
        VoiceInputConfig voice = SnapshotVoiceInput();
        if (VoiceInput::NormalizeProviderId(voice.asr_provider) == "siliconflow" &&
            voice.asr_model == "TeleAI/TeleSpeechASR")
        {
            const std::string model = VoiceInput::DefaultAsrModel("siliconflow");
            if (WriteConfiguredValue("voice_input", "asr_model", EscapeTomlBasicString(model)))
                voice.asr_model = model;
        }
        {
            const std::string asr_id = VoiceInput::NormalizeProviderId(voice.asr_provider);
            if (VoiceInput::IsPlaceholderToken(voice.asr_tokens[asr_id]) &&
                !VoiceInput::IsPlaceholderToken(voice.asr_token))
            {
                voice.asr_tokens[asr_id] = voice.asr_token;
                g_persist_asr_token_slot = true;
            }
            const std::string polish_id = VoiceInput::NormalizeProviderId(voice.polish_provider);
            if (VoiceInput::IsPlaceholderToken(voice.polish_tokens[polish_id]) &&
                !VoiceInput::IsPlaceholderToken(voice.polish_token))
            {
                voice.polish_tokens[polish_id] = voice.polish_token;
                g_persist_polish_token_slot = true;
            }
        }
        PublishVoiceInput(std::move(voice));
        PersistSeededVoiceInputTokenSlots();
        ProtectPlaintextCredentials();
#ifdef FANY_DEBUG
        (void)0;
#endif
#ifdef FANY_DEBUG
        (void)0;
#endif
#ifdef FANY_DEBUG
        (void)0;
#endif
#ifdef FANY_DEBUG
        (void)0;
#endif
    }
}

bool ReloadImeConfigIfChanged()
{
    // 候选窗的 300ms 定时器、统计管道线程、语音浮层等多个线程都会调用这里，串行化避免同一次变更重载两遍。
    std::lock_guard reload_lock(g_config_reload_mutex);
    bool config_changed = false;
    bool store_changed = false;
    {
        std::lock_guard state_lock(g_config_state_mutex);
        // 每次轮询只看文件身份（卷、文件索引、大小、创建/修改/变更时间），不读内容。
        // 原子替换会换文件索引；就地写入即便把修改时间改回原值，NTFS 的 ChangeTime 也会变。
        const bool config_notified = g_config_change_notification.Poll();
        const auto identity = ReadConfigFileIdentity(g_config_path);
        config_changed = identity && (!g_config_last_identity || !(*identity == *g_config_last_identity));
        const auto now = std::chrono::steady_clock::now();
        if (!config_changed && (config_notified || now >= g_next_config_hash_check))
        {
            // 身份没变时，只在收到 config.toml 的变更通知、或到了 30 秒复核点时才整读算摘要：
            // 前者覆盖取不到 ChangeTime 的文件系统，后者兜住丢失的通知。
            // 不能每次轮询都算摘要，那会让空闲的 Server 每 300ms 整读一遍配置（#1689）。
            if (now >= g_next_config_hash_check)
                g_next_config_hash_check = now + kConfigHashCheckInterval;
#ifdef MSIME_CONFIG_TEST_HOOKS
            g_config_hash_reads.fetch_add(1);
#endif
            config_changed =
                g_config_last_content_hash && HashFileContents(g_config_path) != *g_config_last_content_hash;
        }
        if (!config_changed && g_provider_store_seen)
        {
            std::error_code store_error;
            const auto store_time =
                std::filesystem::last_write_time(AiAssistant::ProviderStore::StorePath(), store_error);
            const auto current = store_error ? std::nullopt : std::optional(store_time);
            store_changed = current != g_provider_store_last_write_time;
        }
    }
    if (!config_changed && !store_changed)
    {
        return false;
    }
    return LoadImeConfig();
}

ImeConfigRevision ReadLoadedImeConfig(const std::function<void()> &read)
{
    std::lock_guard reload_lock(g_config_reload_mutex);
    read();
    std::lock_guard state_lock(g_config_state_mutex);
    return {g_config_last_content_hash, g_provider_store_last_write_time};
}

const std::filesystem::path &GetImeConfigPath()
{
    return g_config_path;
}

const std::string &GetConfiguredSessionBackend()
{
    return g_session_backend;
}
