// 升级时以安装包出厂模板为骨架重建用户配置：模板合并、凭证兜底重放、损坏配置的留证与抢救，
// 以及旧 ACP 乱码目录的配置找回。
#include "config/ime_config_internal.h"
#include "utils/safe_file.h"
#include <fmt/xchar.h>
#include <Windows.h>
#include <algorithm>
#include <filesystem>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include "voice-input/voice_providers.h"

using namespace ime_config_detail;

namespace
{
// 剥掉单行 TOML 字符串两侧的引号。凭证值从不跨行，够用了。
std::string UnquoteTomlScalar(const std::string &value)
{
    if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
    {
        return value.substr(1, value.size() - 2);
    }
    return value;
}

// 用户是否真的填过这个凭证：区别于出厂占位符（<YOUR_...> / FAKESECRET_ / 空）。assignment_id 为
// MakeTomlAssignmentId 生成的 "section\x01key"。
bool AssignmentHoldsRealCredential(const std::string &assignment_id, const std::string &raw_value)
{
    const size_t separator = assignment_id.find('\x01');
    const std::string key = separator == std::string::npos ? assignment_id : assignment_id.substr(separator + 1);
    if (!IsCredentialKey(key))
    {
        return false;
    }
    return !VoiceInput::IsPlaceholderToken(UnquoteTomlScalar(raw_value));
}

// 把用户填过真值的凭证逐条重放到 text 上：有键改值，无键则在其分节里插入。幂等——重放已经等于
// 目标值的凭证不改变结果。既给正常合并兜底（新模板漏掉某个凭证键的模板漂移），也给损坏配置的抢救
// 路径兜底（整体合并失败、只能回退到出厂模板时，仍保住 token）。
std::string ReapplyRealCredentials(std::string text, const std::map<std::string, std::string> &user_values)
{
    for (const auto &entry : user_values)
    {
        if (!AssignmentHoldsRealCredential(entry.first, entry.second))
        {
            continue;
        }
        const size_t separator = entry.first.find('\x01');
        const std::string section = separator == std::string::npos ? std::string() : entry.first.substr(0, separator);
        const std::string key = separator == std::string::npos ? entry.first : entry.first.substr(separator + 1);
        if (!ReplaceTomlValuePreservingFormatting(text, section, key, entry.second))
        {
            InsertTomlValuePreservingFormatting(text, section, key, entry.second);
        }
    }
    return text;
}

// 这些键改过出厂默认值，但新默认只给新装用户：老用户的值哪怕仍等于旧默认，也是他一直在用的行为
// （辅助码、语音、翻译供应商、横竖排……），升级时按「没动过就跟随新默认」翻掉，等于替他改了设置。
// 以后改模板里某个已有键的默认值、又不想推给老用户时，把键加进这里。
bool KeepsPreviousDefaultOnUpgrade(const std::string &assignment_id)
{
    static const std::set<std::string> kIds = {
        MakeTomlAssignmentId("general", "emoji_mixed_input"),
        MakeTomlAssignmentId("general", "candidate_translations"),
        MakeTomlAssignmentId("general", "english_candidate_translations"),
        MakeTomlAssignmentId("general", "floating_toolbar_font_size"),
        // 0.14.0 起新装默认把符号、快捷短语、日期时间混进候选，并去掉候选第三位的「📅日期」入口；
        // 老用户的候选列表不因升级多出或少掉东西。
        MakeTomlAssignmentId("general", "symbol_mixed_input"),
        MakeTomlAssignmentId("association", "sentence_wordlattice"),
        MakeTomlAssignmentId("input", "default_ime_mode"),
        MakeTomlAssignmentId("appearance", "candidate_window_layout"),
        MakeTomlAssignmentId("appearance", "candidate_skin"),
        MakeTomlAssignmentId("helpcode", "shuangpin_helpcode"),
        MakeTomlAssignmentId("helpcode", "quanpin_helpcode"),
        MakeTomlAssignmentId("helpcode", "shuangpin_helpcode_schema"),
        MakeTomlAssignmentId("helpcode", "quanpin_helpcode_schema"),
        MakeTomlAssignmentId("utility", "emoji_mode"),
        MakeTomlAssignmentId("utility", "kaomoji_mode"),
        MakeTomlAssignmentId("utility", "quick_phrase_candidates"),
        MakeTomlAssignmentId("utility", "date_time_candidates"),
        MakeTomlAssignmentId("utility", "date_time_menu"),
        MakeTomlAssignmentId("voice_input", "voice_input"),
        MakeTomlAssignmentId("voice_input", "doubao_enable_ddc"),
        MakeTomlAssignmentId("voice_input", "doubao_enable_nonstream"),
        // 新装默认本地离线识别；老用户多半已在豆包上填好 Token，不能升级一次就被换到一个还没下载的本地模型。
        MakeTomlAssignmentId("voice_input", "asr_provider"),
        MakeTomlAssignmentId("ai_assistant", "enabled"),
        MakeTomlAssignmentId("tencent_tmt", "enabled"),
        MakeTomlAssignmentId("aliyun_mt", "enabled"),
        MakeTomlAssignmentId("niutrans", "enabled"),
        // 新装默认用哔哩哔哩免费翻译；老用户可能已在别家填好凭据，升级不能替用户换服务商，
        // 也不能把候选词发给一个用户没选过的服务。
        MakeTomlAssignmentId("translation", "provider"),
        MakeTomlAssignmentId("translation", "english_provider"),
    };
    return kIds.count(assignment_id) != 0;
}

// 以新模板为骨架（注释、分节顺序、新增项都来自新版），只把用户改过的值填回去。
std::string MergeTomlIntoTemplate(const std::string &template_text, std::map<std::string, std::string> user_values,
                                  const std::map<std::string, std::string> &baseline_values)
{
    const auto fallback_id = MakeTomlAssignmentId("appearance", "fallback_fonts");
    if (!user_values.empty() && user_values.find(fallback_id) == user_values.end())
    {
        const auto font = user_values.find(MakeTomlAssignmentId("appearance", "font"));
        const auto default_font = user_values.find(MakeTomlAssignmentId("appearance", "default_font"));
        user_values[fallback_id] = "[" + (font == user_values.end() ? "\"Noto Sans SC\"" : font->second) + ", " +
                                   (default_font == user_values.end() ? "\"Microsoft YaHei\"" : default_font->second) +
                                   "]";
    }
    InheritLanguageFonts(user_values, SystemFontCovers);
    // Shift+U 由 Unicode 码位输入改成了部件拆字反查，开关从 utility.unicode_mode 改名为
    // utility.radical_mode。旧键已不在模板里、会被丢弃：关掉过它的用户（Shift+U 直接打大写 U）
    // 升级后不能被悄悄重新打开。
    const auto radical_mode_id = MakeTomlAssignmentId("utility", "radical_mode");
    const auto unicode_mode = user_values.find(MakeTomlAssignmentId("utility", "unicode_mode"));
    if (unicode_mode != user_values.end() && user_values.find(radical_mode_id) == user_values.end())
    {
        user_values[radical_mode_id] = unicode_mode->second;
    }
    // 顿号自定义加 / 时，老配置里没有这个键：升级用户保持原来只有 \ 出顿号，/ 默认开只给新装用户。
    const auto enumeration_comma_slash_id = MakeTomlAssignmentId("input", "enumeration_comma_slash");
    if (!user_values.empty() && user_values.find(enumeration_comma_slash_id) == user_values.end())
    {
        user_values[enumeration_comma_slash_id] = "false";
    }
    // 豆包二遍识别默认开只给新装用户：还没有这个键的老配置升级后保持不用二遍识别。
    const auto doubao_second_pass_id = MakeTomlAssignmentId("voice_input", "doubao_enable_nonstream");
    if (!user_values.empty() && user_values.find(doubao_second_pass_id) == user_values.end())
    {
        user_values[doubao_second_pass_id] = "false";
    }
    // 候选词翻译拆成中文、英文两个开关；dr_dict.english_brief（释义写进候选窗）换成了 english_popup
    // （DR Dict 弹窗停靠在候选窗旁）。老配置没有新键：跟着原来管它的那个开关走，打开过翻译的用户升级后
    // 英文候选照旧有译文，关掉过 DR Dict 释义的也不会多出弹窗。
    const auto inherit = [&user_values](const std::string &section, const std::string &key,
                                        const std::string &from_section, const std::string &from_key) {
        const auto id = MakeTomlAssignmentId(section, key);
        const auto from = user_values.find(MakeTomlAssignmentId(from_section, from_key));
        if (from != user_values.end() && user_values.find(id) == user_values.end())
            user_values[id] = from->second;
    };
    inherit("general", "english_candidate_translations", "general", "candidate_translations");
    inherit("dr_dict", "english_popup", "dr_dict", "english_brief");
    // 英文候选的译文显示（词性、单条释义）也拆出来了，升级时照抄中文那边；原来高亮英文候选下方的
    // 「音标与释义」只剩音标这一半由新开关管（释义归英文候选翻译）。
    inherit("general", "english_candidate_translation_show_pos", "general", "candidate_translation_show_pos");
    inherit("general", "english_candidate_translation_single_sense", "general", "candidate_translation_single_sense");
    inherit("general", "english_candidate_phonetics", "input", "english_candidate_detail");
    // 很老的配置没有 [translation].provider，靠各家 enabled 布尔推导服务商。模板里的新默认不能替它
    // 补上，否则推导结果被 bilibili 盖掉；补成空串，加载时照旧推导。
    const auto translation_provider_id = MakeTomlAssignmentId("translation", "provider");
    if (!user_values.empty() && user_values.find(translation_provider_id) == user_values.end())
    {
        user_values[translation_provider_id] = "\"\"";
    }
    // 英文候选的服务拆出来之前两边共用 provider：升级后英文候选沿用同一家（推导中的空串也照抄，加载时
    // 跟着推导结果走），不会被模板里的新默认换成别家。
    inherit("translation", "english_provider", "translation", "provider");
    struct ValuePatch
    {
        size_t begin;
        size_t end;
        std::string value;
    };
    std::vector<ValuePatch> patches;

    ForEachTomlAssignment(template_text, [&](const std::string &section, const std::string &key, size_t value_begin,
                                             size_t value_end) {
        const std::string id = MakeTomlAssignmentId(section, key);
        const auto user = user_values.find(id);
        if (user == user_values.end())
        {
            return;
        }
        // 仍等于上一版默认值，说明用户没动过这一项，让新版默认值生效；只给新装用户的默认值除外。
        const auto baseline = baseline_values.find(id);
        if (baseline != baseline_values.end() && baseline->second == user->second && !KeepsPreviousDefaultOnUpgrade(id))
        {
            return;
        }
        patches.push_back({value_begin, value_end, user->second});
    });

    std::string merged = template_text;
    for (auto patch = patches.rbegin(); patch != patches.rend(); ++patch)
    {
        merged.replace(patch->begin, patch->end - patch->begin, patch->value);
    }
    return ReapplyRealCredentials(std::move(merged), user_values);
}

std::filesystem::path AcpDecodedUtf8Path(const std::filesystem::path &wide_path)
{
    try
    {
        return std::filesystem::path(wide_path.u8string());
    }
    catch (...)
    {
        return {};
    }
}

void BlankUndecodableComments(std::string &text)
{
    for (size_t begin = 0, end = 0; begin < text.size(); begin = end + 1)
    {
        end = (std::min)(text.find('\n', begin), text.size());
        if (TomlTextIsParseable("#" + text.substr(begin, end - begin - (end > begin && text[end - 1] == '\r'))))
        {
            continue;
        }
        char quote = 0;
        bool comment = false;
        for (size_t i = begin; i < end; ++i)
        {
            const char c = text[i];
            if (comment && static_cast<unsigned char>(c) >= 0x80)
                text[i] = '?';
            else if (quote && c == quote)
                quote = 0;
            else if (!quote && (c == '"' || c == '\''))
                quote = c;
            else if (!quote && c == '#')
                comment = true;
        }
    }
}

bool IsDestinationSetting(const std::string &section, const std::string &key)
{
    if (section == "translation")
        return key == "provider" || key == "english_provider";
    if (section == "voice_input")
        return key == "asr_endpoint" || key == "polish_provider" || key == "polish_endpoint";
    return section == "ai_assistant" &&
           (key == "provider" || key == "generate_provider" || key == "endpoint" || key.rfind("endpoint_", 0) == 0);
}

bool IsSendingSwitchShippedOn(const std::string &section, const std::string &key)
{
    return (section == "voice_input" && key == "polish_text") || (section == "general" && key == "cloud_candidates");
}

bool IsSendingSwitch(const std::string &section, const std::string &key)
{
    static const std::string translations = "candidate_translations";
    return key == "enabled" || key == "cloud_candidates" || key == "polish_text" ||
           (section == "voice_input" && key == "voice_input") ||
           (key.size() >= translations.size() &&
            key.compare(key.size() - translations.size(), translations.size(), translations) == 0);
}

bool IsUnsafeToGuess(const std::string &section, const std::string &key)
{
    return IsCredentialKey(key) || IsDestinationSetting(section, key) || IsSendingSwitch(section, key) ||
           key.find("endpoint") != std::string::npos || key == "webdav_url" || key == "proxy_server";
}

struct SalvagedConfig
{
    std::map<std::string, std::string> values;
    std::set<std::string> lost;
};

SalvagedConfig SalvageTomlValues(const std::string &user_text,
                                 const std::map<std::string, std::string> &template_values,
                                 const std::map<std::string, std::string> &baseline_values)
{
    const std::string original = user_text.compare(0, 3, "\xEF\xBB\xBF") == 0 ? user_text.substr(3) : user_text;
    std::string text = original;
    BlankUndecodableComments(text);
    SalvagedConfig salvaged;
    std::set<std::string> candidates;
    struct Assigned
    {
        std::string written;
        size_t end;
    };
    std::map<std::string, Assigned> previous;
    std::set<std::string> conflicting;
    ForEachTomlAssignment(
        text, [&](const std::string &section, const std::string &key, size_t value_begin, size_t value_end) {
            const std::string id = MakeTomlAssignmentId(section, key);
            const std::string written = original.substr(value_begin, value_end - value_begin);
            const auto [last, first_time] = previous.try_emplace(id, Assigned{written, value_end});
            if (!first_time)
            {
                const bool on_the_next_line =
                    std::count(text.begin() + last->second.end, text.begin() + value_begin, '\n') == 1;
                if (!on_the_next_line && last->second.written != written && IsUnsafeToGuess(section, key))
                    conflicting.insert(id);
                last->second = {written, value_end};
            }
            const bool quoted = text[value_begin] == '"' || text[value_begin] == '\'';
            const std::string literal = (quoted ? original : text).substr(value_begin, value_end - value_begin);
            const size_t rest = text.find_first_not_of(" \t\r", value_end);
            bool alone = rest == std::string::npos || text[rest] == '\n' || text[rest] == '#';
            if (!alone && quoted)
            {
                const std::string tail = text.substr(value_end, text.find('\n', value_end) - value_end);
                const size_t next = tail.find_first_not_of(text[value_begin]);
                alone = next == std::string::npos || (std::string(" \t\r,;/").find(tail[next]) != std::string::npos &&
                                                      tail.find(text[value_begin], next) == std::string::npos);
            }
            if (alone && TomlTextIsParseable("[" + section + "]\n" + key + " = " + literal + "\n"))
                salvaged.values[id] = literal;
            else
                candidates.insert(id);
        });
    for (const std::string &id : conflicting)
    {
        salvaged.values.erase(id);
        candidates.insert(id);
    }
    for (const auto &entry : baseline_values.empty() ? template_values : baseline_values)
    {
        const size_t separator = entry.first.find('\x01');
        const std::string section = entry.first.substr(0, separator);
        const std::string key = entry.first.substr(separator + 1);
        if (!baseline_values.empty() || IsDestinationSetting(section, key) || IsSendingSwitchShippedOn(section, key))
            candidates.insert(entry.first);
    }
    for (const std::string &id : candidates)
    {
        const auto stock = template_values.find(id);
        if (stock == template_values.end() || salvaged.values.count(id))
            continue;
        const size_t separator = id.find('\x01');
        const std::string section = id.substr(0, separator);
        const std::string key = id.substr(separator + 1);
        const bool switched_off =
            IsSendingSwitchShippedOn(section, key) || (conflicting.count(id) != 0 && IsSendingSwitch(section, key));
        salvaged.values[id] = IsDestinationSetting(section, key) ? "\"\"" : switched_off ? "false" : stock->second;
        salvaged.lost.insert(id);
    }
    return salvaged;
}

void CloseWhatLostItsSetting(std::string &text, const std::set<std::string> &lost)
{
    const std::map<std::string, std::string> merged = ParseTomlAssignments(text);
    const auto value = [&](const std::string &section, const std::string &key) {
        const auto found = merged.find(MakeTomlAssignmentId(section, key));
        return found == merged.end() ? std::string() : UnquoteTomlScalar(found->second);
    };
    const auto set = [&](const std::string &section, const std::string &key, const std::string &literal) {
        ReplaceTomlValuePreservingFormatting(text, section, key, literal);
    };
    const auto any_lost = [&](const std::string &section, std::initializer_list<std::string> keys) {
        return std::any_of(keys.begin(), keys.end(),
                           [&](const std::string &key) { return lost.count(MakeTomlAssignmentId(section, key)) != 0; });
    };

    for (const std::string &id : lost)
    {
        const size_t separator = id.find('\x01');
        const std::string section = id.substr(0, separator);
        const std::string key = id.substr(separator + 1);
        if (IsDestinationSetting(section, key))
            set(section, key, "\"\"");
        else if (IsSendingSwitchShippedOn(section, key))
            set(section, key, "false");
    }

    const auto stored_providers = AiAssistant::ProviderStore::Load();
    const std::vector<AiAssistant::AiProvider> providers =
        stored_providers ? *stored_providers : AiAssistant::ProviderStore::SeedBuiltins();
    const std::string ai_provider = ResolveAiProviderId(value("ai_assistant", "provider"), providers);
    const std::string ai_translator =
        ai_provider == "jev"
            ? ResolveAiGenerateProviderId(value("ai_assistant", "generate_provider"), ai_provider, providers)
            : ai_provider;
    if (any_lost("ai_assistant", {"endpoint_" + ai_provider}))
        set("ai_assistant", "endpoint", "\"\"");
    if (any_lost("ai_assistant", {"provider", "generate_provider", "endpoint", "endpoint_" + ai_provider}))
        set("ai_assistant", "enabled", "false");

    const std::string chinese_provider = value("translation", "provider");
    std::string english_provider = value("translation", "english_provider");
    const bool english_follows = !IsValidTranslationProvider(english_provider);
    if (english_follows)
        english_provider = chinese_provider;
    const bool ai_translator_lost =
        any_lost("ai_assistant", {"provider", "generate_provider", "endpoint", "endpoint_" + ai_translator});
    if (any_lost("translation", {"provider"}) || (chinese_provider == "ai" && ai_translator_lost))
        set("general", "candidate_translations", "false");
    if (any_lost("translation", {"english_provider"}) || (english_follows && any_lost("translation", {"provider"})) ||
        (english_provider == "ai" && ai_translator_lost))
        set("general", "english_candidate_translations", "false");

    if (any_lost("voice_input", {"asr_endpoint"}) &&
        !VoiceInput::IsLocalAsrProvider(value("voice_input", "asr_provider")))
        set("voice_input", "voice_input", "false");
    if (any_lost("voice_input", {"polish_provider", "polish_endpoint"}))
        set("voice_input", "polish_text", "false");
}

// 把一份解析不过的 config.toml 原样留证到 config.toml.corrupt-<时间戳>，方便事后排查到底是什么
// 字符破坏了 TOML，也给用户一个手工找回的机会。
bool BackupCorruptConfig(const std::string &corrupt_text)
{
    static const std::wstring prefix = L"config.toml.corrupt-";
    std::error_code error;
    for (std::filesystem::directory_iterator entry(GetImeConfigPath().parent_path(), error), end;
         !error && entry != end; entry.increment(error))
    {
        if (entry->path().filename().wstring().rfind(prefix, 0) == 0 &&
            SafeFile::ReadWholeFile(entry->path()) == corrupt_text)
            return true;
    }

    SYSTEMTIME now{};
    GetLocalTime(&now);
    const std::wstring name = fmt::format(L"{}{:04}{:02}{:02}-{:02}{:02}{:02}", prefix, now.wYear, now.wMonth, now.wDay,
                                          now.wHour, now.wMinute, now.wSecond);
    constexpr int kNamesPerSecond = 10;
    for (int attempt = 0; attempt < kNamesPerSecond; ++attempt)
    {
        const std::filesystem::path path =
            GetImeConfigPath().parent_path() / (attempt == 0 ? name : fmt::format(L"{}-{}", name, attempt));
        if (std::filesystem::exists(path, error))
            continue;
        if (WriteFileBytes(path, corrupt_text))
            return true;
        std::filesystem::remove(path, error);
        return false;
    }
    return false;
}
} // namespace

namespace ime_config_detail
{
void InheritLanguageFonts(std::map<std::string, std::string> &user_values,
                          const std::function<bool(const std::string &, char32_t)> &covers)
{
    const auto japanese_id = MakeTomlAssignmentId("appearance", "japanese_font");
    if (user_values.empty() || user_values.count(japanese_id) != 0)
        return;
    const auto parsed = [&user_values](const char *key) {
        const auto found = user_values.find(MakeTomlAssignmentId("appearance", key));
        try
        {
            return found == user_values.end() ? toml::table{} : toml::parse("value = " + found->second);
        }
        catch (const toml::parse_error &)
        {
            return toml::table{};
        }
    };
    static const std::string kStockFont = "Noto Sans SC";
    const std::string font = parsed("font")["value"].value_or(kStockFont);
    // 原来汉字先用主字体（english_font），它没有汉字时用第一款有汉字的补充字体；font 本身不起作用。
    std::string shown = parsed("english_font")["value"].value_or(std::string());
    if (!covers(shown, U'中'))
    {
        shown.clear();
        const toml::table fallback = parsed("fallback_fonts");
        if (const toml::array *fonts = fallback["value"].as_array())
        {
            for (const auto &entry : *fonts)
            {
                const std::string name = entry.value_or(std::string());
                if (name == font || covers(name, U'中'))
                {
                    shown = name;
                    break;
                }
            }
        }
    }
    if (shown.empty())
        return;
    user_values[MakeTomlAssignmentId("appearance", "font")] = EscapeTomlBasicString(shown);
    // 一直用出厂字体的人，日文跟随新默认；自己选过字体的人，日文候选也保持那款。
    if (shown != kStockFont && covers(shown, U'あ'))
        user_values[japanese_id] = EscapeTomlBasicString(shown);
}

bool NeedsSalvage(const std::string &text)
{
    std::error_code error;
    return !text.empty() ||
           (std::filesystem::exists(GetImeConfigPath(), error) &&
            std::filesystem::exists(GetImeConfigPath().parent_path() / kConfigBaselineFileName, error));
}

SalvagedCorruptConfig BackUpAndSalvageConfig(const std::string &corrupt_text, const std::string &template_text)
{
    const bool backed_up = corrupt_text.empty() || BackupCorruptConfig(corrupt_text);
    const std::map<std::string, std::string> baseline_values =
        ParseTomlAssignments(ReadFileText(GetImeConfigPath().parent_path() / kConfigBaselineFileName));
    const auto [salvaged_values, lost] =
        SalvageTomlValues(corrupt_text, ParseTomlAssignments(template_text), baseline_values);
    std::string salvaged = MergeTomlIntoTemplate(template_text, salvaged_values, baseline_values);
    CloseWhatLostItsSetting(salvaged, lost);
    if (!TomlTextIsParseable(salvaged))
        salvaged = ReapplyRealCredentials(template_text, salvaged_values);
    if (!TomlTextIsParseable(salvaged))
        salvaged = template_text;
    return {backed_up, std::move(salvaged)};
}

void RecoverLegacyAcpMangledConfig()
{
    const std::filesystem::path data_dir = GetImeConfigPath().parent_path();
    const std::filesystem::path mangled_dir = AcpDecodedUtf8Path(data_dir);
    if (mangled_dir.empty() || mangled_dir == data_dir)
    {
        return;
    }

    const std::filesystem::path mangled_config = mangled_dir / L"config.toml";
    std::error_code error;
    if (!std::filesystem::is_regular_file(mangled_config, error))
    {
        return;
    }

    const std::string mangled_text = ReadFileText(mangled_config);
    if (!TomlTextIsParseable(mangled_text))
    {
        return;
    }

    ConfigFileLock lock;
    if (!lock)
    {
        return;
    }

    const std::optional<std::string> real = SafeFile::ReadWholeFile(GetImeConfigPath());
    if (!real)
    {
        return;
    }
    const std::string &real_text = *real;
    const std::string template_text = ReadFileText(data_dir / kConfigTemplateFileName);
    const bool real_unusable = !TomlTextIsParseable(real_text);
    const bool real_is_stock = !template_text.empty() && real_text == template_text;
    const bool real_never_saved = !std::filesystem::is_regular_file(data_dir / kConfigBaselineFileName, error);
    if (!real_unusable && !real_is_stock && !real_never_saved)
    {
        return;
    }

    if (!SafeFile::ReplaceFileText(GetImeConfigPath(), mangled_text))
    {
        return;
    }

    const std::filesystem::path mangled_baseline = mangled_dir / kConfigBaselineFileName;
    if (std::filesystem::is_regular_file(mangled_baseline, error))
    {
        const std::string baseline_text = ReadFileText(mangled_baseline);
        if (!baseline_text.empty())
        {
            SafeFile::ReplaceFileText(data_dir / kConfigBaselineFileName, baseline_text);
        }
    }
}

void SyncConfigWithInstalledTemplate()
{
    const std::filesystem::path data_dir = GetImeConfigPath().parent_path();
    const std::filesystem::path template_path = data_dir / kConfigTemplateFileName;
    const std::string template_text = ReadFileText(template_path);
    if (template_text.empty())
    {
        return;
    }

    ConfigFileLock lock;
    if (!lock)
    {
        return;
    }

    const std::filesystem::path baseline_path = data_dir / kConfigBaselineFileName;
    const std::optional<std::string> user = SafeFile::ReadWholeFile(GetImeConfigPath());
    if (!user)
    {
        return;
    }
    const std::string &user_text = *user;
    if (!TomlTextIsParseable(user_text))
    {
        // 走到这里：config.toml 存在、非空，但解析不过（上次写入被打断留下半截文件，或某个值里混入了
        // 破坏 TOML 的字符）。旧逻辑直接拿模板覆盖，等于把用户全部配置——尤其是 API token——清零，
        // 这正是「更新后 token 又要重填」的根因。改为：先备份坏文件留证，再逐行抢救出可识别的赋值重放
        // 到新模板上；只丢解析不了的那几个赋值；万一整体结果仍解析不过，
        // 也只回退到「模板 + 重放凭证」，保住最难重填的 token。
        const std::string repaired =
            NeedsSalvage(user_text) ? BackUpAndSalvageConfig(user_text, template_text).text : template_text;
        if (SafeFile::ReplaceFileText(GetImeConfigPath(), repaired))
        {
            SafeFile::ReplaceFileText(baseline_path, template_text);
        }
        return;
    }

    const std::string baseline_text = ReadFileText(baseline_path);
    if (baseline_text == template_text)
    {
        return;
    }

    const std::string merged =
        MergeTomlIntoTemplate(template_text, ParseTomlAssignments(user_text), ParseTomlAssignments(baseline_text));
    if (!TomlTextIsParseable(merged))
    {
        return;
    }

    if (SafeFile::ReplaceFileText(GetImeConfigPath(), merged))
    {
        SafeFile::ReplaceFileText(baseline_path, template_text);
    }
}
} // namespace ime_config_detail

std::string MergeConfigIntoTemplate(const std::string &template_text, const std::string &user_text,
                                    const std::string &baseline_text)
{
    return MergeTomlIntoTemplate(template_text, ParseTomlAssignments(user_text), ParseTomlAssignments(baseline_text));
}

void WriteSecondaryAccountInitialConfig(const std::filesystem::path &template_path,
                                        const std::filesystem::path &target_config_path)
{
    const std::string template_text = ReadFileText(template_path);
    if (template_text.empty())
    {
        return;
    }
    auto values = ParseTomlAssignments(template_text);
    values[MakeTomlAssignmentId("general", "cloud_candidates")] = "false";
    const std::string seeded = MergeTomlIntoTemplate(template_text, std::move(values), {});
    if (!seeded.empty())
    {
        SafeFile::ReplaceFileText(target_config_path, seeded);
    }
}
