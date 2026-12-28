#pragma once

// ime_config*.cpp 之间共享的内部声明：拆分前同在 ime_config.cpp 匿名命名空间里、
// 现在跨文件使用的配置状态、常量与辅助函数。只给 server/src/config/ime_config*.cpp 包含，
// 其他地方不要引用。

#include <Windows.h>
#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "config/bool_config_items.h"
#include "config/ime_config.h"
#include "config/value_config_items.h"
#include "engine/core/prefix_completion_options.h"
#include "window/caret_state_indicator_policy.h"
#include "engine/contracts/multilingual_input.h"
#include "utils/common_utils.h"

namespace ime_config_detail
{
#ifdef MSIME_CONFIG_TEST_HOOKS
// 模拟目录通知丢失，并把 30 秒摘要复核点提前到现在，测试不必真的等 30 秒。
void SimulateMissedConfigNotificationForTesting();
// 进程内累计整读 config.toml 的次数：轮询算摘要的次数、LoadImeConfig 读文件的次数。
uint64_t ConfigHashReadsForTesting();
uint64_t ConfigLoadReadsForTesting();
#endif

constexpr int kCandidateFontSizeMin = 12;
constexpr int kCandidateFontSizeMax = 72;
// 候选译文字号；0 表示自动（候选字号的 78%）。译文本来就比正文小，下限放宽到 8。
constexpr int kCandidateTranslationFontSizeMin = 8;
constexpr double kFloatingToolbarScaleMin = 0.75;
constexpr double kFloatingToolbarScaleMax = 1.5;
constexpr int kFloatingToolbarFontSizeMin = 16;
constexpr int kFloatingToolbarFontSizeMax = 28;
constexpr int kFloatingToolbarFontSizeDefault = 22;
constexpr int kFloatingToolbarAutoHideDelayMin = 1;
constexpr int kFloatingToolbarAutoHideDelayMax = 60;
constexpr int kFloatingToolbarAutoHideDelayDefault = 5;
constexpr int kEnglishMixedInputMinCharsMin = 1;
constexpr int kEnglishMixedInputMinCharsMax = 8;
constexpr int kEnglishMixedInputMinCharsDefault = 2;
constexpr int kEnglishMixedInputFirstPageCountMin = 1;
constexpr int kEnglishMixedInputFirstPageCountMax = 3;
constexpr int kEnglishMixedInputFirstPageCountDefault = 1;

// Config key ↔ engine rule bit. The key mirrors the enumerator name lowercased, so the
// only mapping to review is this table; the bit position lives in the enum itself.
struct FuzzyPinyinRuleKey
{
    const char *key;
    metasequoia::FuzzyPinyinRule rule;
};
constexpr FuzzyPinyinRuleKey kFuzzyPinyinRuleKeys[] = {
    {"fuzzy_z_zh", metasequoia::FuzzyPinyinRule::Z_ZH},
    {"fuzzy_c_ch", metasequoia::FuzzyPinyinRule::C_CH},
    {"fuzzy_s_sh", metasequoia::FuzzyPinyinRule::S_SH},
    {"fuzzy_n_l", metasequoia::FuzzyPinyinRule::N_L},
    {"fuzzy_f_h", metasequoia::FuzzyPinyinRule::F_H},
    {"fuzzy_r_l", metasequoia::FuzzyPinyinRule::R_L},
    {"fuzzy_an_ang", metasequoia::FuzzyPinyinRule::AN_ANG},
    {"fuzzy_en_eng", metasequoia::FuzzyPinyinRule::EN_ENG},
    {"fuzzy_in_ing", metasequoia::FuzzyPinyinRule::IN_ING},
    {"fuzzy_ian_iang", metasequoia::FuzzyPinyinRule::IAN_IANG},
    {"fuzzy_uan_uang", metasequoia::FuzzyPinyinRule::UAN_UANG},
};

class ConfigFileLock
{
  public:
    ConfigFileLock()
    {
        handle_ = CreateMutexW(nullptr, FALSE, CommonUtils::get_config_file_mutex_name().c_str());
        if (handle_)
        {
            const DWORD result = WaitForSingleObject(handle_, 5000);
            locked_ = result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
        }
    }

    ~ConfigFileLock()
    {
        if (locked_)
            ReleaseMutex(handle_);
        if (handle_)
            CloseHandle(handle_);
    }

    explicit operator bool() const
    {
        return locked_;
    }

  private:
    HANDLE handle_ = nullptr;
    bool locked_ = false;
};

SchemeType ParseScheme(const std::string &value);

// 安装包装入的本版出厂模板，以及上次合并时用的那份模板（升级基线）。
const char *const kConfigTemplateFileName = "config.default.toml";
const char *const kConfigBaselineFileName = "config.base.toml";

using TomlAssignmentVisitor =
    std::function<void(const std::string &section, const std::string &key, size_t value_begin, size_t value_end)>;

struct ConfigValueUpdate
{
    std::string section;
    std::string key;
    std::string value;
};

enum class ActiveInputMode
{
    Configured,
    Chinese,
    Japanese
};
struct ImeSettings
{
    ImeSettings();

    std::array<bool, kBoolConfigItems.size()> bool_values{};
    std::array<std::size_t, kChoiceConfigItems.size()> choice_slots{};
    std::string session_backend = "legacy";
    SchemeType input_scheme = SchemeType::Shuangpin;
    std::string input_mode = "chinese";
    FanyImeMultilingualInput::Target language_switch_target = FanyImeMultilingualInput::Target::Follow;
    bool japanese_kana_layout = false;
    japanese::PreeditStyle japanese_inline_style = japanese::PreeditStyle::Kana;
    japanese::PreeditStyle japanese_candidate_style = japanese::PreeditStyle::Kana;
    std::string character_set = "simplified";
    std::string default_ime_mode = "chinese";
    bool switch_language_shift_enabled = true;
    bool switch_language_ctrl_enabled = false;
    bool switch_language_ctrl_alt_space_enabled = true;
    bool japanese_shortcut_enabled = false;
    bool character_set_shortcut_enabled = true;
    bool commit_pinyin_shift_enter_enabled = true;
    InputStateShortcutValues input_state_shortcuts;
    int candidate_page_size = 8;
    std::string candidate_font = "Noto Sans SC";
    std::string candidate_japanese_font = "Noto Sans JP";
    std::string candidate_english_font = "Segoe UI";
    std::string candidate_default_font = "Microsoft YaHei";
    std::vector<std::string> candidate_fallback_fonts = {"Noto Sans SC", "Microsoft YaHei"};
    int candidate_font_size = 16;
    int candidate_window_preedit_font_size = 16;
    std::string candidate_translation_font;
    int candidate_translation_font_size = 0;
    bool diagnostic_log_enabled = false;
    // 统计保留策略（forever|30d|90d|180d|365d），默认永久保留。
    std::string statistics_retention = "forever";
    std::string candidate_text_color = "auto";
    std::string first_candidate_text_color = "auto";
    std::string shuangpin_schema = "xiaohe";
    std::string wubi_schema = "wubi86";
    // 二三候选键：; 与 '、左右 Shift、左右 Ctrl 三组可以同时开。默认都关，升级用户的分号、单引号、Shift 和
    // Ctrl 保持原样。
    bool second_third_semicolon_quote = false;
    std::string shuangpin_preedit_mode = "quanpin";
    std::string tsf_preedit_style = "raw";
    // 双拼方案下行内 / 候选窗预编辑显示转换后的全拼（原始按键去掉分词符号），默认关闭。
    bool tsf_preedit_shuangpin_quanpin = false;
    bool shuangpin_helpcode_enabled = true;
    bool shuangpin_helpcode_direct = true;
    bool shuangpin_helpcode_trigger_backtick = false;
    bool shuangpin_helpcode_trigger_semicolon = true;
    bool shuangpin_helpcode_trigger_uppercase = false;
    bool shuangpin_mid_sentence_helpcode_enabled = false;
    bool shuangpin_mid_sentence_helpcode_backtick = true;
    bool shuangpin_mid_sentence_helpcode_semicolon = false;
    bool shuangpin_mid_sentence_helpcode_uppercase = false;
    bool shuangpin_direct_helpcode_enabled = false;
    bool shuangpin_direct_helpcode_slash = true;
    bool shuangpin_direct_helpcode_uppercase = false;
    bool shuangpin_direct_helpcode_end_trigger = false;
    bool quanpin_helpcode_enabled = true;
    std::string shuangpin_helpcode_schema = "lantian";
    std::string quanpin_helpcode_schema = "lantian";
    // Bitmask of FuzzyPinyinRule bits. All off by default so upgrades never change behavior.
    std::uint32_t fuzzy_pinyin_rules = 0;
    // Master switch, off by default. It gates GetConfiguredFuzzyPinyinOptions only; the rule
    // bitmask above keeps its value so temporary disable/enable preserves the user's choices.
    bool fuzzy_pinyin_enabled = false;
    // First-enable seed marker: once set, toggling the master switch never rewrites the rule
    // keys. Internal key — never sent to the settings page; if the template loses it, the
    // upgrade merge drops it and every user gets re-seeded on the next master-switch flip.
    bool fuzzy_seeded = false;
    std::string caret_state_indicator_position = FanyImeUi::kDefaultCaretStatePosition;
    FloatingToolbarItemsConfig floating_toolbar_items;
    double floating_toolbar_scale = 1.0;
    int floating_toolbar_font_size = kFloatingToolbarFontSizeDefault;
    int floating_toolbar_auto_hide_delay = kFloatingToolbarAutoHideDelayDefault;
    bool floating_toolbar_position_valid = false;
    int floating_toolbar_position_x = 0;
    int floating_toolbar_position_y = 0;
    std::optional<SettingsWindowSize> settings_window_size;
    bool candidate_translations_enabled = false;
    bool english_candidate_translations_enabled = false;
    bool english_candidate_translation_show_pos = true;
    bool english_candidate_translation_single_sense = false;
    bool english_candidate_phonetics = false;
    int english_mixed_input_min_chars = kEnglishMixedInputMinCharsDefault;
    int english_mixed_input_first_page_count = kEnglishMixedInputFirstPageCountDefault;
    std::size_t assoc_prefix_completion_min_chars = metasequoia::kPrefixCompletionDefaultMinimumChars;
    // octagram 语法模型（八股文 .gram）：总开关默认关；模型 id 默认空（空 = 未选择任何模型）。
    // 奖励权重与六参数不进设置页，供配置文件高级调参；默认对齐万象现行（wanxiang.schema.yaml）。
    std::string assoc_sentence_collocation_model;
    double assoc_sentence_collocation_weight = 1.0;
    int assoc_sentence_collocation_max_length = 6;
    int assoc_sentence_collocation_min_length = 2;
    double assoc_sentence_collocation_penalty = -14.0;
    double assoc_sentence_collocation_non_penalty = -6.0;
    double assoc_sentence_collocation_weak_penalty = -100.0;
    double assoc_sentence_collocation_rear_penalty = -18.0;
    bool radical_mode_enabled = true;
    std::string date_time_date_format;
    std::string date_time_time_format;
    bool clipboard_history_enabled = false;
    bool language_bar_enabled = true;
    bool language_bar_show_ime_mode = true;
    bool language_bar_show_double_single_byte = true;
    bool language_bar_show_punctuation = true;
    // DR Dict 词典联动：右键菜单「查词典」与两个查词快捷键，默认全部关闭。
    bool dr_dict_enabled = false;
    bool dr_dict_lookup_candidate_hotkey = false;
    bool paging_minus_equal_enabled = true;
    bool paging_comma_period_enabled = false;
    bool paging_brackets_enabled = false;
    bool paging_tab_enabled = true;
    bool word_to_character_enabled = false;
    std::string word_to_character_keys = "brackets";
    bool enumeration_comma_backslash_enabled = true;
    bool enumeration_comma_slash_enabled = true;
    std::string punctuation_lock = "follow";
    double candidate_window_fixed_width_ratio = kCandidateWindowFixedWidthRatioDefault;
    double candidate_window_fixed_height_ratio = kCandidateWindowFixedHeightRatioDefault;
    std::string candidate_skin = "fluent";
    std::string candidate_ai_badge_style = "robot";
    std::string theme_mode = "system";
    VoiceInputConfig voice;
    AiAssistantConfig ai;
    TencentTmtConfig tencent_tmt;
    AliyunMtConfig aliyun_mt;
    CustomTranslationConfig custom_translation;
    NiuTransConfig niutrans;
    BilibiliTranslateConfig bilibili_translate;
    std::string translation_provider = "tencent";
    std::string translation_english_target_language = "zh";
    std::string translation_english_provider = "tencent";
    bool translation_english_provider_explicit = false;
    std::shared_ptr<const TranslationConfig> translation = std::make_shared<TranslationConfig>();
    NetworkProxyConfig network_proxy;
    FrequencyAdjustmentConfig frequency_adjustment;
    SyncConfig sync;
    std::vector<std::string> vim_mode_apps;
};

std::shared_ptr<const ImeSettings> CurrentImeSettings();
bool EditImeSettings(const std::function<bool(ImeSettings &)> &edit);

extern std::atomic<ActiveInputMode> g_active_input_mode;
SchemeType ActiveInputScheme(const ImeSettings &settings);

bool IsHelpcodeSchemaAvailable(const std::string &schema);
// ime_config_input.cpp：按用户选的行内预编辑样式、「双拼显示全拼」开关和当前方案算出 TSF 实际
// 使用的样式，写进 GlobalSettings。
void RefreshEffectiveTsfPreeditStyle();
// ime_config_input.cpp：辅助码设置写成功之后调用。分号此刻成了生效的引导键而二三候选勾着「; 与 '」时，把后者
// 取消（两者互斥，后改的一方赢）。
void ReleaseSecondThirdSemicolonForHelpcode(ImeSettings &settings);
// ime_config_shuangpin.cpp：内置方案直接返回 true；自定义方案重新读文件、解析并登记给引擎，
// 文件缺失或写错时返回 false，调用方据此回落到小鹤。
bool LoadShuangpinSchema(const std::string &schema);
bool IsValidCandidateSkinId(const std::string &skin);
bool IsValidCandidateAiBadgeStyle(const std::string &style);
bool IsValidTranslationTargetLanguage(const std::string &language);
std::string AiAssistantTokenSlotKey(std::string_view provider);
std::string ResolveAiProviderId(std::string_view written, const std::vector<AiAssistant::AiProvider> &providers);
std::string ResolveAiGenerateProviderId(std::string_view written, const std::string &provider,
                                        const std::vector<AiAssistant::AiProvider> &providers);
// 实现在 ime_config_services.cpp；声明与注释见 ime_config.h 的同名条目。
bool SetConfiguredAiAssistantProviderValue(std::string_view provider, std::string_view field, const std::string &value);
// ime_config_services.cpp：按 settings 里各段配置重建候选词翻译快照。改动 provider、腾讯云、
// 阿里云、自定义翻译、小牛翻译或 AI 辅助服务商配置的地方，改完都要调一次。
void DeriveTranslationConfig(ImeSettings &settings);
// 本进程刚把 config.toml 从 replaced_text 写成 written_text 后调用：记下文件身份和新内容的摘要，
// 免得把自己的写入当成外部变更重载。replaced_text 和上次加载的不一致（写之前别处改过）时不记，
// 让下一次轮询整份重载。
void RememberConfigWrite(const std::string &replaced_text, const std::string &written_text);
// 记下 ai_providers.json 当前的修改时间。本进程自己保存注册表后调用，免得把自己的写入当成外部变更重载。
void RememberProviderStoreWriteTime();

// ime_config_toml.cpp
std::string EscapeTomlBasicString(const std::string &value);
bool ReplaceTomlValuePreservingFormatting(std::string &text, const std::string &section, const std::string &key,
                                          const std::string &replacement);
bool InsertTomlValuePreservingFormatting(std::string &text, const std::string &section, const std::string &key,
                                         const std::string &value);
std::string ReadFileText(const std::filesystem::path &path);
bool WriteFileBytes(const std::filesystem::path &path, const std::string &text);
bool TomlTextIsParseable(const std::string &text);
void ForEachTomlAssignment(const std::string &text, const TomlAssignmentVisitor &visit);
std::string MakeTomlAssignmentId(const std::string &section, const std::string &key);
std::map<std::string, std::string> ParseTomlAssignments(const std::string &text);

// ime_config_credentials.cpp
bool IsCredentialKey(const std::string &key);
// 凭证键的 TOML 字面量换成密文字面量；非凭证键、占位符和已加密的值原样返回。DPAPI 失败返回 nullopt。
std::optional<std::string> ProtectCredentialLiteral(const std::string &key, const std::string &literal);
void RevealStoredCredentials(toml::table &tbl);
void LoadBoolConfigItems(const toml::table &tbl, ImeSettings &settings);
void LoadChoiceConfigItems(const toml::table &tbl, ImeSettings &settings);
void ProtectPlaintextCredentials();

// ime_config_fonts.cpp
// 系统里装了这款字体，并且它有这个字。
bool SystemFontCovers(const std::string &family, char32_t character);

// ime_config_template.cpp
// 老配置没有 japanese_font 时，把升级前候选窗实际在用的汉字字体填进 font（和 japanese_font）。
void InheritLanguageFonts(std::map<std::string, std::string> &user_values,
                          const std::function<bool(const std::string &, char32_t)> &covers);
void RecoverLegacyAcpMangledConfig();
void SyncConfigWithInstalledTemplate();

struct SalvagedCorruptConfig
{
    bool backed_up = false;
    std::string text;
};
bool NeedsSalvage(const std::string &text);
SalvagedCorruptConfig BackUpAndSalvageConfig(const std::string &corrupt_text, const std::string &template_text);

// 配置文件的 FNV-1a 64 位摘要，用来在修改时间不可靠时判断内容是否真的变了。
uint64_t HashFileContents(const std::filesystem::path &path);

// ime_config_write.cpp
bool WriteConfiguredValues(const std::vector<ConfigValueUpdate> &updates);
bool WriteConfiguredValue(const std::string &section, const std::string &key, const std::string &replacement);
void AnnounceConfigWrite();
void NotifyImeServer(UINT windowMessage, const wchar_t *auxMessage, WPARAM wParam = 0);

template <typename Field, typename Value>
bool StoreSetting(const std::string &section, const std::string &key, const std::string &literal,
                  Field ImeSettings::*field, const Value &value)
{
    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue(section, key, literal))
            return false;
        settings.*field = value;
        return true;
    });
}
} // namespace ime_config_detail
