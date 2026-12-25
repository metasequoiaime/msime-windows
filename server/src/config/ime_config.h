#pragma once

#include "ai/ai_provider_store.h"
#include "engine/core/fuzzy_pinyin_options.h"
#include "engine/core/prefix_completion_options.h"
#include "engine/core/scheme_type.h"
#include "engine/shuangpin/shuangpin_profile.h"
#include "engine/contracts/input_state_shortcuts.h"
#include "engine/contracts/japanese_preedit_style.h"
#include "engine/contracts/multilingual_input.h"
#include <toml++/toml.h>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct VoiceInputConfig
{
    bool enabled = false;
    bool hotkey_ralt = true;
    bool hotkey_ctrl_f9 = true;
    bool hotkey_ctrl_win = false;
    bool hotkey_rctrl_ralt = false;
    bool hotkey_hold_space_lock = true;
    // doubao | openai | siliconflow | groq | local
    std::string asr_provider = "local";
    // asr_provider == "local" 时使用的本地模型 id（voice-input/local_asr_catalog.h）；空 = 未选择。
    std::string local_asr_model = "x-asr-zh-en-streaming";
    // Doubao console generation: api_key (new console, single API Key) | legacy (App ID + Access Token).
    // Empty means "infer from asr_app_key", which keeps configs written before this setting working.
    std::string doubao_auth_mode = "api_key";
    std::string asr_app_key;
    std::string asr_token;
    // Per-provider tokens so switching ASR/polish providers restores the matching key.
    std::map<std::string, std::string> asr_tokens;
    std::string asr_endpoint = "wss://openspeech.bytedance.com/api/v3/sauc/bigmodel_async";
    std::string asr_resource_id = "volc.seedasr.sauc.duration";
    bool doubao_enable_itn = true;
    bool doubao_enable_punc = true;
    bool doubao_enable_ddc = false;
    bool doubao_enable_nonstream = false;
    std::string doubao_boosting_table_id;
    // OpenAI-compatible transcriptions model. Unused for doubao streaming.
    std::string asr_model;
    // siliconflow | openai | deepseek | groq
    std::string polish_provider = "siliconflow";
    std::string polish_token;
    std::map<std::string, std::string> polish_tokens;
    std::string polish_endpoint = "https://api.siliconflow.cn/v1/chat/completions";
    std::string polish_model;
    // DeepSeek reasoning effort: disabled | low | high | max. Other providers ignore it.
    std::string polish_thinking = "disabled";
    // cleanup | faithful | zh2en | casual | custom_1 | custom_2 | custom_3
    std::string polish_prompt_id = "cleanup";
    // Legacy single custom prompt. Retained for config compatibility.
    std::string polish_prompt;
    std::string polish_prompt_custom_1;
    std::string polish_prompt_custom_2;
    std::string polish_prompt_custom_3;
    std::string language = "zh-cn";
    bool start_sound = true;
    bool end_sound = true;
    // Temporarily mute other apps' playback while the microphone is recording.
    bool mute_system_audio = false;
    // 静音时其他应用保留原音量的百分比；0 是完全静音。
    int duck_volume_percent = 0;
    bool polish_text = false;
    // When true, Doubao streaming partials are shown as TSF inline preedit.
    bool stream_inline_preedit = false;
    // tsf | sendinput | ctrl_v
    std::string commit_mode = "tsf";
};

struct AiAssistantConfig
{
    bool enabled = false;
    // Active provider id. The legacy set is deepseek | openai | siliconflow | groq | custom; ids
    // beyond that come from the provider registry in the data directory.
    std::string provider = "deepseek";
    // 生成式模式下最后选过的服务商。provider 切到 jev 时它保持不变，切回生成式时用它恢复。
    std::string generate_provider = "deepseek";
    std::string token;
    std::map<std::string, std::string> tokens;
    std::string endpoint = "https://api.deepseek.com/chat/completions";
    std::string model = "deepseek-v4-flash";
    // The provider registry (ai_providers.json in the data dir): any number of user-defined
    // OpenAI-compatible services, HanaAgent-style. The legacy maps below keep the config.toml
    // slots alive for rollback; requests resolve through `active`.
    std::vector<AiAssistant::AiProvider> providers;
    AiAssistant::AiProvider active;
    // 这两份默认值的唯一权威在 ai_provider_store.cpp 的 BuiltinDefaults()，设置页也从那里取。
    // 结构体默认成员初始化器没法调用函数，只能在这里再写一遍；tests/src/test_ai_provider_store.cpp
    // 的 ai_provider_store_defaults_match_the_config_struct 用例钉住两份一致。
    std::map<std::string, std::string> endpoints{
        {"deepseek", "https://api.deepseek.com/chat/completions"},
        {"openai", "https://api.openai.com/v1/chat/completions"},
        {"siliconflow", "https://api.siliconflow.cn/v1/chat/completions"},
        {"groq", "https://api.groq.com/openai/v1/chat/completions"},
        {"minimax", "https://api.minimax.cn/v1/chat/completions"},
        {"moonshot", "https://api.moonshot.cn/v1/chat/completions"},
        {"zhipu", "https://open.bigmodel.cn/api/paas/v4/chat/completions"},
        {"dashscope", "https://dashscope.aliyuncs.com/compatible-mode/v1/chat/completions"},
        {"volcengine", "https://ark.cn-beijing.volces.com/api/v3/chat/completions"},
        {"openrouter", "https://openrouter.ai/api/v1/chat/completions"},
        {"jev", "https://api.typesafe.ai/v1/systemone"},
        {"ollama", "http://localhost:11434/v1/chat/completions"},
        {"custom", ""}};
    // Groq 已弃用 llama-3.3-70b-versatile，默认模型改用 qwen/qwen3.8-27b。
    // custom 槽位不预设接口地址和模型，全部由用户填写并单独保存。ollama 不预设模型：本机装了哪些模型因人而异。
    std::map<std::string, std::string> models{{"deepseek", "deepseek-v4-flash"},
                                              {"openai", "gpt-4o-mini"},
                                              {"siliconflow", "Qwen/Qwen3-8B"},
                                              {"groq", "qwen/qwen3.8-27b"},
                                              {"minimax", "MiniMax-M3.1-Flash-Preview"},
                                              {"moonshot", "kimi-k3"},
                                              {"zhipu", "glm-4-flash"},
                                              {"dashscope", "qwen-plus"},
                                              {"volcengine", "doubao-seed-1.6-flash"},
                                              {"openrouter", "openrouter/auto"},
                                              {"jev", "jev-1.13.0"},
                                              {"ollama", ""},
                                              {"custom", ""}};
    int candidate_limit = 3;
    std::string candidate_position = "page_end";
    // DeepSeek reasoning effort: disabled | low | high | max. Other providers ignore it.
    std::string thinking = "disabled";
    // response_format 策略：auto | force | off，见 ChatCompletions::JsonMode。AI 联想与候选词
    // 翻译共用这一项，两边对同一个端点的请求形状保持一致。
    std::string json_mode = "auto";
    // custom_1 | custom_2 | custom_3
    std::string prompt_id = "custom_1";
    std::string prompt_custom_1;
    std::string prompt_custom_2;
    std::string prompt_custom_3;
    // Resolved active prompt. `prompt` is also retained as the legacy slot-one key.
    std::string prompt =
        R"PROMPT(你是一个中文全拼输入法联想引擎。输入为已经切分好的拼音数组、前文上下文和候选数量。

优先生成与拼音严格对应的中文候选：若有 N 段拼音，首选必须尽量为 N 个汉字，每段拼音对应一个汉字，不得随意增删或改变读音。结合上下文、常用程度、语义完整性和固定搭配排序。

若去掉分词后能明显组成更合理的英文单词、缩写、产品名或技术术语，如 `deep + seek → DeepSeek`、`git + hub → GitHub`，可优先返回英文；不要生造英文或做牵强匹配。

只输出合法 JSON，不要解释或输出 Markdown：

{
"candidates": [
{
"text": "候选内容",
"type": "chinese或english",
"confidence": 0.98
}
]
}

候选按推荐程度降序排列，数量不超过指定上限；没有合理结果时返回空数组。)PROMPT";
};

struct TencentTmtConfig
{
    bool enabled = false;
    std::string secret_id;
    std::string secret_key;
    std::string region = "ap-guangzhou";
    // Language shown beside Chinese candidates. Tencent TMT language codes:
    // en / fr / ja / es / ru / de / ko / th / vi / it.
    std::string target_language = "en";
};

struct AliyunMtConfig
{
    bool enabled = false;
    // 键名沿用 secret_id / secret_key，才会被 IsCredentialKey 加密保存。
    std::string secret_id;
    std::string secret_key;
};

struct CustomTranslationConfig
{
    bool enabled = false;
    // Full URL of a DeepLX-compatible POST endpoint.
    std::string endpoint;
    // Optional bearer token used by private or protected deployments.
    std::string api_key;
};

struct NiuTransConfig
{
    bool enabled = false;
    // 控制台->API应用 中的应用唯一标识与 apikey。
    std::string app_id;
    std::string apikey;
};

// [bilibili_translate] 段：哔哩哔哩 Index-Translate 免费接口，不需要凭据，只选模型。
struct BilibiliTranslateConfig
{
    std::string model = "Index-Translate-2B";
};

// 候选词翻译读取的整份配置快照。provider 来自 [translation].provider，旧配置没有这个键时由
// [tencent_tmt]/[aliyun_mt]/[custom_translation]/[niutrans] 的 enabled 布尔在加载时推导；其余字段是各提供方
// 配置的副本，ai 复用 AI 辅助当前服务商。配置加载和相关设置写入后整份替换，翻译 worker 与
// 候选线程只读快照，不直接读会被重载改写的各段全局字符串。
struct TranslationConfig
{
    // tencent | aliyun | niutrans | custom | ai | bilibili
    std::string provider = "tencent";
    // 英文候选（英文候选模式与中文里混输的英文）译成的语种，来自 [translation].english_target_language：
    // zh / fr / ja / es / ru / de / ko / th / vi / it。中文候选的目标语种仍是 tencent.target_language。
    std::string english_target_language = "zh";
    // 英文候选用的在线翻译服务，来自 [translation].english_provider，取值同 provider。配置里没有或不合法时
    // 跟着 provider 走（english_provider_explicit 为假，腾讯云的旧门禁也跟着中文那边）。
    std::string english_provider = "tencent";
    bool english_provider_explicit = false;
    TencentTmtConfig tencent;
    AliyunMtConfig aliyun;
    CustomTranslationConfig custom;
    NiuTransConfig niutrans;
    BilibiliTranslateConfig bilibili;
    struct Ai
    {
        std::string provider;
        std::string endpoint;
        std::string token;
        std::string model;
        // 从 [ai_assistant].json_mode 带过来，翻译请求与 AI 联想用同一条策略。
        std::string json_mode = "auto";
    } ai;
};

// [network] 段：云输入、模型下载、AI、翻译、语音等所有出站请求共用的代理设置。
struct NetworkProxyConfig
{
    std::string mode = "system"; // system（跟随系统）| none（直连）| custom（自定义 HTTP 代理）
    std::string server;          // custom 模式的 HTTP 代理，已规范化为 host:port
};

struct FrequencyAdjustmentConfig
{
    std::string mode = "promote"; // disabled | pin | halve | linear | promote
    // 五笔候选单独的调频方式，取值同 mode，默认关闭：五笔靠固定码序盲打，选一次就挪位置会打乱记忆。
    // trigger_count 与 linear_step 两边共用。
    std::string wubi_mode = "disabled";
    std::string japanese_mode = "promote";
    int trigger_count = 1;
    int linear_step = 1;
};

// [sync] 段：把用户数据备份到用户自己的 WebDAV 或 S3 兼容存储。
// 默认关闭。密码与密钥在 config.toml 里按 IsCredentialKey 走 DPAPI 加密。
struct SyncConfig
{
    bool enabled = false;
    std::string backend = "off"; // off | webdav | s3
    int auto_upload_minutes = 0; // 0 = 只手动触发
    int keep_snapshots = 5;
    bool include_models = false;
    std::string webdav_url;
    std::string webdav_username;
    std::string webdav_password;
    std::string s3_endpoint;
    std::string s3_region = "us-east-1";
    std::string s3_bucket;
    bool s3_path_style = true;
    std::string s3_prefix = "msime";
    std::string s3_access_key;
    std::string s3_secret_key;
};

void InitImeConfig();
void InvalidateImeConfigWriteTime();
void NotifyImeServerConfigChanged();
void NotifyImeServerCandidateSkinRefresh();
void NotifyImeServerInputSchemeChanged();
// 请求输入法后台进程重启（由 Watchdog 拉起）。返回是否成功送达。
bool NotifyImeServerRestart();
// 请求输入法后台进程以 stop exit code 退出（Watchdog 一起退出）。导入备份前用。
bool NotifyImeServerStopForBackup();
// 升级用：以新版模板为骨架重建配置。用户改过的值（与 baseline 中的旧默认值不同）保留，
// 其余跟随新默认值；模板里没有的旧键被丢弃。baseline 为空时一律保留用户值。
std::string MergeConfigIntoTemplate(const std::string &template_text, const std::string &user_text,
                                    const std::string &baseline_text);
bool ReloadImeConfigIfChanged();

// Identifies the loaded config: two equal revisions hold the same file contents.
struct ImeConfigRevision
{
    std::optional<uint64_t> content;
    std::optional<std::filesystem::file_time_type> provider_store;

    bool operator==(const ImeConfigRevision &other) const
    {
        return content == other.content && provider_store == other.provider_store;
    }
};
// Runs read while no reload is in progress and says which load it saw.
ImeConfigRevision ReadLoadedImeConfig(const std::function<void()> &read);
const std::filesystem::path &GetImeConfigPath();
const std::string &GetConfiguredSessionBackend();
int GetConfiguredCandidatePageSize();
bool SetConfiguredCandidatePageSize(int page_size);
const std::string &GetConfiguredCandidateFont();
bool SetConfiguredCandidateFont(const std::string &font);
const std::string &GetConfiguredCandidateEnglishFont();
bool SetConfiguredCandidateEnglishFont(const std::string &font);
const std::string &GetConfiguredCandidateDefaultFont();
const std::vector<std::string> &GetConfiguredCandidateFallbackFonts();
bool SetConfiguredCandidateFallbackFonts(const std::vector<std::string> &fonts);
std::vector<std::string> GetConfiguredCandidateFallbackFontFamilies();
bool SetConfiguredCandidateDefaultFont(const std::string &font);
int GetConfiguredCandidateFontSize();
bool SetConfiguredCandidateFontSize(int font_size);
int GetConfiguredCandidateWindowPreeditFontSize();
bool SetConfiguredCandidateWindowPreeditFontSize(int font_size);
// 候选译文（含音标）的字体与字号。字体为空跟随候选窗主字体；字号 0 为自动（候选字号的 78%）。
const std::string &GetConfiguredCandidateTranslationFont();
bool SetConfiguredCandidateTranslationFont(const std::string &font);
int GetConfiguredCandidateTranslationFontSize();
bool SetConfiguredCandidateTranslationFontSize(int font_size);
bool GetConfiguredDiagnosticLogEnabled();
bool SetConfiguredDiagnosticLogEnabled(bool enabled);
bool GetConfiguredTsfDiagnosticLogEnabled();
bool SetConfiguredTsfDiagnosticLogEnabled(bool enabled);
// 本机输入统计总开关，默认关闭：关闭时 Server 不创建也不写 stats.db。
bool GetConfiguredStatisticsEnabled();
bool SetConfiguredStatisticsEnabled(bool enabled);
// 统计保留策略：forever|30d|90d|180d|365d，默认 forever。缺键或非法值一律回落
// forever——坏配置绝不能导致自动清理误删数据；setter 校验枚举才落盘。
const std::string &GetConfiguredStatisticsRetention();
bool SetConfiguredStatisticsRetention(const std::string &retention);
const std::string &GetConfiguredCandidateTextColor();
bool SetConfiguredCandidateTextColor(const std::string &color);
const std::string &GetConfiguredFirstCandidateTextColor();
bool SetConfiguredFirstCandidateTextColor(const std::string &color);
bool GetConfiguredFirstCandidateBackground();
bool SetConfiguredFirstCandidateBackground(bool enabled);
// Installed font family names for settings dropdowns (cached after first call).
const std::vector<std::string> &GetSystemFontFamilies();
// 返回 DirectWrite 系统字体集合能按名找到的族名：集合里已有的名字原样返回，
// 旧配置里的 GDI 字面名（例如 "Family W03"）换成对应的族名。解析失败时返回原值。
std::string ResolveSystemFontFamilyForCss(const std::string &font);
SchemeType GetConfiguredInputScheme();
// The Chinese scheme is preserved while Japanese mode is active.
SchemeType GetConfiguredActiveInputScheme();
std::string GetConfiguredInputSchemeName();
bool SetConfiguredInputScheme(const std::string &scheme);
bool IsZhuyinDictionaryAvailable();
const std::string &GetConfiguredInputMode();
bool SetConfiguredInputMode(const std::string &mode);
FanyImeMultilingualInput::Target GetConfiguredLanguageSwitchTarget();
bool SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target target);
// Runtime language during target switching; the saved preference remains GetConfiguredInputMode().
const std::string &GetActiveInputMode();
// Changes memory only. The key handler applies the session and publishes in request order.
bool SetActiveInputMode(const std::string &mode, bool direct_shortcut = false);
const std::string &GetConfiguredJapaneseSchema();
bool SetConfiguredJapaneseSchema(const std::string &schema);
bool GetConfiguredJapaneseEditByKana();
bool SetConfiguredJapaneseEditByKana(bool enabled);
// 日语组字时逗号 / 句点翻页（input.japanese_comma_period_paging，默认关）。Active 还要求通用的
// general.paging_comma_period 开启；设置页读写的是开关本身。
bool GetConfiguredJapaneseCommaPeriodPaging();
bool SetConfiguredJapaneseCommaPeriodPaging(bool enabled);
bool JapaneseCommaPeriodPagingActive();
bool GetConfiguredJapaneseBracketCandidates();
bool SetConfiguredJapaneseBracketCandidates(bool enabled);
japanese::PreeditStyle GetConfiguredJapanesePreeditStyle(bool candidate_window);
bool SetConfiguredJapanesePreeditStyle(bool candidate_window, const std::string &value);
const std::string &GetConfiguredCharacterSet();
bool SetConfiguredCharacterSet(const std::string &character_set);
bool GetConfiguredJapaneseShortcutEnabled();
bool SetConfiguredJapaneseShortcutEnabled(bool enabled);
bool GetConfiguredCharacterSetShortcutEnabled();
bool SetConfiguredCharacterSetShortcutEnabled(bool enabled);
// Shift+Enter commits the converted spelling under the Shuangpin scheme. Turning it off
// leaves the chord to the plain Enter path, which commits the raw input.
bool GetConfiguredPinyinCommitShortcutEnabled();
bool SetConfiguredPinyinCommitShortcutEnabled(bool enabled);
// "chinese" | "english" — default CN/EN when activating this IME.
const std::string &GetConfiguredDefaultImeMode();
bool SetConfiguredDefaultImeMode(const std::string &mode);
// "app" | "global" — per-app memory vs unified CN/EN across apps.
const std::string &GetConfiguredImeModeScope();
bool SetConfiguredImeModeScope(const std::string &scope);
bool IsConfiguredImeModeScopeGlobal();
bool GetConfiguredSwitchLanguageShiftEnabled();
bool SetConfiguredSwitchLanguageShiftEnabled(bool enabled);
bool GetConfiguredSwitchLanguageCtrlEnabled();
bool SetConfiguredSwitchLanguageCtrlEnabled(bool enabled);
bool GetConfiguredSwitchLanguageCtrlAltSpaceEnabled();
bool SetConfiguredSwitchLanguageCtrlAltSpaceEnabled(bool enabled);
using InputStateShortcutValues = std::array<std::string, FanyImeInputStateShortcuts::Definitions.size()>;
// Views over values for the contract's Validate/Resolve; valid while values lives.
inline FanyImeInputStateShortcuts::Values InputStateShortcutViews(const InputStateShortcutValues &values)
{
    FanyImeInputStateShortcuts::Values views;
    for (std::size_t i = 0; i < views.size(); ++i)
        views[i] = values[i];
    return views;
}
const InputStateShortcutValues &GetConfiguredInputStateShortcuts();
bool SetConfiguredInputStateShortcut(std::size_t index, const std::string &binding);
const std::string &GetConfiguredShuangpinSchema();
// 当前双拼方案是否把 ing 放在分号键上（微软、搜狗、紫光），此时分号在音节第二位是输入键。
bool IsConfiguredShuangpinSemicolonFinal();
// 内置方案名，或 custom/<文件名> 形式的自定义方案；自定义方案要能解析通过才会写入。
bool SetConfiguredShuangpinSchema(const std::string &schema);
// 用户放在 <数据目录>/shuangpin/custom/*.toml 的自定义双拼，每次调用都重新扫描和解析。
// 解析失败的文件也列出来，error 写明原因，设置页据此把它显示成不可选。
struct CustomShuangpinSchemaInfo
{
    std::string schema;
    std::string name;
    std::string name_en;
    std::string error;
};
std::vector<CustomShuangpinSchemaInfo> GetCustomShuangpinSchemas();
// UTF-8 path of the folder GetCustomShuangpinSchemas scans.
std::string GetCustomShuangpinDirectory();
// 把一份自定义双拼 TOML 文本解析成 profile（profile.name 取 schema）。errors 为空才算成功。
struct ParsedCustomShuangpin
{
    std::string name;
    std::string name_en;
    ShuangpinProfile profile;
    std::vector<std::string> errors;
};
ParsedCustomShuangpin ParseCustomShuangpinSchema(const std::string &toml_text, const std::string &schema);
const std::string &GetConfiguredWubiSchema();
bool SetConfiguredWubiSchema(const std::string &schema);
// 五笔拼音混输：独立开关，同一串字母同时给五笔码表和全拼。
bool GetConfiguredWubiMixedPinyin();
bool SetConfiguredWubiMixedPinyin(bool enabled);
// 混输时在拼音候选后显示该词的五笔全码（学五笔用），只影响候选窗注解。
bool GetConfiguredWubiCodeHint();
bool SetConfiguredWubiCodeHint(bool enabled);
// 造词时 Esc 只清未选拼音、保留已选词（小狼毫风格）；关闭时 Esc 直接整体取消。
bool GetConfiguredEscapeKeepsSelectedWord();
bool SetConfiguredEscapeKeepsSelectedWord(bool enabled);
bool GetConfiguredEnterLearnsEnglishWord();
bool SetConfiguredEnterLearnsEnglishWord(bool enabled);
bool GetConfiguredEnglishCommitWithSpace();
bool SetConfiguredEnglishCommitWithSpace(bool enabled);
// 汉字与 ASCII 英文字母/数字相邻上屏时补半角空格（input.chinese_ascii_spacing）。上屏文字与文档
// 前后文字的交界由 TSF 读文档处理（ChineseAsciiSpacingChanged 告诉它开关），Server 只管同一次上屏内部。
bool GetConfiguredChineseAsciiSpacing();
bool SetConfiguredChineseAsciiSpacing(bool enabled);
// 开着上面的开关时，一条候选内部的汉字与 ASCII 字母/数字也隔开（input.chinese_ascii_spacing_within_word）。
bool GetConfiguredChineseAsciiSpacingWithinWord();
bool SetConfiguredChineseAsciiSpacingWithinWord(bool enabled);
// ChineseAsciiSpacingChanged 的载荷：开关开着是 "1"，否则 "0"。
std::wstring FormatChineseAsciiSpacingWorkerPayload();
// 二三候选键，三组可以同时开，默认都关：; 与 '（input.second_third_semicolon_quote）、左右 Shift
// （input.second_third_shift）、左右 Ctrl（input.second_third_ctrl）。规则与生效条件见
// engine/contracts/candidate_select_keys.h。「; 与 '」与分号辅助码引导键互斥，见
// IsConfiguredSemicolonHelpcodeLeaderInUse：勾上时一并撤下生效的分号引导键。
bool GetConfiguredSecondThirdSemicolonQuote();
bool SetConfiguredSecondThirdSemicolonQuote(bool enabled);
bool GetConfiguredSecondThirdShift();
bool SetConfiguredSecondThirdShift(bool enabled);
bool GetConfiguredSecondThirdCtrl();
bool SetConfiguredSecondThirdCtrl(bool enabled);
// 全拼下单引号也选第三候选（input.quanpin_quote_selects_third）。关着时全拼的单引号仍是隔音符。
bool GetConfiguredQuanpinQuoteSelectsThird();
bool SetConfiguredQuanpinQuoteSelectsThird(bool enabled);
// CandidateSelectKeysChanged 的载荷（FanyImeCandidateSelectKeys::PayloadFor）：此刻生效的键，日语、注音方案下为 "0"。
std::wstring FormatCandidateSelectKeysWorkerPayload();
// 五笔 z 键角色："off" | "wildcard"。混输已拆成独立开关，这里只剩通配两态。
const std::string &GetConfiguredWubiZMode();
bool SetConfiguredWubiZMode(const std::string &mode);
// 四码唯一时第四键落下即上屏。关闭后候选窗停留，与顶字开关互不依赖。
bool GetConfiguredWubiFourCodeAutoCommit();
bool SetConfiguredWubiFourCodeAutoCommit(bool enabled);
// 完整四码后再敲字母时上屏首选并把字母留作下一组合开头。关闭只在混输开启时生效
// （字母并入混输串）；混输关闭时字母无处容纳，仍按顶字上屏，保证多敲的键不丢。
bool GetConfiguredWubiFifthCodeTopCommit();
bool SetConfiguredWubiFifthCodeTopCommit(bool enabled);
const std::string &GetConfiguredShuangpinPreeditMode();
const std::string &GetConfiguredTsfPreeditStyle();
bool SetConfiguredTsfPreeditStyle(const std::string &style);
// 双拼方案下行内预编辑显示转换后的全拼：原始按键样式不带分词符号，拼音分词样式带。
// 开启后原始按键样式在双拼下由 Server 回包驱动，TSF 实际收到的样式见 GlobalSettings。
bool GetConfiguredTsfPreeditShuangpinQuanpin();
bool SetConfiguredTsfPreeditShuangpinQuanpin(bool enabled);
bool GetConfiguredShuangpinHelpcodeEnabled();
bool SetConfiguredShuangpinHelpcodeEnabled(bool enabled);
// 分号此刻是不是生效的双拼辅助码引导键（不看当前方案）：末尾引导键在用（末尾辅助码是引导键式，或直接辅助码下
// 开了用引导键进入末尾辅助码）且勾了分号，或句中引导键式开着且勾了分号。它与二三候选的「; 与 '」互斥：勾上
// 「; 与 '」会撤下分号引导键；反过来，下面任何一项辅助码设置让分号成了生效的引导键，就取消「; 与 '」。
bool IsConfiguredSemicolonHelpcodeLeaderInUse();
// 双拼末尾辅助码直接触发（helpcode.shuangpin_helpcode_direct，默认开）：按输入形状认辅码。关掉后改由引导键
// 触发（间接），触发键见下。
bool GetConfiguredShuangpinHelpcodeDirect();
bool SetConfiguredShuangpinHelpcodeDirect(bool enabled);
// 双拼末尾辅助码（间接）的触发键，可多选：反引号（helpcode.shuangpin_helpcode_trigger_backtick，默认关）、
// 分号（..._semicolon，默认开）和大写字母（..._uppercase，默认关）。取消不掉最后一个（返回 false）。与句中
// 辅助码的触发键互斥：勾上一边的某个键会取消另一边的同一个键，哪怕那是另一边最后一个键。
bool GetConfiguredShuangpinHelpcodeTriggerBacktick();
bool SetConfiguredShuangpinHelpcodeTriggerBacktick(bool enabled);
bool GetConfiguredShuangpinHelpcodeTriggerSemicolon();
bool SetConfiguredShuangpinHelpcodeTriggerSemicolon(bool enabled);
bool GetConfiguredShuangpinHelpcodeTriggerUppercase();
bool SetConfiguredShuangpinHelpcodeTriggerUppercase(bool enabled);
// 字符 ch（'`' 或 ';'）此刻是不是一个生效的末尾辅助码（间接）触发键：双拼辅助码开着、关着直接、没开直接
// 辅助码、勾了这个键，且句中辅助码没占着它（手改配置两边都勾时句中辅助码优先）。
bool IsConfiguredEndHelpcodeTrigger(wchar_t ch);
// 末尾辅助码（间接）的大写触发此刻是否生效，条件同上。
bool IsConfiguredEndHelpcodeUppercaseTrigger();
// EndHelpcodeTriggersChanged 的载荷（FanyImeEndHelpcode::PayloadFor）：当前方案是双拼时上面三项生效的位。
std::wstring FormatEndHelpcodeTriggersWorkerPayload();
// 双拼句中辅助码（helpcode.shuangpin_mid_sentence_helpcode），默认关闭。
bool GetConfiguredShuangpinMidSentenceHelpcodeEnabled();
bool SetConfiguredShuangpinMidSentenceHelpcodeEnabled(bool enabled);
// 句中辅助码的触发键，可多选：反引号（helpcode.shuangpin_mid_sentence_helpcode_backtick，默认开）
// 和分号（helpcode.shuangpin_mid_sentence_helpcode_semicolon，默认关）。与末尾辅助码（间接）的触发键互斥，
// 规则同 SetConfiguredShuangpinHelpcodeTriggerBacktick。
bool GetConfiguredShuangpinMidSentenceHelpcodeBacktick();
bool SetConfiguredShuangpinMidSentenceHelpcodeBacktick(bool enabled);
bool GetConfiguredShuangpinMidSentenceHelpcodeSemicolon();
bool SetConfiguredShuangpinMidSentenceHelpcodeSemicolon(bool enabled);
// 第三种触发：完整音节后的大写字母（helpcode.shuangpin_mid_sentence_helpcode_uppercase，默认关），相当于
// 「反引号 + 这个字母」，第二码仍要大写。规则见 engine/contracts/mid_sentence_helpcode.h。
bool GetConfiguredShuangpinMidSentenceHelpcodeUppercase();
bool SetConfiguredShuangpinMidSentenceHelpcodeUppercase(bool enabled);
// 大写触发此刻是否生效：句中辅助码开着、勾了大写、没开直接辅助码。
bool IsConfiguredMidSentenceHelpcodeUppercaseTrigger();
// MidSentenceHelpcodeUppercaseChanged 的载荷："1" 表示大写触发生效且当前方案是双拼。
std::wstring FormatMidSentenceHelpcodeUppercaseWorkerPayload();
// 字符 ch（'`' 或 ';'）此刻是不是一个开着的句中辅助码触发键：总开关开着且勾了这个键。
bool IsConfiguredMidSentenceHelpcodeTrigger(wchar_t ch);
// MidSentenceHelpcodeChanged 的载荷："1" 表示开关开着、勾了反引号且当前方案是双拼。
std::wstring FormatMidSentenceHelpcodeWorkerPayload();
// MidSentenceHelpcodeSemicolonChanged 的载荷：同上，换成分号。
std::wstring FormatMidSentenceHelpcodeSemicolonWorkerPayload();
// 双拼直接辅助码（helpcode.shuangpin_direct_helpcode，万象式，不要引导键），默认关闭。开着时句中辅助码的
// 触发键一律不生效（IsConfiguredMidSentenceHelpcodeTrigger 返回 false），末尾单码/双码辅助也让位给它。
bool GetConfiguredShuangpinDirectHelpcodeEnabled();
bool SetConfiguredShuangpinDirectHelpcodeEnabled(bool enabled);
// 直接辅助码在句中用什么结束四码，可多选、至少留一个：补 /（helpcode.shuangpin_direct_helpcode_slash，默认开）
// 和第二位辅码大写（helpcode.shuangpin_direct_helpcode_uppercase，默认关）。
bool GetConfiguredShuangpinDirectHelpcodeSlash();
bool SetConfiguredShuangpinDirectHelpcodeSlash(bool enabled);
bool GetConfiguredShuangpinDirectHelpcodeUppercase();
bool SetConfiguredShuangpinDirectHelpcodeUppercase(bool enabled);
// DirectHelpcodeChanged 的载荷（FanyImeDirectHelpcode::PayloadFor）："0" 表示开关关着或当前方案不是双拼，
// "1" 开着且勾了 /，"2" 开着但没勾 /。
std::wstring FormatDirectHelpcodeWorkerPayload();
// 直接辅助码下用 ; 进入末尾辅助码（helpcode.shuangpin_direct_helpcode_end_trigger，默认关），规则见
// FanyImeDirectHelpcode::AcceptsEndTriggerAt。
bool GetConfiguredShuangpinDirectHelpcodeEndTrigger();
bool SetConfiguredShuangpinDirectHelpcodeEndTrigger(bool enabled);
// 此刻是否生效：直接辅助码和这个开关都开着，且当前方案是双拼。引导键是末尾辅助码设置里勾了的反引号、分号。
bool IsConfiguredDirectHelpcodeEndTriggerActive();
// 字符 ch（'`' 或 ';'）此刻是不是直接辅助码下进入末尾辅助码的引导键：上面生效，且末尾辅助码设置里勾了这个键。
bool IsConfiguredDirectHelpcodeEndTriggerKey(wchar_t ch);
// DirectHelpcodeEndTriggerChanged 的载荷（FanyImeEndHelpcode::PayloadFor，不带大写位）：此刻生效的引导键。
std::wstring FormatDirectHelpcodeEndTriggerWorkerPayload();
const std::string &GetConfiguredShuangpinHelpcodeSchema();
bool SetConfiguredShuangpinHelpcodeSchema(const std::string &schema);
bool GetConfiguredQuanpinHelpcodeEnabled();
bool SetConfiguredQuanpinHelpcodeEnabled(bool enabled);
// 翻页键触发辅助码（helpcode.paging_helpcode_*，默认都关），按翻页键分组各一个开关，group 取
// FanyImePagingHelpcode::kMinusEqual 等单个分组位。与末尾、句中、直接辅助码的触发方式独立，可以同时开着。
bool GetConfiguredPagingHelpcodeGroup(unsigned group);
bool SetConfiguredPagingHelpcodeGroup(unsigned group, bool enabled);
// 此刻生效的分组：开关开着、这一组翻页键本身也开着（general.paging_*），且当前方案有辅码可筛（双拼开着双拼
// 辅助码或直接辅助码，全拼开着全拼辅助码）。其余方案为 0。
unsigned GetConfiguredPagingHelpcodeActiveGroups();
// 虚拟键 virtual_key 是不是此刻生效的触发翻页键。
bool IsConfiguredPagingHelpcodeKey(unsigned virtual_key);
// PagingHelpcodeKeysChanged 的载荷（FanyImePagingHelpcode::PayloadFor）：上面生效的分组。
std::wstring FormatPagingHelpcodeWorkerPayload();
bool GetConfiguredQuanpinAutocorrectTransposition();
bool SetConfiguredQuanpinAutocorrectTransposition(bool enabled);
bool GetConfiguredQuanpinAutocorrectNeighbor();
bool SetConfiguredQuanpinAutocorrectNeighbor(bool enabled);
bool GetConfiguredQuanpinAutocorrectDeletion();
bool SetConfiguredQuanpinAutocorrectDeletion(bool enabled);
bool GetConfiguredQuanpinAutocorrectInsertion();
bool SetConfiguredQuanpinAutocorrectInsertion(bool enabled);
bool GetConfiguredQuanpinAutocorrectMarker();
bool SetConfiguredQuanpinAutocorrectMarker(bool enabled);
// Fuzzy pinyin rules are flat [input] booleans ("fuzzy_z_zh", ...) so the settings page can
// bind them per key and the upgrade merge keeps user choices per key. Callers get the
// synthesized engine options and never touch the bitmask themselves.
// The master switch ("fuzzy_pinyin") gates GetConfiguredFuzzyPinyinOptions only: sessions see
// all-zero rules while it is off, but the stored rule choices stay intact so flipping it back
// on restores them.
// First enable seeds: SetConfiguredFuzzyPinyinEnabled(true) while the internal marker key
// "fuzzy_seeded" is still false batch-writes all 11 rules true plus the marker in one atomic
// file write. Later toggles only touch the master switch, so a user's pruned selection
// survives disable/enable cycles; the marker also prevents re-seeding an intentionally empty
// selection. The marker is never sent to the settings page.
bool GetConfiguredFuzzyPinyinEnabled();
bool SetConfiguredFuzzyPinyinEnabled(bool enabled);
metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinOptions();
// Rule bits without the master gate, for the settings snapshot: checkboxes must show the
// stored choices even while the master switch is off.
metasequoia::FuzzyPinyinOptions GetConfiguredFuzzyPinyinRuleStates();
// key is the config key without section, e.g. "fuzzy_n_l"; unknown keys return false.
bool SetConfiguredFuzzyPinyinRule(const std::string &key, bool enabled);
// Whether fuzzy pinyin candidates mark characters whose reading differs from the typed code with
// their canonical spelling. On by default; display-only and independent of the master switch.
bool GetConfiguredFuzzyPinyinHint();
bool SetConfiguredFuzzyPinyinHint(bool enabled);
const std::string &GetConfiguredQuanpinHelpcodeSchema();
bool SetConfiguredQuanpinHelpcodeSchema(const std::string &schema);
// User helpcode tables under <data>/helpcodes/custom, rescanned on every call so a file dropped
// there shows up the next time the settings page asks. Names fall back to the file stem.
struct CustomHelpcodeSchemaInfo
{
    std::string schema;
    std::string name;
    std::string name_en;
};
std::vector<CustomHelpcodeSchemaInfo> GetCustomHelpcodeSchemas();
// UTF-8 path of the folder GetCustomHelpcodeSchemas scans.
std::string GetCustomHelpcodeDirectory();
bool GetConfiguredShowShuangpinHelpcodeInCandidateWindow();
bool SetConfiguredShowShuangpinHelpcodeInCandidateWindow(bool enabled);
// 双拼候选此刻是否带辅码提示：勾了显示，且末尾、句中（引导键或直接）任意一种辅助码开着。
bool IsConfiguredShuangpinHelpcodeHintShown();
bool GetConfiguredShowQuanpinHelpcodeInCandidateWindow();
bool SetConfiguredShowQuanpinHelpcodeInCandidateWindow(bool enabled);
bool GetConfiguredFloatingToolbarEnabled();
bool SetConfiguredFloatingToolbarEnabled(bool enabled);
bool GetConfiguredCaretStateIndicatorEnabled();
bool SetConfiguredCaretStateIndicatorEnabled(bool enabled);
// Also announce the current mode when focus moves into another text field,
// in the same window or another one. Only meaningful while the indicator
// itself is enabled.
bool GetConfiguredCaretStateIndicatorOnFocus();
bool SetConfiguredCaretStateIndicatorOnFocus(bool enabled);
const std::string &GetConfiguredCaretStateIndicatorPosition();
bool SetConfiguredCaretStateIndicatorPosition(const std::string &position);
struct FloatingToolbarItemsConfig
{
    bool fullwidth = true;
    bool punctuation = true;
    bool character_set = true;
    bool emoji = true;
    bool screen_keyboard = false;
    bool handwriting = false;
    bool settings = true;
};
const FloatingToolbarItemsConfig &GetConfiguredFloatingToolbarItems();
bool SetConfiguredFloatingToolbarItemEnabled(const std::string &item, bool enabled);
// User scale independent of system DPI (0.75 / 1.0 / 1.25 / 1.5).
double GetConfiguredFloatingToolbarScale();
bool SetConfiguredFloatingToolbarScale(double scale);
// Icon box size in CSS px before user scale (16–28, default 24).
int GetConfiguredFloatingToolbarFontSize();
bool SetConfiguredFloatingToolbarFontSize(int font_size);
// Fade the toolbar out after it has been shown this many seconds (1–60,
// default 5) without hover; a CN/EN-style state change shows it again.
bool GetConfiguredFloatingToolbarAutoHide();
bool SetConfiguredFloatingToolbarAutoHide(bool enabled);
int GetConfiguredFloatingToolbarAutoHideDelay();
bool SetConfiguredFloatingToolbarAutoHideDelay(int seconds);
// Draw the toolbar's drop shadow (default on). Either way the bar itself can
// sit flush with a screen edge; the shadow margin may hang off the screen.
bool GetConfiguredFloatingToolbarShadow();
bool SetConfiguredFloatingToolbarShadow(bool enabled);
// Where the user last dropped the toolbar: top-left of the visible bar (shadow
// margin excluded) in physical screen pixels. Returns false when nothing is
// recorded ([] or a malformed value), which keeps the bottom-right default.
bool GetConfiguredFloatingToolbarPosition(int &x, int &y);
bool SetConfiguredFloatingToolbarPosition(int x, int y);
bool GetConfiguredEnglishCandidatesEnabled();
bool SetConfiguredEnglishCandidatesEnabled(bool enabled);
// 中文候选的译文（译成 tencent_tmt.target_language）。
bool GetConfiguredCandidateTranslationsEnabled();
bool SetConfiguredCandidateTranslationsEnabled(bool enabled);
// 英文候选的译文（英文候选模式与中文里混输的英文，译成 translation.english_target_language）。
bool GetConfiguredEnglishCandidateTranslationsEnabled();
bool SetConfiguredEnglishCandidateTranslationsEnabled(bool enabled);
bool GetConfiguredCandidateTranslationShowPos();
bool SetConfiguredCandidateTranslationShowPos(bool show);
bool GetConfiguredCandidateTranslationSingleSense();
bool SetConfiguredCandidateTranslationSingleSense(bool single);
// 英文候选（含中文候选里混输的英文）译文的显示方式，与上面中文候选那一套分开设。
bool GetConfiguredEnglishCandidateTranslationShowPos();
bool SetConfiguredEnglishCandidateTranslationShowPos(bool show);
bool GetConfiguredEnglishCandidateTranslationSingleSense();
bool SetConfiguredEnglishCandidateTranslationSingleSense(bool single);
// 音标（english.db 的 en_ipa，由 CMUdict 转写）：中文候选那边只在目标语种是英语时生效，
// 标的是英文译文的音标；英文候选那边标候选词本身的音标，不依赖英文候选翻译开关。
bool GetConfiguredCandidateTranslationPhonetics();
bool SetConfiguredCandidateTranslationPhonetics(bool show);
bool GetConfiguredEnglishCandidatePhonetics();
bool SetConfiguredEnglishCandidatePhonetics(bool show);
int GetConfiguredEnglishMixedInputMinChars();
bool SetConfiguredEnglishMixedInputMinChars(int min_chars);
int GetConfiguredEnglishMixedInputFirstPageCount();
bool SetConfiguredEnglishMixedInputFirstPageCount(int count);
bool GetConfiguredEmojiMixedInputEnabled();
bool SetConfiguredEmojiMixedInputEnabled(bool enabled);
bool GetConfiguredKaomojiMixedInputEnabled();
bool SetConfiguredKaomojiMixedInputEnabled(bool enabled);
// 全拼/双拼里输入恰好等于某个符号编码（alpha、szq、xl）时，把符号混进候选。
bool GetConfiguredSymbolMixedInputEnabled();
bool SetConfiguredSymbolMixedInputEnabled(bool enabled);
bool GetConfiguredCloudCandidatesEnabled();
bool SetConfiguredCloudCandidatesEnabled(bool enabled);
// 整句候选来源与去重补位开关（[association] 段），默认全关。
bool GetConfiguredAssocSentenceWordLattice();
bool SetConfiguredAssocSentenceWordLattice(bool enabled);
bool GetConfiguredAssocSentenceGoogle();
bool SetConfiguredAssocSentenceGoogle(bool enabled);
bool GetConfiguredAssocSentenceNeuralDesktop();
bool SetConfiguredAssocSentenceNeuralDesktop(bool enabled);
bool GetConfiguredAssocSentenceNeuralKeyboard();
bool SetConfiguredAssocSentenceNeuralKeyboard(bool enabled);
bool GetConfiguredAssocContextCandidateRerank();
bool SetConfiguredAssocContextCandidateRerank(bool enabled);
// 长词前缀补全（#1343）：开关（prefix_completion，默认开）与首选的最少字数
// （prefix_completion_min_chars，3~8，默认 4，只在配置文件里调）合成会话选项。
bool GetConfiguredAssocPrefixCompletion();
bool SetConfiguredAssocPrefixCompletion(bool enabled);
metasequoia::PrefixCompletionOptions GetConfiguredPrefixCompletionOptions();
bool GetConfiguredAssocSentenceShowNextOnDuplicate();
bool SetConfiguredAssocSentenceShowNextOnDuplicate(bool enabled);
bool GetConfiguredAssocSentenceSourceBadge();
bool SetConfiguredAssocSentenceSourceBadge(bool enabled);
// octagram 语法模型（八股文，[association] 段）：两个机制开关进设置页，模型 id 默认留空
// = 未选择任何模型（设置页单选激活后写入），权重与六参数是配置文件里的高级调参项，不进设置页。
bool GetConfiguredAssocSentenceCollocationEnabled();
bool SetConfiguredAssocSentenceCollocationEnabled(bool enabled);
std::string GetConfiguredAssocSentenceCollocationModel();
bool SetConfiguredAssocSentenceCollocationModel(const std::string &model_id);
double GetConfiguredAssocSentenceCollocationWeight();
int GetConfiguredAssocSentenceCollocationMaxLength();
int GetConfiguredAssocSentenceCollocationMinLength();
double GetConfiguredAssocSentenceCollocationPenalty();
double GetConfiguredAssocSentenceCollocationNonPenalty();
double GetConfiguredAssocSentenceCollocationWeakPenalty();
double GetConfiguredAssocSentenceCollocationRearPenalty();
// Shift+U 部件拆字反查（U 模式）。
bool GetConfiguredRadicalModeEnabled();
bool SetConfiguredRadicalModeEnabled(bool enabled);
// 全拼/双拼里把编码精确匹配的快捷短语混进候选。
bool GetConfiguredQuickPhraseCandidatesEnabled();
bool SetConfiguredQuickPhraseCandidatesEnabled(bool enabled);
// 快捷短语参与调频：关掉后快捷短语组固定在首位，选择也不再学习。
bool GetConfiguredQuickPhraseFrequencyEnabled();
bool SetConfiguredQuickPhraseFrequencyEnabled(bool enabled);
// 候选混输总开关：关掉后英文、emoji、颜文字、快捷短语、日期时间都不再混进候选，各自的开关值保留。
bool GetConfiguredMixedCandidatesEnabled();
bool SetConfiguredMixedCandidatesEnabled(bool enabled);
// 全拼/双拼里输入 rq / sj / xq 等唤醒词时，把当前日期、时间、星期混进候选。
bool GetConfiguredDateTimeCandidatesEnabled();
bool SetConfiguredDateTimeCandidatesEnabled(bool enabled);
// 日期时间混入候选时，第三位的「📅日期」入口：选中后候选框换成全部日期格式。依附 date_time_candidates。
bool GetConfiguredDateTimeMenuEnabled();
bool SetConfiguredDateTimeMenuEnabled(bool enabled);
// 候选线程读、界面线程重载配置时写，所以按值返回。
std::string GetConfiguredDateTimeDateFormat();
bool SetConfiguredDateTimeDateFormat(const std::string &pattern);
std::string GetConfiguredDateTimeTimeFormat();
bool SetConfiguredDateTimeTimeFormat(const std::string &pattern);
bool GetConfiguredDateTimeModeEnabled();
bool SetConfiguredDateTimeModeEnabled(bool enabled);
bool GetConfiguredEmojiModeEnabled();
bool SetConfiguredEmojiModeEnabled(bool enabled);
bool GetConfiguredKaomojiModeEnabled();
bool SetConfiguredKaomojiModeEnabled(bool enabled);
// Shift+S 符号快捷输入模式。
bool GetConfiguredSymbolModeEnabled();
bool SetConfiguredSymbolModeEnabled(bool enabled);
bool GetConfiguredJianpinModeEnabled();
bool SetConfiguredJianpinModeEnabled(bool enabled);
bool GetConfiguredYModeEnabled();
bool SetConfiguredYModeEnabled(bool enabled);
bool GetConfiguredRModeEnabled();
bool SetConfiguredRModeEnabled(bool enabled);
// V 模式：数字转中文、算式计算。双拼按大写 V 触发，全拼大小写 V 都可以，规则见
// engine/contracts/v_mode_input.h。
bool GetConfiguredVModeEnabled();
bool SetConfiguredVModeEnabled(bool enabled);
// VModeChanged 的载荷："0" 关着或不是全拼/双拼/五笔，"1" 双拼或五笔（只认大写 V），
// "2" 全拼（V、v 都认）。
std::wstring FormatVModeWorkerPayload();
// 日期时间模式此刻是否开着：开关开着，且当前方案是全拼、双拼或五笔（日语模式不算）。Server 判断指定日期时间的
// 编码键与发给 TSF 的 DateTimeModeChanged 都用它，两边不会分叉。
bool IsDateTimeModeActive();
// DateTimeModeChanged 的载荷：IsDateTimeModeActive() 为真时是 "1"，否则 "0"。
std::wstring FormatDateTimeModeWorkerPayload();
bool GetConfiguredClipboardHistoryEnabled();
bool SetConfiguredClipboardHistoryEnabled(bool enabled);
bool GetConfiguredLanguageBarEnabled();
bool SetConfiguredLanguageBarEnabled(bool enabled);
bool GetConfiguredLanguageBarShowImeMode();
bool SetConfiguredLanguageBarShowImeMode(bool enabled);
bool GetConfiguredLanguageBarShowDoubleSingleByte();
bool SetConfiguredLanguageBarShowDoubleSingleByte(bool enabled);
bool GetConfiguredLanguageBarShowPunctuation();
bool SetConfiguredLanguageBarShowPunctuation(bool enabled);
// DR Dict 词典联动（[dr_dict]）。enabled 是总开关，管候选右键菜单的「查词典」；两个快捷键各自另有开关，
// 总开关关着时它们也不生效（GetConfiguredDrDictLookup*Hotkey 已经把总开关算进去了）。
bool GetConfiguredDrDictEnabled();
bool SetConfiguredDrDictEnabled(bool enabled);
bool GetConfiguredDrDictLookupCandidateHotkeySwitch();
bool SetConfiguredDrDictLookupCandidateHotkey(bool enabled);
bool GetConfiguredDrDictLookupPreeditHotkeySwitch();
bool SetConfiguredDrDictLookupPreeditHotkey(bool enabled);
bool GetConfiguredDrDictLookupCandidateHotkey();
bool GetConfiguredDrDictLookupPreeditHotkey();
// 英文候选模式里把 DR Dict 弹窗停靠在候选窗旁，显示高亮候选的词典释义；开关本身与总开关合起来的结果
// 分开取，同上。
bool GetConfiguredDrDictEnglishPopupSwitch();
bool SetConfiguredDrDictEnglishPopup(bool enabled);
bool GetConfiguredDrDictEnglishPopup();
bool GetConfiguredPagingMinusEqualEnabled();
bool SetConfiguredPagingMinusEqualEnabled(bool enabled);
bool GetConfiguredPagingCommaPeriodEnabled();
bool SetConfiguredPagingCommaPeriodEnabled(bool enabled);
bool GetConfiguredPagingBracketsEnabled();
bool SetConfiguredPagingBracketsEnabled(bool enabled);
// Worker payload for PagingCommaPeriodChanged: "0|raw" / "1|pinyin" / "0|empty".
// Legacy TSF only reads data[0] as the paging flag and ignores the rest.
std::wstring FormatPagingCommaPeriodWorkerPayload();
bool GetConfiguredPagingTabEnabled();
bool SetConfiguredPagingTabEnabled(bool enabled);
bool GetConfiguredPagingPageUpDownEnabled();
bool SetConfiguredPagingPageUpDownEnabled(bool enabled);
// Mouse wheel over the candidate window. Default off: the wheel only reaches a
// never-focused NOACTIVATE host when Windows' "scroll inactive windows when I
// hover over them" is enabled, so this cannot be promised unconditionally.
bool GetConfiguredPagingMouseWheelEnabled();
bool SetConfiguredPagingMouseWheelEnabled(bool enabled);
bool GetConfiguredCandidateArrowNavigationEnabled();
bool SetConfiguredCandidateArrowNavigationEnabled(bool enabled);
// 横排候选时左右方向键移动高亮（general.candidate_horizontal_arrow_navigation），默认关；
// 只在候选窗布局为 horizontal 时生效，生效与否经 HorizontalArrowSelectionChanged 发给 TSF。
bool GetConfiguredCandidateHorizontalArrowNavigationEnabled();
bool SetConfiguredCandidateHorizontalArrowNavigationEnabled(bool enabled);
// Worker payload for HorizontalArrowSelectionChanged: "1" when the setting is on and the layout is horizontal.
std::wstring FormatHorizontalArrowSelectionWorkerPayload();
bool GetConfiguredWordToCharacterEnabled();
bool SetConfiguredWordToCharacterEnabled(bool enabled);
std::string GetConfiguredWordToCharacterKeys();
bool SetConfiguredWordToCharacterKeys(const std::string &keys);
bool GetConfiguredSmartPunctuationEnabled();
bool SetConfiguredSmartPunctuationEnabled(bool enabled);
bool GetConfiguredSmartPunctuationSpaceConvertEnabled();
bool SetConfiguredSmartPunctuationSpaceConvertEnabled(bool enabled);
bool GetConfiguredSmartPunctuationDirectDigitEnabled();
bool SetConfiguredSmartPunctuationDirectDigitEnabled(bool enabled);
bool GetConfiguredSmartPunctuationDirectLetterEnabled();
bool SetConfiguredSmartPunctuationDirectLetterEnabled(bool enabled);
bool GetConfiguredSmartPunctuationRepeatToChineseEnabled();
bool SetConfiguredSmartPunctuationRepeatToChineseEnabled(bool enabled);
bool GetConfiguredPairedPunctuationEnabled();
bool SetConfiguredPairedPunctuationEnabled(bool enabled);
// 按语言记忆全半角（input.fullwidth_follows_language）：开启后切换语言时使用
// 中文/日文各自的记忆值（默认都是半角），英文始终半角。经 TSF Worker 同步。
bool GetConfiguredFullwidthFollowsLanguage();
bool SetConfiguredFullwidthFollowsLanguage(bool enabled);
// 按语言记忆的宽度值；默认半角。输入中手动切换全半角时会更新对应语言的记忆值。
bool GetConfiguredChineseFullwidth();
bool SetConfiguredChineseFullwidth(bool enabled);
bool GetConfiguredJapaneseFullwidth();
bool SetConfiguredJapaneseFullwidth(bool enabled);
// FullwidthFollowsLanguageChanged 的载荷，三位 "0"/"1"：总开关、中文记忆、日文记忆。
std::wstring FormatFullwidthFollowsLanguageWorkerPayload();
// 离开输入（切换窗口、点到输入区外、宿主结束或切走输入法）时是否删掉还没选词的拼音（input.discard_spelling_on_blur）。
// 默认关：拼音留在原处。经 DiscardSpellingOnBlurChanged 告诉 TSF。
bool GetConfiguredDiscardSpellingOnBlurEnabled();
bool SetConfiguredDiscardSpellingOnBlurEnabled(bool enabled);
// 顿号自定义：中文标点下 \（input.enumeration_comma_backslash）和 /（input.enumeration_comma_slash）是否出「、」，
// 新装默认都开（升级用户的 / 由模板合并补成关），至少留一个，关掉最后一个的写入不收。
bool GetConfiguredEnumerationCommaBackslashEnabled();
bool SetConfiguredEnumerationCommaBackslashEnabled(bool enabled);
bool GetConfiguredEnumerationCommaSlashEnabled();
bool SetConfiguredEnumerationCommaSlashEnabled(bool enabled);
// Worker payload for EnumerationCommaKeysChanged (FanyImeEnumerationComma::PayloadFor).
std::wstring FormatEnumerationCommaWorkerPayload();
// "follow" | "chinese" | "english" — punctuation stays put when switching CN/EN.
const std::string &GetConfiguredPunctuationLock();
bool SetConfiguredPunctuationLock(const std::string &lock);
// Worker payload for PunctuationLockChanged: "0" follow / "1" Chinese / "2" English.
std::wstring FormatPunctuationLockWorkerPayload();
const std::string &GetConfiguredCandidateWindowLayout();
bool SetConfiguredCandidateWindowLayout(const std::string &layout);
bool GetConfiguredCandidateWindowFollowCursor();
bool SetConfiguredCandidateWindowFollowCursor(bool enabled);
// 候选框严格按文字宽度收紧；与皮肤 skin.toml 的 fit_content 取或，任一打开即生效。
bool GetConfiguredCandidateWindowFitContent();
bool SetConfiguredCandidateWindowFitContent(bool enabled);
// 横排强制单行：候选框最宽放开到当前屏幕宽度（默认半屏），超出才换行；竖排不受影响。
bool GetConfiguredCandidateWindowSingleLine();
bool SetConfiguredCandidateWindowSingleLine(bool enabled);
// 横排固定宽度：候选框宽度始终是当前屏幕宽度的 ratio 倍，一行放不下的候选挪到下一页，
// page_size 只作每页个数的上限。竖排不受影响。
inline constexpr double kCandidateWindowFixedWidthRatioMin = 0.125;
inline constexpr double kCandidateWindowFixedWidthRatioMax = 0.75;
inline constexpr double kCandidateWindowFixedWidthRatioDefault = 0.25;
bool GetConfiguredCandidateWindowFixedWidth();
bool SetConfiguredCandidateWindowFixedWidth(bool enabled);
double GetConfiguredCandidateWindowFixedWidthRatio();
bool SetConfiguredCandidateWindowFixedWidthRatio(double ratio);
// 横排且开了固定宽度：分页按界面量出的每页实际个数走。
bool CandidateWindowFixedWidthActive();
// 竖排固定高度：候选框高度始终是当前屏幕高度的 ratio 倍，候选少时下方留空，放不下的候选挪到下一页，
// page_size 只作每页个数的上限。横排不受影响。
inline constexpr double kCandidateWindowFixedHeightRatioMin = 0.125;
inline constexpr double kCandidateWindowFixedHeightRatioMax = 0.75;
inline constexpr double kCandidateWindowFixedHeightRatioDefault = 0.375;
bool GetConfiguredCandidateWindowFixedHeight();
bool SetConfiguredCandidateWindowFixedHeight(bool enabled);
double GetConfiguredCandidateWindowFixedHeightRatio();
bool SetConfiguredCandidateWindowFixedHeightRatio(double ratio);
// AI 联想候选词的来源徽标样式（"robot" | "whale"），出厂 "robot"（🤖）。
const std::string &GetConfiguredCandidateAiBadgeStyle();
bool SetConfiguredCandidateAiBadgeStyle(const std::string &style);
// 设置窗口关闭后隐藏驻留多久再退出进程：
// "off" | "1m" | "5m" | "10m" | "30m" | "60m" | "forever"，默认 "10m"。
const std::string &GetConfiguredSettingsWindowLinger();
bool SetConfiguredSettingsWindowLinger(const std::string &linger);
// 设置窗口的齿轮启动画面，出厂开启。
bool GetConfiguredSettingsLaunchAnimation();
bool SetConfiguredSettingsLaunchAnimation(bool enabled);
// 设置窗口是否用繁体显示（只影响设置进程，下次打开设置窗口时生效）。
bool GetConfiguredSettingsTraditional();
bool SetConfiguredSettingsTraditional(bool enabled);
// 发现新版本时由后台自动下载安装包并校验 SHA256，出厂关闭。
bool GetConfiguredAutoDownloadUpdate();
bool SetConfiguredAutoDownloadUpdate(bool enabled);
// "fluent" | "wechat" | "wechat_scroll" | "graphite" | "willow_green" | "autumn_osmanthus" | "microsoft"
// — candidate-window and floating-toolbar skin.
const std::string &GetConfiguredCandidateSkin();
bool SetConfiguredCandidateSkin(const std::string &skin);
const std::string &GetConfiguredCandidateWindowPreeditStyle();
bool SetConfiguredCandidateWindowPreeditStyle(const std::string &style);
// 双拼方案下候选窗预编辑显示转换后的全拼分词。
bool GetConfiguredCandidateWindowPreeditShuangpinQuanpin();
bool SetConfiguredCandidateWindowPreeditShuangpinQuanpin(bool enabled);
const std::string &GetConfiguredThemeMode();
bool SetConfiguredThemeMode(const std::string &mode);
const std::string &GetConfiguredThemeSettings();
bool SetConfiguredThemeSettings(const std::string &theme);
const std::string &GetConfiguredThemeCand();
bool SetConfiguredThemeCand(const std::string &theme);
const std::string &GetConfiguredThemeFtb();
bool SetConfiguredThemeFtb(const std::string &theme);
const std::string &GetConfiguredThemeMenu();
bool SetConfiguredThemeMenu(const std::string &theme);
const std::string &GetConfiguredThemeEmoji();
bool SetConfiguredThemeEmoji(const std::string &theme);
const std::string &GetConfiguredThemeScreenKeyboard();
bool SetConfiguredThemeScreenKeyboard(const std::string &theme);
const std::string &GetConfiguredThemeHandwriting();
bool SetConfiguredThemeHandwriting(const std::string &theme);
const std::string &GetConfiguredThemeVoice();
bool SetConfiguredThemeVoice(const std::string &theme);
// Resolve effective "dark" / "light" for a surface override ("follow" | "dark" | "light").
std::string ResolveConfiguredTheme(const std::string &surface_theme);
bool IsSystemAppsLightTheme();
// Returns a snapshot by value: the backing config is rewritten by the IPC worker thread while the voice control thread
// and the low-level keyboard hook read it, so callers must never hold a reference into it.
VoiceInputConfig GetConfiguredVoiceInput();
bool SetConfiguredVoiceInputString(const std::string &key, const std::string &value);
bool SetConfiguredVoiceInputBool(const std::string &key, bool value);
bool SetConfiguredVoiceInputInt(const std::string &key, int value);
const AiAssistantConfig &GetConfiguredAiAssistant();
// Replaces the whole provider registry (settings page "save providers"). Persists the store,
// keeps the active provider valid (falls back to the first entry when it disappeared) and
// re-resolves the active endpoint/model/token.
bool SetAiAssistantProviders(const std::vector<AiAssistant::AiProvider> &entries);
const TencentTmtConfig &GetConfiguredTencentTmt();
bool SetConfiguredTencentTmtString(const std::string &key, const std::string &value);
const CustomTranslationConfig &GetConfiguredCustomTranslation();
bool SetConfiguredCustomTranslationBool(const std::string &key, bool value);
bool SetConfiguredCustomTranslationString(const std::string &key, const std::string &value);
const AliyunMtConfig &GetConfiguredAliyunMt();
bool SetConfiguredAliyunMtBool(const std::string &key, bool value);
bool SetConfiguredAliyunMtString(const std::string &key, const std::string &value);
const NiuTransConfig &GetConfiguredNiuTrans();
bool SetConfiguredNiuTransBool(const std::string &key, bool value);
bool SetConfiguredNiuTransString(const std::string &key, const std::string &value);
const BilibiliTranslateConfig &GetConfiguredBilibiliTranslate();
bool SetConfiguredBilibiliTranslateString(const std::string &key, const std::string &value);
bool IsValidTranslationProvider(const std::string &provider);
// 英文候选可选的目标语种：中文，加上中文候选可选的除英语外的那些。
bool IsValidEnglishTranslationTargetLanguage(const std::string &language);
std::shared_ptr<const TranslationConfig> GetConfiguredTranslation();
// key 为 provider、english_provider 或 english_target_language。
bool SetConfiguredTranslationString(const std::string &key, const std::string &value);
// Snapshot by value: download threads and the cloud worker read it while the settings host rewrites it.
NetworkProxyConfig GetConfiguredNetworkProxy();
bool SetConfiguredNetworkString(const std::string &key, const std::string &value);
// Accepts "host:port" or "http://host:port[/]"; returns the normalized "host:port", or an empty string when the
// value is not a usable HTTP proxy (other schemes such as socks5:// are rejected: WinHTTP cannot speak them).
std::string NormalizeNetworkProxyServer(const std::string &value);
const FrequencyAdjustmentConfig &GetConfiguredFrequencyAdjustment();
bool SetConfiguredFrequencyAdjustmentString(const std::string &key, const std::string &value);
bool SetConfiguredFrequencyAdjustmentInt(const std::string &key, int value);
// [sync] 段。快照按值返回：后台上传线程与设置页会同时读它。
SyncConfig GetConfiguredSync();
bool SetConfiguredSyncBool(const std::string &key, bool value);
bool SetConfiguredSyncInt(const std::string &key, int value);
bool SetConfiguredSyncString(const std::string &key, const std::string &value);
bool SetConfiguredAiAssistantString(const std::string &key, const std::string &value);
// 按服务商写 endpoint / model：落槽位键 endpoint_<id> / model_<id>，单值键只在目标就是活动服务商时改写。
// 设置页在多提供商之间切换时用它，免得"写单值键"被当成写给后端此刻的活动服务商。
bool SetConfiguredAiAssistantProviderValue(std::string_view provider, std::string_view field, const std::string &value);
bool SetConfiguredAiAssistantBool(const std::string &key, bool value);
bool SetConfiguredAiAssistantInt(const std::string &key, int value);
