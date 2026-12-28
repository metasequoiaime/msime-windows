#include "settings/settings_config_bridge.h"

#include "ai/ai_provider_store.h"
#include "config/bool_config_items.h"
#include "config/ime_config.h"
#include "config/value_config_items.h"
#include "engine/contracts/paging_helpcode.h"
#include "engine/contracts/webview/validator.h"
#include "settings/collocation_model.h"
#include "settings/lattice_model.h"
#include "settings/local_asr_download.h"
#include "settings/neural_model.h"
#include "utils/common_utils.h"
#include "voice-input/local_asr_catalog.h"
#include "voice-input/voice_providers.h"
#include "window/candidate_skin_layers.h"

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>
#include <utility>

namespace json = boost::json;

namespace settings_config_bridge
{
namespace
{
static nlohmann::json CustomHelpcodeSchemasJson()
{
    nlohmann::json schemas = nlohmann::json::array();
    for (const auto &schema : GetCustomHelpcodeSchemas())
        schemas.push_back({{"id", schema.schema}, {"name", schema.name}, {"name_en", schema.name_en}});
    return schemas;
}

static nlohmann::json CustomShuangpinSchemasJson()
{
    nlohmann::json schemas = nlohmann::json::array();
    for (const auto &schema : GetCustomShuangpinSchemas())
    {
        schemas.push_back(
            {{"id", schema.schema}, {"name", schema.name}, {"name_en", schema.name_en}, {"error", schema.error}});
    }
    return schemas;
}

// The provider registry as sent to the settings page: one entry per user-defined service. Built-in
// ids stay config.toml-authoritative, so their endpoint/model come from the parsed config rather
// than a possibly-stale store copy. Every token comes from config.toml; the store holds none.
nlohmann::json ProviderEntriesJson(const AiAssistantConfig &ai)
{
    nlohmann::json array = nlohmann::json::array();
    for (const auto &entry : ai.providers)
    {
        nlohmann::json item = {{"id", entry.id},
                               {"name", entry.name},
                               {"endpoint", entry.endpoint},
                               {"token", ""},
                               {"model", entry.model}};
        if (AiAssistant::ProviderStore::IsBuiltinProvider(entry.id))
        {
            const auto endpoint = ai.endpoints.find(entry.id);
            const auto model = ai.models.find(entry.id);
            if (endpoint != ai.endpoints.end())
                item["endpoint"] = endpoint->second;
            if (model != ai.models.end())
                item["model"] = model->second;
        }
        if (const auto token = ai.tokens.find(entry.id); token != ai.tokens.end())
            item["token"] = token->second;
        array.push_back(std::move(item));
    }
    return array;
}

// Index of the input-state shortcut written by a config path, or Definitions.size().
std::size_t InputStateShortcutIndex(const std::string &path)
{
    using namespace FanyImeInputStateShortcuts;
    for (std::size_t i = 0; i < Definitions.size(); ++i)
        if (path == "keybindings." + std::string(Definitions[i].key))
            return i;
    return Definitions.size();
}

nlohmann::json BuildInputStateShortcutMetadata()
{
    using namespace FanyImeInputStateShortcuts;
    const auto &configured = GetConfiguredInputStateShortcuts();
    const Values values = InputStateShortcutViews(configured);
    nlohmann::json actions = nlohmann::json::array(), reserved = nlohmann::json::array(),
                   warnings = nlohmann::json::array(), keys = nlohmann::json::array();
    for (std::size_t i = 0; i < Definitions.size(); ++i)
    {
        const auto &d = Definitions[i];
        actions.push_back(
            nlohmann::json{{"key", std::string(d.key)},
                           {"label", std::string(d.label)},
                           {"editor", std::string(d.editor)},
                           {"defaultBinding", std::string(d.defaultBinding)},
                           // A non-string value has no binding to show; problem explains it.
                           {"binding", configured[i] == FanyImeKeyChord::InvalidValue ? std::string() : configured[i]},
                           {"problem", std::string(Validate(i, values[i], values))}});
    }
    for (const auto &rule : Reserved)
        reserved.push_back(nlohmann::json{{"binding", std::string(rule.binding)}, {"label", std::string(rule.label)}});
    for (const auto &rule : Warnings)
        warnings.push_back(nlohmann::json{{"binding", std::string(rule.binding)}, {"label", std::string(rule.label)}});
    for (const auto &key : FanyImeKeyChord::NamedKeys)
        keys.push_back(
            nlohmann::json{{"code", std::string(key.name)}, {"vk", key.key}, {"label", std::string(key.label)}});
    return {{"actions", std::move(actions)},
            {"reserved", std::move(reserved)},
            {"warnings", std::move(warnings)},
            {"keys", std::move(keys)}};
}
} // namespace

bool IsInputStateShortcutPath(const std::string &path)
{
    return InputStateShortcutIndex(path) < FanyImeInputStateShortcuts::Definitions.size();
}

std::wstring BuildConfigMessage(const SkinCatalogView &skins)
{

    const VoiceInputConfig &voice = GetConfiguredVoiceInput();
    const AiAssistantConfig &ai = GetConfiguredAiAssistant();
    const TencentTmtConfig &tencent_tmt = GetConfiguredTencentTmt();
    const CustomTranslationConfig &custom_translation = GetConfiguredCustomTranslation();
    const AliyunMtConfig &aliyun_mt = GetConfiguredAliyunMt();
    const NiuTransConfig &niutrans = GetConfiguredNiuTrans();
    const BilibiliTranslateConfig &bilibili_translate = GetConfiguredBilibiliTranslate();
    const auto translation = GetConfiguredTranslation();
    const NetworkProxyConfig network_proxy = GetConfiguredNetworkProxy();
    const SyncConfig sync = GetConfiguredSync();
    const FrequencyAdjustmentConfig &frequency = GetConfiguredFrequencyAdjustment();
    const FloatingToolbarItemsConfig &toolbar = GetConfiguredFloatingToolbarItems();
    const std::string skin_layout = GetConfiguredCandidateWindowLayout();
    const std::string skin_theme = ResolveConfiguredTheme(GetConfiguredThemeCand());
    nlohmann::json external_skins = nlohmann::json::array();
    if (skins.scan)
    {
        for (const auto &skin : skins.scan->packages)
        {
            external_skins.push_back(
                // 设置页只用这些列出皮肤卡片；预览按皮肤清单自己画（CandidateSkinScene），不经这里。
                {{"id", skin.id},
                 {"name", skin.name},
                 {"version", skin.version},
                 {"author", skin.author},
                 {"description", skin.description},
                 {"base", skin.base},
                 {"layouts", skin.layouts},
                 {"themes", skin.themes},
                 {"decorationTopDip", skin.decorationTopDip},
                 {"decorationLayouts", skin.decorationLayouts},
                 {"compatible", CandidateSkinCatalog::Supports(skin, skin_layout, skin_theme)}});
        }
    }
    nlohmann::json skin_issues = nlohmann::json::array();
    if (skins.scan)
    {
        for (const auto &issue : skins.scan->issues)
            skin_issues.push_back({{"folder", issue.folder},
                                   {"reason", issue.reason},
                                   {"noticed", issue.kind == CandidateSkinCatalog::Issue::Kind::Noticed}});
    }
    nlohmann::json polish_presets = nlohmann::json::array();
    for (const auto &preset : VoiceInput::BuiltinPolishPromptPresets())
    {
        polish_presets.push_back({{"id", std::string(preset.id)},
                                  {"name", std::string(preset.name)},
                                  {"prompt", std::string(preset.prompt)}});
    }
    // 规则位取不门控视图：总开关关闭时复选框仍要展示用户已存的勾选；
    // 总开关本身单独下发。
    const metasequoia::FuzzyPinyinOptions fuzzy_rules = GetConfiguredFuzzyPinyinRuleStates();
    nlohmann::json payload = {
        {"type", "configSnapshot"},
        {"data",
         {{"input",
           {{"mode", GetConfiguredInputMode()},
            {"schema", GetConfiguredInputSchemeName()},
            {"japanese_schema", GetConfiguredJapaneseSchema()},
            {"japanese_inline_style", std::string(japanese::PreeditStyleName(GetConfiguredJapanesePreeditStyle(false)))},
            {"japanese_candidate_style", std::string(japanese::PreeditStyleName(GetConfiguredJapanesePreeditStyle(true)))},
            {"character_set", GetConfiguredCharacterSet()},
            {"default_ime_mode", GetConfiguredDefaultImeMode()},
            {"shuangpin_schema", GetConfiguredShuangpinSchema()},
            {"wubi_schema", GetConfiguredWubiSchema()},
            {"second_third_semicolon_quote", GetConfiguredSecondThirdSemicolonQuote()},
            {"word_to_character", GetConfiguredWordToCharacterEnabled()},
            {"word_to_character_keys", GetConfiguredWordToCharacterKeys()},
            {"enumeration_comma_backslash", GetConfiguredEnumerationCommaBackslashEnabled()},
            {"enumeration_comma_slash", GetConfiguredEnumerationCommaSlashEnabled()},
            {"punctuation_lock", GetConfiguredPunctuationLock()},
            {"fuzzy_pinyin", GetConfiguredFuzzyPinyinEnabled()},
            {"fuzzy_z_zh", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::Z_ZH)},
            {"fuzzy_c_ch", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::C_CH)},
            {"fuzzy_s_sh", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::S_SH)},
            {"fuzzy_n_l", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::N_L)},
            {"fuzzy_f_h", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::F_H)},
            {"fuzzy_r_l", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::R_L)},
            {"fuzzy_an_ang", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::AN_ANG)},
            {"fuzzy_en_eng", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::EN_ENG)},
            {"fuzzy_in_ing", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::IN_ING)},
            {"fuzzy_ian_iang", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::IAN_IANG)},
            {"fuzzy_uan_uang", fuzzy_rules.enabled(metasequoia::FuzzyPinyinRule::UAN_UANG)}}},
          {"general",
           {{"diagnostic_log", GetConfiguredDiagnosticLogEnabled()},
            {"candidate_window_diagnostic_log", GetConfiguredDiagnosticLogEnabled()},
            {"caret_state_indicator_position", GetConfiguredCaretStateIndicatorPosition()},
            {"floating_toolbar_fullwidth", toolbar.fullwidth},
            {"floating_toolbar_punctuation", toolbar.punctuation},
            {"floating_toolbar_character_set", toolbar.character_set},
            {"floating_toolbar_emoji", toolbar.emoji},
            {"floating_toolbar_screen_keyboard", toolbar.screen_keyboard},
            {"floating_toolbar_handwriting", toolbar.handwriting},
            {"floating_toolbar_settings", toolbar.settings},
            {"floating_toolbar_scale", GetConfiguredFloatingToolbarScale()},
            {"floating_toolbar_font_size", GetConfiguredFloatingToolbarFontSize()},
            {"floating_toolbar_auto_hide_delay", GetConfiguredFloatingToolbarAutoHideDelay()},
            {"candidate_translations", GetConfiguredCandidateTranslationsEnabled()},
            {"english_candidate_translations", GetConfiguredEnglishCandidateTranslationsEnabled()},
            {"english_candidate_translation_show_pos", GetConfiguredEnglishCandidateTranslationShowPos()},
            {"english_candidate_translation_single_sense", GetConfiguredEnglishCandidateTranslationSingleSense()},
            {"english_candidate_phonetics", GetConfiguredEnglishCandidatePhonetics()},
            {"cn_en_mixed_input_min_chars", GetConfiguredEnglishMixedInputMinChars()},
            {"cn_en_mixed_input_first_page_count", GetConfiguredEnglishMixedInputFirstPageCount()},
            {"paging_minus_equal", GetConfiguredPagingMinusEqualEnabled()},
            {"paging_comma_period", GetConfiguredPagingCommaPeriodEnabled()},
            {"paging_brackets", GetConfiguredPagingBracketsEnabled()},
            {"paging_tab", GetConfiguredPagingTabEnabled()}}},
          {"association",
           {
            {"sentence_wordlattice_model_status", [] {
                 const auto status = lattice_model::GetModelStatus();
                 return nlohmann::json{{"state", status.state},
                                       {"progress", status.progress},
                                       {"error", status.error},
                                       {"deletePending", status.delete_pending}};
             }()},
            {"sentence_wordlattice_model_url", lattice_model::SourceUrl()},
            {"sentence_neural_desktop_model_status", [] {
                 const auto status = neural_model::GetModelStatus();
                 return nlohmann::json{{"state", status.state},
                                       {"progress", status.progress},
                                       {"error", status.error},
                                       {"updateAvailable", status.update_available}};
             }()},
            {"sentence_neural_desktop_model_url", neural_model::SourceUrl()},
            {"sentence_collocation_model_status", [] {
                 nlohmann::json statuses = nlohmann::json::object();
                 for (const auto &[model_id, status] : collocation::GetModelStatuses())
                     statuses[model_id] = nlohmann::json{{"state", status.state},
                                                         {"progress", status.progress},
                                                         {"error", status.error},
                                                         {"updateAvailable", status.update_available},
                                                         {"updatePending", status.update_pending}};
                 return statuses;
             }()},
            {"sentence_collocation_model", GetConfiguredAssocSentenceCollocationModel()},
            {"sentence_collocation_catalog", [] {
                 // 页面不自持目录副本：id 与下载 URL 留在 Server 侧，只下发展示字段。
                 nlohmann::json catalog = nlohmann::json::array();
                 for (const auto &entry : collocation::Catalog())
                 {
                     catalog.push_back(nlohmann::json{{"id", entry.id},
                                                      {"displayName", entry.display_name},
                                                      {"sizeHint", entry.size_hint},
                                                      {"license", entry.license},
                                                      {"url", collocation::SourceUrl(entry)}});
                 }
                 return catalog;
             }()}}},
          {"keybindings",
           {{"switch_language_shift", GetConfiguredSwitchLanguageShiftEnabled()},
            {"switch_language_ctrl", GetConfiguredSwitchLanguageCtrlEnabled()},
            {"switch_language_ctrl_alt_space", GetConfiguredSwitchLanguageCtrlAltSpaceEnabled()},
            {"toggle_japanese_ctrl_shift_r", GetConfiguredJapaneseShortcutEnabled()},
            {"toggle_character_set_ctrl_shift_f", GetConfiguredCharacterSetShortcutEnabled()},
            {"commit_pinyin_shift_enter", GetConfiguredPinyinCommitShortcutEnabled()},
            {"input_state_shortcuts", BuildInputStateShortcutMetadata()},
            {"language_switch_target",
             std::string(FanyImeMultilingualInput::TargetConfigName(GetConfiguredLanguageSwitchTarget()))}}},
          {"frequency_adjustment",
           {{"mode", frequency.mode},
            {"wubi_mode", frequency.wubi_mode},
            {"japanese_mode", frequency.japanese_mode},
            {"trigger_count", frequency.trigger_count},
            {"linear_step", frequency.linear_step}}},
          {"utility",
           {{"radical_mode", GetConfiguredRadicalModeEnabled()},
            {"date_time_date_format", GetConfiguredDateTimeDateFormat()},
            {"date_time_time_format", GetConfiguredDateTimeTimeFormat()},
            {"clipboard_history", GetConfiguredClipboardHistoryEnabled()}}},
          {"language_bar",
           {{"enabled", GetConfiguredLanguageBarEnabled()},
            {"show_ime_mode", GetConfiguredLanguageBarShowImeMode()},
            {"show_double_single_byte", GetConfiguredLanguageBarShowDoubleSingleByte()},
            {"show_punctuation", GetConfiguredLanguageBarShowPunctuation()}}},
          {"dr_dict",
           {{"enabled", GetConfiguredDrDictEnabled()},
            {"lookup_candidate_ctrl_shift_enter", GetConfiguredDrDictLookupCandidateHotkeySwitch()}}},
          {"appearance",
           {{"candidate_window_fixed_width_ratio", GetConfiguredCandidateWindowFixedWidthRatio()},
            {"candidate_window_fixed_height_ratio", GetConfiguredCandidateWindowFixedHeightRatio()},
            {"candidate_skin", GetConfiguredCandidateSkin()},
            {"candidate_ai_badge_style", GetConfiguredCandidateAiBadgeStyle()},
            {"tsf_preedit_style", GetConfiguredTsfPreeditStyle()},
            {"tsf_preedit_shuangpin_quanpin", GetConfiguredTsfPreeditShuangpinQuanpin()},
            {"theme_mode", GetConfiguredThemeMode()},
            {"page_size", GetConfiguredCandidatePageSize()},
            {"font", GetConfiguredCandidateFont()},
            {"font_css_family", ResolveSystemFontFamilyForCss(GetConfiguredCandidateFont())},
            {"japanese_font", GetConfiguredCandidateJapaneseFont()},
            {"japanese_font_css_family", ResolveSystemFontFamilyForCss(GetConfiguredCandidateJapaneseFont())},
            {"fallback_fonts", GetConfiguredCandidateFallbackFonts()},
            {"fallback_font_css_families", GetConfiguredCandidateFallbackFontFamilies()},
            {"english_font", GetConfiguredCandidateEnglishFont()},
            {"english_font_css_family", ResolveSystemFontFamilyForCss(GetConfiguredCandidateEnglishFont())},
            {"default_font", GetConfiguredCandidateDefaultFont()},
            {"default_font_css_family", ResolveSystemFontFamilyForCss(GetConfiguredCandidateDefaultFont())},
            {"font_size", GetConfiguredCandidateFontSize()},
            {"candidate_window_preedit_font_size", GetConfiguredCandidateWindowPreeditFontSize()},
            {"translation_font", GetConfiguredCandidateTranslationFont()},
            {"translation_font_size", GetConfiguredCandidateTranslationFontSize()},
            {"cand_text_color", GetConfiguredCandidateTextColor()},
            {"first_candidate_text_color", GetConfiguredFirstCandidateTextColor()},
            {"system_fonts", GetSystemFontFamilies()},
            {"external_candidate_skins", std::move(external_skins)},
            {"candidate_skin_scan_issues", std::move(skin_issues)},
            {"candidate_skin_catalog_scanned", skins.scan.has_value()},
            {"candidate_skin_catalog_revision", skins.revision},
            {"candidate_skin_directory", skins.root.u8string()}}},
          {"voice_input",
           {{"enabled", voice.enabled},
            {"hotkey_ralt", voice.hotkey_ralt},
            {"hotkey_ctrl_f9", voice.hotkey_ctrl_f9},
            {"hotkey_ctrl_win", voice.hotkey_ctrl_win},
            {"hotkey_rctrl_ralt", voice.hotkey_rctrl_ralt},
            {"hotkey_hold_space_lock", voice.hotkey_hold_space_lock},
            {"custom_hotkey_hold", voice.custom_hotkey_hold},
            {"custom_hotkey_toggle", voice.custom_hotkey_toggle},
            {"asr_provider", voice.asr_provider},
            {"doubao_auth_mode", voice.doubao_auth_mode},
            {"asr_app_key", voice.asr_app_key},
            {"asr_token", voice.asr_token},
            {"asr_tokens", voice.asr_tokens},
            {"asr_endpoint", voice.asr_endpoint},
            {"asr_resource_id", voice.asr_resource_id},
            {"doubao_enable_itn", voice.doubao_enable_itn},
            {"doubao_enable_punc", voice.doubao_enable_punc},
            {"doubao_enable_ddc", voice.doubao_enable_ddc},
            {"doubao_enable_nonstream", voice.doubao_enable_nonstream},
            {"doubao_boosting_table_id", voice.doubao_boosting_table_id},
            {"asr_model", voice.asr_model},
            {"local_asr_model", voice.local_asr_model},
            {"local_asr_status", [] {
                 nlohmann::json statuses = nlohmann::json::object();
                 for (const auto &[model_id, status] : local_asr_download::GetStatuses())
                     statuses[model_id] = nlohmann::json{{"state", status.state},
                                                         {"progress", status.progress},
                                                         {"error", status.error},
                                                         {"detail", status.detail},
                                                         {"modelInstalled", status.model_installed}};
                 return statuses;
             }()},
            {"local_asr_catalog", [] {
                 // 页面不自持目录副本：id、下载地址与校验和留在宿主，只下发展示字段。
                 nlohmann::json catalog = nlohmann::json::array();
                 for (const auto &entry : local_asr::Catalog())
                 {
                     catalog.push_back(nlohmann::json{{"id", entry.id},
                                                      {"title", entry.title},
                                                      {"description", entry.description},
                                                      {"sizeHint", entry.size_hint},
                                                      {"memoryHint", entry.memory_hint},
                                                      {"license", entry.license},
                                                      {"url", local_asr::SourceUrl(entry.archive)},
                                                      {"needsVad", local_asr::NeedsVad(entry)}});
                 }
                 return catalog;
             }()},
            {"local_asr_runtime_url", local_asr::SourceUrl(local_asr::RuntimeArchive())},
            {"local_asr_vad_url", local_asr::SourceUrl(local_asr::VadModel())},
            {"polish_provider", voice.polish_provider},
            {"polish_token", voice.polish_token},
            {"polish_tokens", voice.polish_tokens},
            {"polish_endpoint", voice.polish_endpoint},
            {"polish_model", voice.polish_model},
            {"polish_thinking", voice.polish_thinking},
            {"polish_prompt_id", voice.polish_prompt_id},
            {"polish_prompt", voice.polish_prompt},
            {"polish_prompt_custom_1", voice.polish_prompt_custom_1},
            {"polish_prompt_custom_2", voice.polish_prompt_custom_2},
            {"polish_prompt_custom_3", voice.polish_prompt_custom_3},
            {"language", voice.language},
            {"start_sound", voice.start_sound},
            {"end_sound", voice.end_sound},
            {"mute_system_audio", voice.mute_system_audio},
            {"duck_volume_percent", voice.duck_volume_percent},
            {"notification_sound", voice.start_sound && voice.end_sound},
            {"polish_text", voice.polish_text},
            {"stream_inline_preedit", voice.stream_inline_preedit},
            {"commit_mode", voice.commit_mode}}},
          {"ai_assistant",
           {{"enabled", ai.enabled},
            {"provider", ai.provider},
            {"generate_provider", ai.generate_provider},
            {"token", ai.token},
            {"tokens", ai.tokens},
            {"endpoint", ai.endpoint},
            {"model", ai.model},
            {"endpoints", ai.endpoints},
            {"models", ai.models},
            {"providers", ProviderEntriesJson(ai)},
            {"candidate_limit", ai.candidate_limit},
            {"candidate_position", ai.candidate_position},
            {"thinking", ai.thinking},
            {"json_mode", ai.json_mode},
            {"prompt", ai.prompt},
            {"prompt_id", ai.prompt_id},
            {"prompt_custom_1", ai.prompt_custom_1},
            {"prompt_custom_2", ai.prompt_custom_2},
            {"prompt_custom_3", ai.prompt_custom_3}}},
          {"tencent_tmt",
           {{"secret_id", tencent_tmt.secret_id},
            {"secret_key", tencent_tmt.secret_key},
            {"region", tencent_tmt.region},
            {"target_language", tencent_tmt.target_language}}},
          {"aliyun_mt", {{"enabled", aliyun_mt.enabled}, {"secret_id", aliyun_mt.secret_id},
                         {"secret_key", aliyun_mt.secret_key}}},
          {"custom_translation",
           {{"enabled", custom_translation.enabled},
            {"endpoint", custom_translation.endpoint},
            {"api_key", custom_translation.api_key}}},
          {"niutrans", {{"enabled", niutrans.enabled}, {"app_id", niutrans.app_id}, {"apikey", niutrans.apikey}}},
          {"bilibili_translate", {{"model", bilibili_translate.model}}},
          {"translation",
           {{"provider", translation->provider},
            {"english_provider", translation->english_provider},
            {"english_target_language", translation->english_target_language}}},
          {"network", {{"proxy_mode", network_proxy.mode}, {"proxy_server", network_proxy.server}}},
          {"sync",
           {{"enabled", sync.enabled},
            {"backend", sync.backend},
            {"auto_upload_minutes", sync.auto_upload_minutes},
            {"keep_snapshots", sync.keep_snapshots},
            {"include_models", sync.include_models},
            {"webdav_url", sync.webdav_url},
            {"webdav_username", sync.webdav_username},
            {"webdav_password", sync.webdav_password},
            {"s3_endpoint", sync.s3_endpoint},
            {"s3_region", sync.s3_region},
            {"s3_bucket", sync.s3_bucket},
            {"s3_path_style", sync.s3_path_style},
            {"s3_prefix", sync.s3_prefix},
            {"s3_access_key", sync.s3_access_key},
            {"s3_secret_key", sync.s3_secret_key}}},
          {"helpcode",
           {{"shuangpin_helpcode", GetConfiguredShuangpinHelpcodeEnabled()},
            {"shuangpin_helpcode_direct", GetConfiguredShuangpinHelpcodeDirect()},
            {"shuangpin_helpcode_trigger_backtick", GetConfiguredShuangpinHelpcodeTriggerBacktick()},
            {"shuangpin_helpcode_trigger_semicolon", GetConfiguredShuangpinHelpcodeTriggerSemicolon()},
            {"shuangpin_helpcode_trigger_uppercase", GetConfiguredShuangpinHelpcodeTriggerUppercase()},
            {"shuangpin_mid_sentence_helpcode", GetConfiguredShuangpinMidSentenceHelpcodeEnabled()},
            {"shuangpin_mid_sentence_helpcode_backtick", GetConfiguredShuangpinMidSentenceHelpcodeBacktick()},
            {"shuangpin_mid_sentence_helpcode_semicolon", GetConfiguredShuangpinMidSentenceHelpcodeSemicolon()},
            {"shuangpin_mid_sentence_helpcode_uppercase", GetConfiguredShuangpinMidSentenceHelpcodeUppercase()},
            {"shuangpin_direct_helpcode", GetConfiguredShuangpinDirectHelpcodeEnabled()},
            {"shuangpin_direct_helpcode_slash", GetConfiguredShuangpinDirectHelpcodeSlash()},
            {"shuangpin_direct_helpcode_uppercase", GetConfiguredShuangpinDirectHelpcodeUppercase()},
            {"shuangpin_direct_helpcode_end_trigger", GetConfiguredShuangpinDirectHelpcodeEndTrigger()},
            {"shuangpin_helpcode_schema", GetConfiguredShuangpinHelpcodeSchema()},
            {"quanpin_helpcode", GetConfiguredQuanpinHelpcodeEnabled()},
            {"quanpin_helpcode_schema", GetConfiguredQuanpinHelpcodeSchema()}}},
          {"statistics",
           {{"retention", GetConfiguredStatisticsRetention()}}}}}};
    for (const BoolConfigItem &item : kBoolConfigItems)
        payload["data"][std::string(item.section)][std::string(item.key)] = GetConfiguredBool(item.id);
    for (const ChoiceConfigItem &item : kChoiceConfigItems)
        payload["data"][std::string(item.section)][std::string(item.key)] = GetConfiguredChoice(item.id);
    payload["data"]["voice_input"]["polish_presets"] = std::move(polish_presets);
    payload["data"]["helpcode"]["custom_schemas"] = CustomHelpcodeSchemasJson();
    payload["data"]["helpcode"]["custom_directory"] = GetCustomHelpcodeDirectory();
    payload["data"]["input"]["custom_shuangpin_schemas"] = CustomShuangpinSchemasJson();
    payload["data"]["input"]["custom_shuangpin_directory"] = GetCustomShuangpinDirectory();
    payload["protocolVersion"] = metasequoia::webview::Version;
    const std::string serialized = payload.dump();
    if (!metasequoia::webview::Validate(json::parse(serialized), "server"))
        throw std::runtime_error("Invalid config snapshot");
    return string_to_wstring(serialized);
}

bool ApplyConfigUpdate(const json::object &data)
{
    const std::string path = json::value_to<std::string>(data.at("path"));
    if (const BoolConfigItem *item = FindBoolConfigItem(path))
        return SetConfiguredBool(item->id, json::value_to<bool>(data.at("value")));
    if (const ChoiceConfigItem *item = FindChoiceConfigItem(path))
        return SetConfiguredChoice(item->id, json::value_to<std::string>(data.at("value")));
    if (path == "input.mode")
        return SetConfiguredInputMode(json::value_to<std::string>(data.at("value")));
    if (path == "input.schema")
        return SetConfiguredInputScheme(json::value_to<std::string>(data.at("value")));
    if (path == "input.japanese_inline_style" || path == "input.japanese_candidate_style")
        return SetConfiguredJapanesePreeditStyle(path == "input.japanese_candidate_style",
                                                 json::value_to<std::string>(data.at("value")));
    if (path == "input.japanese_schema")
        return SetConfiguredJapaneseSchema(json::value_to<std::string>(data.at("value")));
    if (path == "input.character_set")
        return SetConfiguredCharacterSet(json::value_to<std::string>(data.at("value")));
    if (path == "input.default_ime_mode")
        return SetConfiguredDefaultImeMode(json::value_to<std::string>(data.at("value")));
    if (path == "input.shuangpin_schema")
        return SetConfiguredShuangpinSchema(json::value_to<std::string>(data.at("value")));
    if (path == "input.wubi_schema")
        return SetConfiguredWubiSchema(json::value_to<std::string>(data.at("value")));
    if (path == "input.second_third_semicolon_quote")
        return SetConfiguredSecondThirdSemicolonQuote(json::value_to<bool>(data.at("value")));
    if (path == "input.word_to_character")
        return SetConfiguredWordToCharacterEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.word_to_character_keys")
        return SetConfiguredWordToCharacterKeys(json::value_to<std::string>(data.at("value")));
    if (path == "input.enumeration_comma_backslash")
        return SetConfiguredEnumerationCommaBackslashEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.enumeration_comma_slash")
        return SetConfiguredEnumerationCommaSlashEnabled(json::value_to<bool>(data.at("value")));
    if (path == "input.punctuation_lock")
        return SetConfiguredPunctuationLock(json::value_to<std::string>(data.at("value")));
    constexpr std::string_view input_section_prefix = "input.";
    constexpr std::string_view fuzzy_prefix = "input.fuzzy_";
    // 精确分支必须在前：总开关键同样命中 fuzzy_ 前缀，不能靠 prefix setter 拒绝它。
    if (path == "input.fuzzy_pinyin")
        return SetConfiguredFuzzyPinyinEnabled(json::value_to<bool>(data.at("value")));
    if (path.rfind(fuzzy_prefix, 0) == 0)
        return SetConfiguredFuzzyPinyinRule(path.substr(input_section_prefix.size()),
                                            json::value_to<bool>(data.at("value")));
    if (path == "appearance.tsf_preedit_style")
        return SetConfiguredTsfPreeditStyle(json::value_to<std::string>(data.at("value")));
    if (path == "appearance.tsf_preedit_shuangpin_quanpin")
        return SetConfiguredTsfPreeditShuangpinQuanpin(json::value_to<bool>(data.at("value")));
    if (path == "appearance.candidate_window_fixed_width_ratio")
    {
        const json::value &value = data.at("value");
        const double ratio = value.is_double() ? value.as_double() : static_cast<double>(value.as_int64());
        return SetConfiguredCandidateWindowFixedWidthRatio(ratio);
    }
    if (path == "appearance.candidate_window_fixed_height_ratio")
    {
        const json::value &value = data.at("value");
        const double ratio = value.is_double() ? value.as_double() : static_cast<double>(value.as_int64());
        return SetConfiguredCandidateWindowFixedHeightRatio(ratio);
    }
    if (path == "appearance.candidate_skin")
        return SetConfiguredCandidateSkin(json::value_to<std::string>(data.at("value")));
    if (path == "appearance.candidate_ai_badge_style")
        return SetConfiguredCandidateAiBadgeStyle(json::value_to<std::string>(data.at("value")));
    if (path == "appearance.page_size")
        return SetConfiguredCandidatePageSize(static_cast<int>(data.at("value").as_int64()));
    if (path == "appearance.font")
        return SetConfiguredCandidateFont(json::value_to<std::string>(data.at("value")));
    if (path == "appearance.japanese_font")
        return SetConfiguredCandidateJapaneseFont(json::value_to<std::string>(data.at("value")));
    if (path == "appearance.fallback_fonts")
        return SetConfiguredCandidateFallbackFonts(
            json::value_to<std::vector<std::string>>(json::parse(json::value_to<std::string>(data.at("value")))));
    if (path == "appearance.english_font")
        return SetConfiguredCandidateEnglishFont(json::value_to<std::string>(data.at("value")));
    if (path == "appearance.font_size")
        return SetConfiguredCandidateFontSize(static_cast<int>(data.at("value").as_int64()));
    if (path == "appearance.candidate_window_preedit_font_size")
        return SetConfiguredCandidateWindowPreeditFontSize(static_cast<int>(data.at("value").as_int64()));
    if (path == "appearance.translation_font")
        return SetConfiguredCandidateTranslationFont(json::value_to<std::string>(data.at("value")));
    if (path == "appearance.translation_font_size")
        return SetConfiguredCandidateTranslationFontSize(static_cast<int>(data.at("value").as_int64()));
    if (path == "appearance.cand_text_color")
        return SetConfiguredCandidateTextColor(json::value_to<std::string>(data.at("value")));
    if (path == "appearance.first_candidate_text_color")
        return SetConfiguredFirstCandidateTextColor(json::value_to<std::string>(data.at("value")));
    if (path == "appearance.theme_mode")
        return SetConfiguredThemeMode(json::value_to<std::string>(data.at("value")));
    if (path == "general.caret_state_indicator_position")
        return SetConfiguredCaretStateIndicatorPosition(json::value_to<std::string>(data.at("value")));
    if (path == "general.diagnostic_log" || path == "general.candidate_window_diagnostic_log")
        return SetConfiguredDiagnosticLogEnabled(json::value_to<bool>(data.at("value")));
    if (path == "statistics.retention")
        return SetConfiguredStatisticsRetention(json::value_to<std::string>(data.at("value")));
    if (path == "general.floating_toolbar_scale")
    {
        const json::value &value = data.at("value");
        const double scale = value.is_double() ? value.as_double() : static_cast<double>(value.as_int64());
        return SetConfiguredFloatingToolbarScale(scale);
    }
    if (path == "general.floating_toolbar_font_size")
        return SetConfiguredFloatingToolbarFontSize(static_cast<int>(data.at("value").as_int64()));
    // Must precede the item prefix below, which would reject these as unknown items.
    if (path == "general.floating_toolbar_auto_hide_delay")
        return SetConfiguredFloatingToolbarAutoHideDelay(static_cast<int>(data.at("value").as_int64()));
    constexpr std::string_view toolbar_prefix = "general.floating_toolbar_";
    if (path.rfind(toolbar_prefix, 0) == 0)
        return SetConfiguredFloatingToolbarItemEnabled(path.substr(toolbar_prefix.size()),
                                                       json::value_to<bool>(data.at("value")));
    if (path == "general.candidate_translations")
        return SetConfiguredCandidateTranslationsEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.english_candidate_translations")
        return SetConfiguredEnglishCandidateTranslationsEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.english_candidate_translation_show_pos")
        return SetConfiguredEnglishCandidateTranslationShowPos(json::value_to<bool>(data.at("value")));
    if (path == "general.english_candidate_translation_single_sense")
        return SetConfiguredEnglishCandidateTranslationSingleSense(json::value_to<bool>(data.at("value")));
    if (path == "general.english_candidate_phonetics")
        return SetConfiguredEnglishCandidatePhonetics(json::value_to<bool>(data.at("value")));
    if (path == "general.cn_en_mixed_input_min_chars")
        return SetConfiguredEnglishMixedInputMinChars(static_cast<int>(data.at("value").as_int64()));
    if (path == "general.cn_en_mixed_input_first_page_count")
        return SetConfiguredEnglishMixedInputFirstPageCount(static_cast<int>(data.at("value").as_int64()));
    if (path == "association.sentence_collocation_model")
        return SetConfiguredAssocSentenceCollocationModel(json::value_to<std::string>(data.at("value")));
    if (path == "utility.radical_mode")
        return SetConfiguredRadicalModeEnabled(json::value_to<bool>(data.at("value")));
    if (path == "utility.date_time_date_format")
        return SetConfiguredDateTimeDateFormat(json::value_to<std::string>(data.at("value")));
    if (path == "utility.date_time_time_format")
        return SetConfiguredDateTimeTimeFormat(json::value_to<std::string>(data.at("value")));
    if (path == "utility.clipboard_history")
        return SetConfiguredClipboardHistoryEnabled(json::value_to<bool>(data.at("value")));
    if (path == "language_bar.enabled")
        return SetConfiguredLanguageBarEnabled(json::value_to<bool>(data.at("value")));
    if (path == "language_bar.show_ime_mode")
        return SetConfiguredLanguageBarShowImeMode(json::value_to<bool>(data.at("value")));
    if (path == "language_bar.show_double_single_byte")
        return SetConfiguredLanguageBarShowDoubleSingleByte(json::value_to<bool>(data.at("value")));
    if (path == "language_bar.show_punctuation")
        return SetConfiguredLanguageBarShowPunctuation(json::value_to<bool>(data.at("value")));
    if (path == "dr_dict.enabled")
        return SetConfiguredDrDictEnabled(json::value_to<bool>(data.at("value")));
    if (path == "dr_dict.lookup_candidate_ctrl_shift_enter")
        return SetConfiguredDrDictLookupCandidateHotkey(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_minus_equal")
        return SetConfiguredPagingMinusEqualEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_tab")
        return SetConfiguredPagingTabEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_comma_period")
        return SetConfiguredPagingCommaPeriodEnabled(json::value_to<bool>(data.at("value")));
    if (path == "general.paging_brackets")
        return SetConfiguredPagingBracketsEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.switch_language_shift")
        return SetConfiguredSwitchLanguageShiftEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.switch_language_ctrl")
        return SetConfiguredSwitchLanguageCtrlEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.switch_language_ctrl_alt_space")
        return SetConfiguredSwitchLanguageCtrlAltSpaceEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.toggle_japanese_ctrl_shift_r")
        return SetConfiguredJapaneseShortcutEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.toggle_character_set_ctrl_shift_f")
        return SetConfiguredCharacterSetShortcutEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.commit_pinyin_shift_enter")
        return SetConfiguredPinyinCommitShortcutEnabled(json::value_to<bool>(data.at("value")));
    if (path == "keybindings.language_switch_target")
        return SetConfiguredLanguageSwitchTarget(
            FanyImeMultilingualInput::TargetFromConfigName(json::value_to<std::string>(data.at("value"))));
    if (const std::size_t index = InputStateShortcutIndex(path); index < FanyImeInputStateShortcuts::Definitions.size())
        return data.at("value").is_string() &&
               SetConfiguredInputStateShortcut(index, json::value_to<std::string>(data.at("value")));
    if (path.rfind("frequency_adjustment.", 0) == 0)
    {
        const std::string key = path.substr(21);
        const json::value &value = data.at("value");
        if (value.is_string())
            return SetConfiguredFrequencyAdjustmentString(key, json::value_to<std::string>(value));
        if (value.is_int64())
            return SetConfiguredFrequencyAdjustmentInt(key, static_cast<int>(value.as_int64()));
        return false;
    }
    if (path.rfind("voice_input.", 0) == 0)
    {
        const std::string key = path.substr(12);
        const json::value &value = data.at("value");
        if (value.is_bool())
        {
            return SetConfiguredVoiceInputBool(key, json::value_to<bool>(value));
        }
        if (value.is_string())
            return SetConfiguredVoiceInputString(key, json::value_to<std::string>(value));
        if (value.is_int64())
            return SetConfiguredVoiceInputInt(key, static_cast<int>(value.as_int64()));
        return false;
    }
    if (path.rfind("ai_assistant.", 0) == 0)
    {
        std::string key = path.substr(13);
        const json::value &value = data.at("value");
        // `endpoint@<id>` / `model@<id>`：设置页按服务商写槽位。@ 不会出现在任何配置键名里，
        // 用它在一条 configUpdate 里指明目标服务商，宿主据此判断单值键要不要跟着改，
        // 不必拿后端此刻的活动服务商去猜页面在说哪一家。
        const size_t at = key.find('@');
        if (at != std::string::npos)
        {
            const std::string field = key.substr(0, at);
            const std::string provider = key.substr(at + 1);
            if ((field != "endpoint" && field != "model") || provider.empty() || !value.is_string())
                return false;
            return SetConfiguredAiAssistantProviderValue(provider, field, json::value_to<std::string>(value));
        }
        if (value.is_bool())
            return SetConfiguredAiAssistantBool(key, json::value_to<bool>(value));
        if (value.is_string())
            return SetConfiguredAiAssistantString(key, json::value_to<std::string>(value));
        if (value.is_int64())
            return SetConfiguredAiAssistantInt(key, static_cast<int>(value.as_int64()));
        return false;
    }
    if (path.rfind("tencent_tmt.", 0) == 0)
    {
        const json::value &value = data.at("value");
        return value.is_string() && SetConfiguredTencentTmtString(path.substr(std::string("tencent_tmt.").size()),
                                                                  json::value_to<std::string>(value));
    }
    if (path == "aliyun_mt.enabled")
        return SetConfiguredAliyunMtBool("enabled", json::value_to<bool>(data.at("value")));
    if (path.rfind("aliyun_mt.", 0) == 0)
    {
        const json::value &value = data.at("value");
        return value.is_string() && SetConfiguredAliyunMtString(path.substr(std::string("aliyun_mt.").size()),
                                                                json::value_to<std::string>(value));
    }
    if (path == "custom_translation.enabled")
        return SetConfiguredCustomTranslationBool("enabled", json::value_to<bool>(data.at("value")));
    if (path.rfind("custom_translation.", 0) == 0)
    {
        const json::value &value = data.at("value");
        return value.is_string() &&
               SetConfiguredCustomTranslationString(path.substr(std::string("custom_translation.").size()),
                                                    json::value_to<std::string>(value));
    }
    if (path == "niutrans.enabled")
        return SetConfiguredNiuTransBool("enabled", json::value_to<bool>(data.at("value")));
    if (path.rfind("niutrans.", 0) == 0)
    {
        const json::value &value = data.at("value");
        return value.is_string() && SetConfiguredNiuTransString(path.substr(std::string("niutrans.").size()),
                                                                json::value_to<std::string>(value));
    }
    if (path.rfind("bilibili_translate.", 0) == 0)
    {
        const json::value &value = data.at("value");
        return value.is_string() &&
               SetConfiguredBilibiliTranslateString(path.substr(std::string("bilibili_translate.").size()),
                                                    json::value_to<std::string>(value));
    }
    if (path == "translation.provider" || path == "translation.english_provider" ||
        path == "translation.english_target_language")
    {
        const json::value &value = data.at("value");
        return value.is_string() && SetConfiguredTranslationString(path.substr(std::string("translation.").size()),
                                                                   json::value_to<std::string>(value));
    }
    if (path.rfind("network.", 0) == 0)
    {
        const json::value &value = data.at("value");
        return value.is_string() && SetConfiguredNetworkString(path.substr(std::string("network.").size()),
                                                               json::value_to<std::string>(value));
    }
    if (path.rfind("sync.", 0) == 0)
    {
        const json::value &value = data.at("value");
        const std::string key = path.substr(std::string("sync.").size());
        if (value.is_bool())
            return SetConfiguredSyncBool(key, json::value_to<bool>(value));
        if (value.is_int64())
            return SetConfiguredSyncInt(key, static_cast<int>(value.as_int64()));
        if (value.is_string())
            return SetConfiguredSyncString(key, json::value_to<std::string>(value));
        return false;
    }
    if (path == "helpcode.shuangpin_helpcode")
        return SetConfiguredShuangpinHelpcodeEnabled(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_helpcode_direct")
        return SetConfiguredShuangpinHelpcodeDirect(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_helpcode_trigger_backtick")
        return SetConfiguredShuangpinHelpcodeTriggerBacktick(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_helpcode_trigger_semicolon")
        return SetConfiguredShuangpinHelpcodeTriggerSemicolon(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_helpcode_trigger_uppercase")
        return SetConfiguredShuangpinHelpcodeTriggerUppercase(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_mid_sentence_helpcode")
        return SetConfiguredShuangpinMidSentenceHelpcodeEnabled(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_mid_sentence_helpcode_backtick")
        return SetConfiguredShuangpinMidSentenceHelpcodeBacktick(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_mid_sentence_helpcode_semicolon")
        return SetConfiguredShuangpinMidSentenceHelpcodeSemicolon(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_mid_sentence_helpcode_uppercase")
        return SetConfiguredShuangpinMidSentenceHelpcodeUppercase(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_direct_helpcode")
        return SetConfiguredShuangpinDirectHelpcodeEnabled(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_direct_helpcode_slash")
        return SetConfiguredShuangpinDirectHelpcodeSlash(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_direct_helpcode_uppercase")
        return SetConfiguredShuangpinDirectHelpcodeUppercase(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_direct_helpcode_end_trigger")
        return SetConfiguredShuangpinDirectHelpcodeEndTrigger(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.shuangpin_helpcode_schema")
        return SetConfiguredShuangpinHelpcodeSchema(json::value_to<std::string>(data.at("value")));
    if (path == "helpcode.quanpin_helpcode")
        return SetConfiguredQuanpinHelpcodeEnabled(json::value_to<bool>(data.at("value")));
    if (path == "helpcode.quanpin_helpcode_schema")
        return SetConfiguredQuanpinHelpcodeSchema(json::value_to<std::string>(data.at("value")));
    return false;
}
} // namespace settings_config_bridge
