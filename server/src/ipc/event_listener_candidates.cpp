// 候选页的构建与发布：按输入模式查候选（PrepareCandidateList）、组页并发布给候选窗，
// 以及调频用的排序键和翻页时的候选扩展。
#include "ipc/event_listener_internal.h"
#include <Windows.h>
#include <string>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <utility>
#include "ipc.h"
#include "ipc/candidate_display_text.h"
#include "ipc/candidate_expansion_policy.h"
#include "ipc/candidate_commit_guard_policy.h"
#include "ipc/queried_candidate_arrangement_policy.h"
#include "ipc/candidate_ui_owner.h"
#include "ipc/candidate_mixed_english_preservation.h"
#include "ipc/candidate_translation_query.h"
#include "ipc/candidate_wubi_code_hint_policy.h"
#include "ipc/input_key_policy.h"
#include "ipc/translation_page_visibility.h"
#include "utils/common_utils.h"
#include <utf8.h>
#include "global/globals.h"
#include "engine/common/helpcode_utils.h"
#include "engine/core/wubi_profile.h"
#include "engine/quanpin/quanpin_query.h"
#include "engine/quanpin/quanpin_utils.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "cloud/cloud_translation.h"
#include "conversion/chinese_converter.h"
#include "english/english_ime.h"
#include "config/ime_config.h"
#include "ai/jev_candidate_policy.h"
#include "settings/collocation_model.h"
#include "engine/local_modes/quick_phrase_query.h"
#include "engine/local_modes/date_time_query.h"
#include "engine/local_modes/emoji_query.h"
#include "engine/local_modes/kaomoji_query.h"
#include "engine/local_modes/symbol_query.h"
#include "engine/local_modes/jianpin_query.h"
#include "engine/local_modes/v_mode_query.h"
#include "engine/shuangpin/shuangpin_profile.h"
#include "mixed/date_time_candidates.h"
#include "log/candidate_diag_log.h"

using namespace event_listener_detail;

namespace
{
// The engine's local mode queries take a resolved ShuangpinProfile and default it to Xiaohe. The
// modules this file used to call resolved the *configured* scheme instead, so every call site here
// has to pass this explicitly: letting the default through would silently decode J mode, emoji and
// kaomoji as Xiaohe for anyone on Ziranma, Shoudao or Microsoft shuangpin.
const ShuangpinProfile &ConfiguredShuangpinProfile()
{
    return GetShuangpinProfile(GetConfiguredShuangpinSchema());
}

std::string BuildCurrentCandidatePage();
void PrepareCandidateTranslationRequest();

std::string g_candidate_translation_scope;

// 键的推导本身在 FanyImeIpc::CandidateTranslationQuery，发请求、组页和重绘判断都走这一个入口，两边的键才一致。
// 注音候选是原生繁体，没有简体底词，键取它的简体形式（OpenCC）；其余方案的键与转换无关。
bool CanonicalTranslationQuery(const WordItem &item, EnglishIme::TranslationQuery &query)
{
    return FanyImeIpc::CandidateTranslationQuery(
        item, query, [](const std::string &text) { return ChineseConverter::ToSimplified(text); });
}

// 只认开关打开的那一边：英文候选的译文由英文候选那边的开关管，中文里混输的英文也一样。
bool BuildTranslationQuery(const WordItem &item, EnglishIme::TranslationQuery &query)
{
    return CanonicalTranslationQuery(item, query) && CandidateTranslationsEnabledFor(query.direction);
}

bool IsQuickPhraseInput(const std::string &raw)
{
    return g_quick_phrase_triggered && raw.size() > 1 && raw.front() == 'K' &&
           std::all_of(raw.begin() + 1, raw.end(), [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; });
}

// 快捷短语混进全拼/双拼的普通候选（Shift+K 模式另走
// IsQuickPhraseInput）：按整串编码精确匹配，只在输入是纯小写字母、不在造词、光标前缀
// 没截断时出现。整组插在第 slot 个普通候选之前，槽位由调频学出来，最大是每页候选数减一：
// 组前面最多有这么多个普通候选。放置在繁体写法展开之前，按候选个数数；前面的候选展开出多种写法时，
// 组在显示上随之后移，可能落到第二页。
// 不看辅助码：双拼开着辅助码时，任何「完整音节 + 一个字母」的奇数长编码（dia = di + a）
// 都会被认成带辅助码，按辅助码拦掉就等于这类编码永远出不来。整串精确等于用户自定义的
// 编码时，按短语处理。
void PlaceQuickPhrases(std::vector<WordItem> &items, const std::string &current_input, uint64_t client_id)
{
    const SchemeType scheme = g_inputSession->current_scheme_type();
    if (!GetConfiguredMixedCandidatesEnabled() || !GetConfiguredQuickPhraseCandidatesEnabled() ||
        (scheme != SchemeType::Quanpin && scheme != SchemeType::Shuangpin) ||
        GlobalIme::composition.creating_word.active || g_inputSession->prefix_end() != current_input.size() ||
        current_input.empty() || !std::all_of(current_input.begin(), current_input.end(), [](unsigned char ch) {
            return ch >= 'a' && ch <= 'z';
        }))
        return;
    const bool allow_long = ClientNegotiatedLongQuickPhrase(client_id);
    auto phrases = metasequoia::local_modes::query_quick_phrases_by_code(current_input, 20, allow_long).candidates;
    if (!allow_long)
        items.erase(std::remove_if(items.begin(), items.end(),
                                   [](const WordItem &item) {
                                       return item.source == CandidateSource::QuickPhrase &&
                                              QuickPhraseText::NeedsLongCommit(item.word);
                                   }),
                    items.end());
    if (phrases.empty())
        return;
    std::size_t slot = 0;
    if (GetConfiguredQuickPhraseFrequencyEnabled() && GetConfiguredFrequencyAdjustment().mode != "disabled")
    {
        const int stored = user_dictionary::quick_phrase_slot(user_dictionary::default_user_db_path(), current_input);
        const int max_slot = (std::max)(GetConfiguredCandidatePageSize() - 1, 0);
        slot = static_cast<std::size_t>(std::clamp(stored, 0, max_slot));
    }
    metasequoia::local_modes::place_quick_phrases(items, std::move(phrases), slot);
}

// 日期时间混入普通候选的唤醒词，与 Shift+T 模式同一套（rq / riqi / date、sj / shijian / time、
// xq / xingqi / week / day、rqsj / sjrq / riqishijian / shijianriqi / datetime）。整串精确匹配才算：全拼直接认原始
// 输入；双拼的整拼要按方案换算，shijian 在小鹤里打成 uijm，所以再拿换算出的全拼认一次。
std::string DateTimeMixedKeyword(const std::string &current_input, SchemeType scheme)
{
    if (current_input.empty() || !std::all_of(current_input.begin(), current_input.end(),
                                              [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; }))
        return {};
    if (metasequoia::local_modes::is_date_time_keyword(current_input))
        return current_input;
    if (scheme != SchemeType::Shuangpin)
        return {};
    std::string quanpin = g_inputSession->get_quanpin();
    quanpin.erase(std::remove_if(quanpin.begin(), quanpin.end(), [](char ch) { return ch == '\'' || ch == ' '; }),
                  quanpin.end());
    return metasequoia::local_modes::is_date_time_keyword(quanpin) ? quanpin : std::string{};
}

// 符号混输按整串编码查。双拼的按键串是音节码，用户要的是它读出来的全拼（小鹤 sj 是 san → ③），
// 所以先查换算出的全拼；全拼查不到再查原始按键，alpha 这类不是音节的编码在双拼下照样能混。
std::vector<std::string> SymbolMixedCodes(const std::string &current_input, SchemeType scheme)
{
    if (current_input.empty() || !std::all_of(current_input.begin(), current_input.end(),
                                              [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; }))
        return {};
    std::vector<std::string> codes;
    if (scheme == SchemeType::Shuangpin)
    {
        std::string quanpin = g_inputSession->get_quanpin();
        quanpin.erase(std::remove_if(quanpin.begin(), quanpin.end(), [](char ch) { return ch == '\'' || ch == ' '; }),
                      quanpin.end());
        if (!quanpin.empty() && quanpin != current_input)
            codes.push_back(std::move(quanpin));
    }
    codes.push_back(current_input);
    return codes;
}

// U 模式（部件拆字反查）：唤醒键 U 之后已经输入了至少一个部件字母才算一次可查询的输入。
bool IsRadicalInput(const std::string &raw)
{
    return IsRadicalCompositionActive(raw) && raw.size() > 1;
}

// Shift+T 后面那一串按当前方案归一：双拼的整拼唤醒词（小鹤 uijm）换成全拼 shijian，其余原样。
std::string DateTimeQueryInput(const std::string &raw)
{
    return metasequoia::local_modes::date_time_query_input(raw.substr(1), g_inputSession->current_scheme_type(),
                                                           ConfiguredShuangpinProfile());
}

bool IsDateTimeInput(const std::string &raw)
{
    if (!IsDateTimeCompositionActive(raw) || raw.size() <= 1)
        return false;
    return metasequoia::local_modes::is_date_time_query(DateTimeQueryInput(raw));
}

bool IsEmojiInput(const std::string &raw)
{
    return IsEmojiCompositionActive(raw) && raw.size() > 1;
}

bool IsKaomojiInput(const std::string &raw)
{
    return IsKaomojiCompositionActive(raw) && raw.size() > 1;
}

bool IsSymbolInput(const std::string &raw)
{
    return IsSymbolCompositionActive(raw) && raw.size() > 1;
}

bool IsJianpinInput(const std::string &raw)
{
    return IsJianpinCompositionActive(raw) && raw.size() > 1 &&
           std::all_of(raw.begin() + 1, raw.end(),
                       [](unsigned char ch) { return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z'); });
}
} // namespace

namespace event_listener_detail
{
void EnsureCandidatePageReady()
{
    if (!Global::candidate_ui.page_words.empty())
    {
        return;
    }
    if (Global::candidate_ui.items.empty())
    {
        return;
    }
    BuildCurrentCandidatePage();
}

std::wstring BuildUiLessCandidatePageW(size_t budget)
{
    EnsureCandidatePageReady();
    auto &ui = Global::candidate_ui;
    if (ui.page_words.empty() && !ui.items.empty())
    {
        BuildCurrentCandidatePage();
    }
    std::wstring page;
    const size_t count = ui.page_words.size();
    std::vector<std::wstring> previews;
    size_t needed = count ? count - 1 : 0;
    for (const auto &word : ui.page_words)
    {
        auto preview = FanyImeIpc::QuickPhraseDisplayText(word);
        // A literal delimiter would become an extra host-drawn candidate or payload field.
        std::replace(preview.begin(), preview.end(), L',', L'，');
        std::replace(preview.begin(), preview.end(), L'\t', L' ');
        needed += preview.size();
        previews.push_back(std::move(preview));
    }
    for (size_t i = 0; i < count; ++i)
    {
        if (i)
            page += L',';
        if (needed <= budget)
            page += previews[i];
        else
        {
            const size_t separators = count - i - 1;
            const size_t left = budget > page.size() + separators ? budget - page.size() - separators : 0;
            page += FanyImeIpc::ClipPreview(previews[i], left / (count - i));
        }
    }
    return page;
}

std::vector<std::string> CurrentPageTranslationKeys()
{
    const auto &ui = Global::candidate_ui;
    return FanyImeIpc::VisiblePageTranslationKeys(
        ui.items, ui.current_page_start(), ui.current_page_count(), [](const WordItem &item) {
            EnglishIme::TranslationQuery query;
            return BuildTranslationQuery(item, query) ? std::move(query.key) : std::string{};
        });
}
} // namespace event_listener_detail

namespace
{
// 卷轴展开面板一次最多带出的后续候选数。滚到底部时界面会请求再展开一批，
// 已加载的候选超过这个数时只显示前面这些。
constexpr size_t kExpandedCandidateLimit = 300;

std::string BuildCurrentCandidatePage()
{
    auto &ui = Global::candidate_ui;
    ui.clear_page();
    const SchemeType current_scheme = g_inputSession->current_scheme_type();
    const bool uppercase_all_helpcodes = current_scheme == SchemeType::Quanpin;
    // 副候选框里装的是译文，不是这次输入的候选：助记码、云/AI 角标和「右侧译文」都不适用，
    // 而且 g_candidate_translation_glosses 还留着原候选的译文，照常查会把译文再标注一遍。
    const bool translation_page = g_translation_candidates_active;
    const bool show_helpcodes =
        !translation_page && ((current_scheme == SchemeType::Shuangpin && IsConfiguredShuangpinHelpcodeHintShown()) ||
                              (current_scheme == SchemeType::Quanpin && GetConfiguredQuanpinHelpcodeEnabled() &&
                               GetConfiguredShowQuanpinHelpcodeInCandidateWindow()));
    // U 模式（部件拆字反查）：候选上反显该字的注音。annotation 在这个模式下专属注音，辅助码
    // 提示不在该模式出现（候选来源是 Generated，本来也不走辅助码的整句规则）。
    const bool radical_mode = IsRadicalCandidateListActive();
    // 五笔混输里拼音查出来的候选，在词后附上该词的五笔全码，用户边用拼音边看五笔怎么敲。
    // 五笔码注解的闸门在 ipc/candidate_wubi_code_hint_policy.h 里，脱离 IPC 全局状态也能自动验证。
    // UILess 宿主自绘，页里的注解没人读，不必为此查表（同 phonetics_allowed）。
    FanyImeIpc::WubiCodeHintContext wubi_hint_context;
    wubi_hint_context.session_scheme = current_scheme;
    wubi_hint_context.mixed_pinyin = GetConfiguredWubiMixedPinyin();
    wubi_hint_context.hint_enabled = GetConfiguredWubiCodeHint();
    wubi_hint_context.ui_less_mode = IsUiLessMode();
    wubi_hint_context.sub_page_active = IsCandidateSubPageActive();
    wubi_hint_context.radical_page = radical_mode;
    wubi_hint_context.translation_page = translation_page;

    // 组页时读一次徽标配置，循环内不再逐条查
    // AI 联想候选的来源徽标随配置切换（🤖 / 🐳），同样每次组页解析一次。
    const std::string ai_badge = AiSuggestionBadge(GetConfiguredCandidateAiBadgeStyle());
    const bool show_sentence_source_badge = GetConfiguredAssocSentenceSourceBadge();
    const bool show_autocorrect_marker = GetConfiguredQuanpinAutocorrectMarker();
    // 译文的显示方式中文候选、英文候选（含中文里混输的英文）各一套。
    const bool show_translation_pos = GetConfiguredCandidateTranslationShowPos();
    const bool single_translation_sense = GetConfiguredCandidateTranslationSingleSense();
    const bool show_english_translation_pos = GetConfiguredEnglishCandidateTranslationShowPos();
    const bool single_english_translation_sense = GetConfiguredEnglishCandidateTranslationSingleSense();
    // 音标：英文候选标它自己（不依赖英文候选翻译开关）；中文候选只在译成英语时标英文译文的音标。
    const bool phonetics_allowed = !translation_page && !IsUiLessMode() && !IsCandidateSubPageActive();
    const bool english_phonetics = phonetics_allowed && GetConfiguredEnglishCandidatePhonetics();
    const bool chinese_phonetics =
        phonetics_allowed && GetConfiguredCandidateTranslationPhonetics() &&
        TranslationTargetLanguage(EnglishIme::TranslationDirection::ChineseToEnglish) == "en";
    std::vector<std::string> missing_phonetics;
    // 徽标开启时才解析模型包的来源标签，每次组页解析一次，不逐候选查。标签由目录条目
    // 自己声明（万象/八股/墨奇），各家互不冒名；激活值留空时不产生整句候选，徽章分支
    // 不会被走到。
    const std::string collocation_badge =
        show_sentence_source_badge
            ? " 〔" + std::string(collocation::BadgeForModel(GetConfiguredAssocSentenceCollocationModel())) + "〕"
            : std::string();

    const int start = ui.current_page_start();
    const int loop = ui.current_page_count();

    int maxCount = 0;
    std::string candidate_string;
    const std::string typed_pinyin =
        current_scheme == SchemeType::Shuangpin && GlobalIme::composition.has_shuangpin_forms()
            ? GlobalIme::composition.shuangpin_quanpin_segmentation
            : g_inputSession->get_pinyin_segmentation();
    std::vector<std::string> page_output_texts;
    page_output_texts.reserve(loop);
    std::vector<CandidateViewItem> page_candidate_views;
    page_candidate_views.reserve(loop);
    for (int i = 0; i < loop; i++)
    {
        const WordItem &item = ui.items[start + i];
        page_output_texts.push_back(CandidateOutputText(item));
        CandidateViewItem view;
        // 含换行的候选用首行加 ↵ 显示（目前只有多行快捷短语）。提交与调频读 item.word，不受影响。
        view.text = FanyImeIpc::QuickPhraseDisplayText(page_output_texts.back());
        if (show_autocorrect_marker && !item.corrected_from.empty() && !item.jianpin_expansion)
        {
            // Correction-sourced candidates carry a light visible marker (PRD R5/AC7),
            // unless the user turned it off via quanpin.autocorrect_marker.
            // jianpin_expansion marks a pure abbreviation expansion: it keeps
            // corrected_from for preedit and ranking, but it is not a typo repair,
            // so it stays unmarked.
            // Only the display text is touched: commits, word frequency updates and
            // pinned-position lookups read item.word / page_words and must never see
            // the marker suffix.
            view.text += "*";
        }
        page_candidate_views.push_back(std::move(view));
    }
    ApplyFuzzyPinyinHintsToPage(ui.items.begin() + start, ui.items.begin() + start + loop, page_candidate_views,
                                current_scheme, typed_pinyin, quanpin::split_segments,
                                quanpin::canonical_umlaut_spelling);
    for (int i = 0; i < loop; i++)
    {
        const auto &item = ui.items[start + i];
        const std::string &word = page_output_texts[i];

        CandidateViewItem view = std::move(page_candidate_views[i]);
        if (radical_mode)
        {
            // U 模式：候选上反显该字的读音（多音字最多两个，逗号分隔的原文由表带来）。读音随
            // 拆字表烘进来（见 engine/radical/NOTICE.md），表里查不到的极生僻字留空，属可接受降级。
            // 只有逗号的脏数据会让 ReadingAnnotation 返回空串，别再拼出一个空白注解。
            if (const std::string annotation = FanyImeIpc::ReadingAnnotation(item.reading); !annotation.empty())
            {
                view.annotation = " " + annotation;
            }
        }
        else if (item.source == CandidateSource::Generated && show_helpcodes)
        {
            // Generated whole-sentence candidates carry the raw spelling in
            // item.pinyin.  When helpcodes are enabled, do not expose that
            // full preedit; sentence annotations must use the normal
            // first/last-character helpcode rule instead.  If the helpcode
            // cannot be computed, leave the annotation empty rather than
            // falling back to the raw preedit.
            view.annotation = g_inputSession->get_helpcode_annotation(item.word, uppercase_all_helpcodes);
        }
        // 英文、日期、快捷短语这类合成候选的 word 不是词库里的词，注解与反查都先按来源排掉。
        // 辅助码提示只在拼音/双拼会话出现，与五笔码互斥，用 else if 把「一条候选只有一个注解
        // 来源」写进结构。
        if (show_helpcodes && !FanyImeIpc::IsSynthesizedCandidateSource(item.source))
            view.annotation = g_inputSession->get_helpcode_annotation(item.word, uppercase_all_helpcodes);
        else if (FanyImeIpc::WubiCodeHintAnnotatesRow(wubi_hint_context, item.source, item.scheme))
            view.annotation = g_inputSession->get_wubi_code_annotation(item.word);
        if (!IsCandidateSubPageActive() && item.word == JevSelectionWord() && Jev::IsPoolSource(item) &&
            item.fixed_position == 0)
            view.badge = " 〔Jev〕";
        else if (item.source == CandidateSource::CloudSuggestion)
            view.badge = " ☁️";
        else if (item.source == CandidateSource::AiSuggestion)
            view.badge = ai_badge;
        // 整句来源标签与设置页名称保持一致，方便同时比较四个来源。两家选中同一句时只剩一行，
        // 标签归先保留下来的来源；开启去重补位后，其余来源会改为显示自己的下一条不同结果。
        // Generated/Fallback 也被原样上屏、英文、日期等合成候选借用，只有引擎标了整句联想的才挂标签。
        // 设置页可整体关闭这组标签，候选本身和排序不受影响。
        else if (show_sentence_source_badge)
        {
            if (item.source == CandidateSource::Generated && item.sentence_association)
                view.badge = " 〔Trigram〕";
            else if (item.source == CandidateSource::Fallback && item.sentence_association)
                view.badge = " 〔Unigram〕";
            else if (item.source == CandidateSource::NeuralDesktop)
                view.badge = " 〔神经D〕";
            else if (item.source == CandidateSource::NeuralKeyboard)
                view.badge = " 〔神经K〕";
            else if (item.source == CandidateSource::Collocation)
                view.badge = collocation_badge;
        }
        view.fixed_position = item.fixed_position > 0;
        std::string raw_translation;
        bool dictionary_translation = false;
        EnglishIme::TranslationQuery translation_query;
        const bool has_query = !translation_page && CanonicalTranslationQuery(item, translation_query);
        const bool english_source =
            has_query && translation_query.direction == EnglishIme::TranslationDirection::EnglishToChinese;
        if (has_query && CandidateTranslationsEnabledFor(translation_query.direction))
        {
            const auto gloss = g_candidate_translation_glosses.find(TranslationIdentity(translation_query));
            if (gloss != g_candidate_translation_glosses.end())
            {
                raw_translation = gloss->second.text;
                dictionary_translation = gloss->second.from_dictionary;
            }
        }
        const bool single_sense = english_source ? single_english_translation_sense : single_translation_sense;
        view.translation = FanyImeIpc::FormatTranslationGlossForDisplay(
            raw_translation, english_source ? show_english_translation_pos : show_translation_pos, single_sense,
            single_sense && dictionary_translation);
        std::string phonetic_term;
        if (english_source && english_phonetics)
            phonetic_term = translation_query.key;
        else if (has_query && !english_source && chinese_phonetics && !raw_translation.empty())
            phonetic_term = FanyImeIpc::TranslationPhoneticTerm(raw_translation);
        if (!phonetic_term.empty())
        {
            const auto phonetic = g_candidate_phonetics.find(phonetic_term);
            if (phonetic != g_candidate_phonetics.end())
                view.phonetic = phonetic->second;
            else if (std::find(missing_phonetics.begin(), missing_phonetics.end(), phonetic_term) ==
                     missing_phonetics.end())
                missing_phonetics.push_back(std::move(phonetic_term));
        }
        const std::string visible = view.text + view.annotation + view.badge;
        const int display_length = static_cast<int>(utf8::distance(visible.begin(), visible.end()));
        candidate_string += CandidateViewHtml(view);
        // Ctrl+Enter consumes the original senses, independently of display preferences.
        ui.page_glosses.push_back(string_to_wstring(raw_translation));
        ui.page_views.push_back(std::move(view));
        maxCount = (std::max)(maxCount, display_length);
        ui.page_words.push_back(string_to_wstring(word));
        if (i < loop - 1)
        {
            candidate_string += ",";
        }
    }

    // 这一页还没查过的音标一批发给英文词库线程；答复回来之前重组同一页不再重复请求。
    if (!missing_phonetics.empty())
    {
        std::string request;
        for (const auto &term : missing_phonetics)
            request += term + '\n';
        if (request != g_candidate_phonetics_request)
        {
            g_candidate_phonetics_request = std::move(request);
            EnglishIme::RequestPhonetics(std::move(missing_phonetics));
        }
    }

    if (maxCount > 2)
    {
        ui.cur_page_max_word_len = maxCount;
    }
    ui.cur_page_item_cnt = loop;
    if (!ui.page_words.empty())
    {
        ui.selected_index_in_page = std::clamp(ui.selected_index_in_page, 0, loop - 1);
        ui.selected_text = ui.page_words[ui.selected_index_in_page];
    }
    return candidate_string;
}

void PrepareCandidateTranslationRequest()
{
    const bool japanese = g_inputSession && g_inputSession->current_scheme_type() == SchemeType::JapaneseRomaji;
    const bool enabled = AnyCandidateTranslationsEnabled() && !IsUiLessMode() && !japanese;
    auto &ui = Global::candidate_ui;
    if (IsCandidateSubPageActive())
    {
        // 译文页、日期页不再查译文。已经取出的 glosses 也不能清，退出子模式后原候选还要用。
        return;
    }
    if (!enabled)
    {
        g_candidate_translation_glosses.clear();
    }
    if (!enabled || ui.items.empty())
    {
        // An empty page (English mode between keystrokes, or the end of a
        // composition) only cancels the pending lookups; the cache stays for
        // the next page.
        if (!g_candidate_translation_signature.empty())
        {
            g_candidate_translation_signature.clear();
            EnglishIme::ClearTranslations();
            CloudTranslation::Clear();
        }
        return;
    }
    const std::string scope = CloudTranslation::ActiveProviderScope();
    if (scope != g_candidate_translation_scope)
    {
        g_candidate_translation_scope = scope;
        g_candidate_translation_glosses.clear();
    }

    std::vector<EnglishIme::TranslationQuery> queries;
    std::string signature;
    const int start = ui.current_page_start();
    const int count = ui.current_page_count();
    for (int i = 0; i < count; ++i)
    {
        EnglishIme::TranslationQuery query;
        if (!BuildTranslationQuery(ui.items[start + i], query))
            continue;
        const std::string identity = TranslationIdentity(query);
        signature += std::to_string(identity.size()) + ":" + identity;
        if (std::none_of(queries.begin(), queries.end(), [&](const auto &existing) {
                return existing.key == query.key && existing.direction == query.direction;
            }))
            queries.push_back(std::move(query));
    }

    if (signature == g_candidate_translation_signature)
        return;
    g_candidate_translation_signature = std::move(signature);
    CloudTranslation::Clear();
    EnglishIme::RequestTranslations(
        std::move(queries), TranslationTargetLanguage(EnglishIme::TranslationDirection::EnglishToChinese) == "zh",
        TranslationTargetLanguage(EnglishIme::TranslationDirection::ChineseToEnglish) == "en");
}

// Copy the page the worker just finished into an immutable value for the CandidatePages module. This is the single
// build point: set_items() and clear_page() are only intermediate steps of a rebuild, so publishing there would hand
// the UI a half-built page.
FanyImeIpc::CandidatePage BuildCandidatePageValue(const std::wstring &candidate_string)
{
    const auto &ui = Global::candidate_ui;
    auto snapshot = std::make_shared<Global::CandidatePageSnapshot>();
    snapshot->page_views = ui.page_views;
    snapshot->page_words = ui.page_words;
    snapshot->candidate_string = candidate_string;
    snapshot->page_index = ui.page_index;
    snapshot->page_start = ui.current_page_start();
    snapshot->selected_index_in_page = ui.selected_index_in_page;
    // 字母选词只在 V 组合且列表真是候选时成立：只剩兜底原样串时按字母选中的是同一套键，但列表不是候选。
    snapshot->letter_labels = !g_english_input_mode &&
                              IsVModeCompositionActive(GlobalIme::composition.raw_input_with_cases) &&
                              !ui.items.empty() && ui.items.front().source == CandidateSource::Generated;
    snapshot->page_count = ui.current_page_count();
    snapshot->page_item_count = ui.cur_page_item_cnt;
    snapshot->has_previous_page = ui.has_prev_page();
    snapshot->has_next_page =
        ui.has_next_page() || (ui.is_current_page_full() && FanyNamedPipe::CanExpandCandidatesKeepingPagePosition());
    if (Global::candidate_expand_panel_open.load(std::memory_order_acquire) && !IsUiLessMode())
    {
        // 展开面板只显示文字，徽标、辅助码与译文仍只在首行（当前页）上。
        const size_t start = static_cast<size_t>(ui.current_page_start() + ui.current_page_count());
        const size_t end = (std::min)(ui.items.size(), start + kExpandedCandidateLimit);
        snapshot->expanded_start = static_cast<int>(start);
        for (size_t i = start; i < end; ++i)
            snapshot->expanded_words.push_back(
                string_to_wstring(FanyImeIpc::QuickPhraseDisplayText(CandidateOutputText(ui.items[i]))));
    }
    if (!ui.page_words.empty())
    {
        const int highlighted = ui.current_page_start() + ui.selected_index_in_page;
        if (highlighted >= 0 && static_cast<size_t>(highlighted) < ui.items.size())
            snapshot->dr_dict_dock_word =
                string_to_wstring(FanyNamedPipe::DrDictDockWord(ui.items[static_cast<size_t>(highlighted)]));
    }

    FanyImeIpc::CandidatePage page;
    page.input = g_inputSession ? g_inputSession->get_pinyin_sequence_with_cases() : std::string{};
    // 页大小变化会重排整个列表；旧布局的绘制回显不得盖到新页上。
    const int page_size = ui.page_size > 0 ? ui.page_size : GetConfiguredCandidatePageSize();
    page.layout_epoch = static_cast<std::uint64_t>(page_size);
    page.page_size = page_size;
    page.snapshot = std::move(snapshot);
    page.items = std::make_shared<const std::vector<WordItem>>(ui.items);
    return page;
}

FanyImeIpc::CandidatePage BuildPublishableCandidatePage()
{
    RefreshJevSelection();
    PrepareCandidateTranslationRequest();
    const std::string candidate_string = BuildCurrentCandidatePage();
    // Host-drawn UI wants plain words (Microsoft IME style), not helpcodes.
    const std::wstring published = IsUiLessMode() ? BuildUiLessCandidatePageW() : string_to_wstring(candidate_string);
    return BuildCandidatePageValue(published);
}
} // namespace

namespace event_listener_detail
{
void RefreshCandidatePageUi(bool show_window)
{
    auto page = BuildPublishableCandidatePage();
    CAND_DIAG_LOGF(L"candidate UI refreshed show={} uiless={} items={} page_words={} selected={} page={} "
                   L"serialized_units={}",
                   show_window, IsUiLessMode(), Global::candidate_ui.items.size(),
                   Global::candidate_ui.page_words.size(), Global::candidate_ui.selected_index_in_page,
                   Global::candidate_ui.page_index, page.snapshot ? page.snapshot->candidate_string.size() : 0);
    if (show_window)
        ShowCandidatePage(std::move(page));
    else
        PublishCandidatePage(std::move(page));
}

void RefreshCandidatePageUiAsync()
{
    auto page = BuildPublishableCandidatePage();
    if (IsUiLessMode())
    {
        PublishCandidatePage(std::move(page));
        return;
    }
    UpdateCandidatePage(std::move(page));
}
} // namespace event_listener_detail

namespace FanyNamedPipe
{
std::string CurrentRankingContextKey()
{
    if (g_inputSession)
    {
        const std::string raw = g_inputSession->get_pinyin_sequence_with_cases();
        if (IsJianpinCompositionActive(raw) && raw.size() > 1)
            return metasequoia::local_modes::jianpin_ranking_context(
                raw.substr(1), g_inputSession->current_scheme_type(), ConfiguredShuangpinProfile());
    }
    std::string converted = g_inputSession->get_quanpin();
    if (converted.empty())
        converted = g_inputSession->get_pinyin_segmentation();
    if (g_inputSession->get_pinyin_sequence().size() == 1)
        return converted;
    std::string plain = converted;
    plain.erase(std::remove(plain.begin(), plain.end(), '\''), plain.end());
    // 与引擎侧 InputSession::position_context 同一规则（quanpin::correction_aliases_enabled 只看
    // 换位、邻键两个开关）：全拼跟纠错开关走，双拼保持原样。
    const bool correction_aliases = g_inputSession->current_scheme_type() == SchemeType::Shuangpin ||
                                    GetConfiguredQuanpinAutocorrectTransposition() ||
                                    GetConfiguredQuanpinAutocorrectNeighbor();
    const auto cuts = quanpin::cut_pinyin_by_mode(plain, "correction", correction_aliases);
    return cuts.empty() ? converted : quanpin::join_segments(cuts.front());
}

std::string EnglishInputKey()
{
    std::string key = g_inputSession->get_pinyin_sequence_with_cases();
    if (IsYModeInput(key))
        key = key.substr(1);
    std::transform(key.begin(), key.end(), key.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return key;
}

std::string EnglishRankingContextKey()
{
    return "english:" + EnglishInputKey();
}

int EnglishSlotMaximum()
{
    return (std::max)(GetConfiguredCandidatePageSize() - 1, 1);
}

FanyImeIpc::EnglishPlacement CurrentEnglishPlacement(const std::vector<WordItem> &items)
{
    // 每页候选数没有英文时也要给：混输 emoji 的首个靠它放到首页末位。
    FanyImeIpc::EnglishPlacement placement = FanyImeIpc::EnglishPlacementFromSettings(
        GetConfiguredAiAssistant().candidate_position, GetConfiguredCandidatePageSize(),
        GetConfiguredEnglishMixedInputFirstPageCount());
    // 没有英文候选就用不上，省掉一次用户库查询。
    if (!g_inputSession || std::none_of(items.begin(), items.end(), [](const WordItem &item) {
            return item.source == CandidateSource::EnglishDictionary;
        }))
        return placement;
    placement.input = EnglishInputKey();
    placement.require_exact = g_inputSession->reads_as_pinyin();
    // 完整拼音输入的整句是正常候选，只有简拼/不完整输入才把猜出来的整句藏掉。
    placement.hide_guessed_sentences = !g_inputSession->is_all_complete_pure_pinyin();
    // 调频关闭时不用学到的槽位，英文回到默认位置。
    if (GetConfiguredFrequencyAdjustment().mode != "disabled")
    {
        if (const auto slot = user_dictionary::english_slot(user_dictionary::default_user_db_path(), placement.input))
            placement.slot = static_cast<size_t>(std::clamp(*slot, 0, EnglishSlotMaximum()));
    }
    return placement;
}

namespace
{
// 当前候选列表按哪种字形显示：PrepareCandidateList 组页、RespellCandidatesForCharacterSetChange 切换字形时记下。
// 只在任务线程上读写。
std::string g_candidate_list_character_set;
std::optional<FanyImeIpc::CarriedHighlightSpelling> g_carried_highlight_spelling;
// PrepareCandidateList 组页时这张列表有没有按字形展开写法（简拼与普通拼音的候选有，V 模式、日期时间、
// Y 模式原文、补的整串候选这些没有）。没有展开的列表切换字形时不换写法。只在任务线程上读写。
bool g_candidate_list_spelled_by_character_set = false;

FanyImeIpc::OriginalInputState CurrentOriginalInputState()
{
    const std::string input = g_inputSession->get_pinyin_sequence_with_cases();
    FanyImeIpc::OriginalInputState state;
    state.scheme = g_inputSession->current_scheme_type();
    state.english_input_mode = g_english_input_mode;
    state.special_mode_active = IsSpecialModeCompositionActive(input) || g_r_mode_triggered;
    state.creating_word_active = GlobalIme::composition.creating_word.active;
    state.caret_at_end = g_inputSession->prefix_end() == input.size();
    state.candidate_sub_page_active = IsCandidateSubPageActive();
    return state;
}

bool CandidateListAcceptsExpansion()
{
    // 译文页、日期页是一份固定的列表，session 里再多的候选也不属于它。
    return !IsCandidateSubPageActive() &&
           !IsSpecialModeCompositionActive(GlobalIme::composition.raw_input_with_cases) && g_inputSession;
}
} // namespace

const std::string &CandidateListCharacterSet()
{
    return g_candidate_list_character_set;
}

bool CanExpandCandidatesKeepingPagePosition()
{
    return CandidateListAcceptsExpansion() && g_inputSession->can_expand_initial_candidates();
}

// Pulls the next batch of candidates out of the session without disturbing
// where the user currently is: set_items resets the page and the selection, so
// both are restored afterwards. Returns false when nothing more was loaded, or
// when everything loaded was already on the list.
bool ExpandCandidatesKeepingPagePosition()
{
    auto &ui = Global::candidate_ui;
    if (!CandidateListAcceptsExpansion() || !g_inputSession->expand_initial_candidates())
    {
        return false;
    }
    auto expanded = g_inputSession->get_candidates();
    user_dictionary::apply_fixed_positions(
        user_dictionary::default_user_db_path(), CurrentRankingContextKey(), expanded, true,
        [](const std::string &key, const std::string &value) { return g_inputSession->find_candidate(key, value); },
        g_inputSession->has_active_helpcode());
    PlaceQuickPhrases(expanded, g_inputSession->get_pinyin_sequence_with_cases(), SnapshotCandidateUiOwner().client_id);
    expanded = WithTraditionalVariants(std::move(expanded));
    expanded = FanyImeIpc::WithOriginalInputCandidate(
        std::move(expanded), g_inputSession->get_pinyin_sequence_with_cases(), CurrentOriginalInputState());
    return FanyImeIpc::SetExpandedCandidatesKeepingPagePosition(ui, std::move(expanded),
                                                                CurrentEnglishPlacement(ui.items));
}

// Moves one page in `offset`'s direction, expanding the candidate list first
// when the move would run off the end. Anything other than Unchanged needs a
// UI refresh.
PageMoveResult MoveCandidatePage(int offset)
{
    auto &ui = Global::candidate_ui;
    ui.begin_selection();
    if (offset > 0 && ui.is_next_page_partial_last_page())
    {
        // Populate the last partial page before entering it, so the first
        // display of that page is already full.
        ExpandCandidatesKeepingPagePosition();
    }
    else if (offset > 0 && !ui.has_next_page())
    {
        const bool current_page_was_full = ui.is_current_page_full();
        if (ExpandCandidatesKeepingPagePosition() && !current_page_was_full)
        {
            // Newly loaded items first fill the unused slots on the current last
            // page. Refresh that page instead of skipping those items by
            // advancing immediately.
            return PageMoveResult::CurrentPageRefilled;
        }
    }
    if (offset < 0 ? ui.has_prev_page() : ui.has_next_page())
    {
        ui.page_index += offset;
        return PageMoveResult::Moved;
    }
    return PageMoveResult::Unchanged;
}

int MoveToExpandedCandidate(int absolute_index, uint64_t generation)
{
    auto &ui = Global::candidate_ui;
    const auto expected = ExpandedItem(generation, absolute_index);
    if (ui.page_size <= 0 || !expected)
        return -1;
    const auto matches = [&](size_t index) {
        const auto &item = ui.items[index];
        return item.source == expected->source && item.pinyin == expected->pinyin && item.word == expected->word &&
               item.output_text == expected->output_text;
    };
    size_t index = static_cast<size_t>((std::max)(absolute_index, 0));
    if (index >= ui.items.size() || !matches(index))
    {
        index = 0;
        while (index < ui.items.size() && !matches(index))
            ++index;
        if (index >= ui.items.size())
            return -1;
    }
    ui.begin_selection();
    const auto [page, index_in_page] = ui.locate(static_cast<int>(index));
    ui.page_index = page;
    ui.selected_index_in_page = index_in_page;
    ui.clear_page();
    return ui.selected_index_in_page;
}

std::string CandidateDatabaseKey(const WordItem &item, const std::string &context_key)
{
    if (!item.canonical_pinyin.empty())
        return item.canonical_pinyin;
    if (g_inputSession->get_pinyin_sequence().size() == 1)
        return item.pinyin;
    auto segments = quanpin::split_segments(context_key);
    const size_t han_count = HelpcodeUtils::count_han_chars(item.word);
    if (segments.empty() || han_count == 0)
        return item.pinyin;
    if (segments.size() > han_count)
        segments.resize(han_count);
    return quanpin::join_segments(segments);
}

metasequoia::WubiProfile ConfiguredWubiProfile()
{
    // 配置读入时已把不认识的值归为 wubi86，这里的回退只防万一。
    return metasequoia::wubi_profile_from_name(GetConfiguredWubiSchema()).value_or(metasequoia::WubiProfile::Wubi86);
}

user_dictionary::DictionaryKind ConfiguredWubiDictionaryKind()
{
    return user_dictionary::wubi_dictionary_kind(ConfiguredWubiProfile());
}

std::string WubiRankingContextKey(const std::string &code)
{
    // 与引擎 InputSession::position_context 同一规则：86 沿用码本身，98、新世纪同一个码对应另一组字，
    // 加版本名前缀分开记，免得一版里的固定位置和调频计数串到另一版。
    const auto profile = ConfiguredWubiProfile();
    if (profile == metasequoia::WubiProfile::Wubi86)
        return code;
    return std::string(metasequoia::wubi_profile_name(profile)) + ":" + code;
}

std::pair<std::string, std::string> RankingKeysForCandidate(const WordItem &item)
{
    // 混输组合里五笔候选与拼音候选共存，按候选自己的方案选键：五笔候选写码表（context 是带版本前缀的码，
    // entry 是码表里的码），拼音候选写拼音词典。此时 CurrentRankingContextKey() 从 get_quanpin()
    // 取到的正是那串字母的拼音上下文，可以直接用。
    if (item.scheme == SchemeType::Wubi)
    {
        const std::string key =
            item.pinyin.empty() && g_inputSession ? g_inputSession->get_pinyin_sequence() : item.pinyin;
        return {WubiRankingContextKey(key), item.pinyin};
    }
    if (item.scheme == SchemeType::Zhuyin)
    {
        const std::string key =
            !item.canonical_pinyin.empty()
                ? item.canonical_pinyin
                : (!item.pinyin.empty() ? item.pinyin
                                        : (g_inputSession ? g_inputSession->get_pinyin_sequence() : std::string{}));
        return {"zhuyin:" + key, key};
    }
    const std::string context_key = CurrentRankingContextKey();
    return {context_key, CandidateDatabaseKey(item, context_key)};
}

// Stopwatch for the per-keystroke candidate build. Everything this function does
// runs on the shared task thread, so a stall anywhere in it delays the hide/show
// messages queued behind it — which is what reaches the screen as flicker. The
// splits exist to tell those segments apart: the engine candidate lookup and the
// user-dictionary fixed-position pass both touch a database, and only a
// measurement says which one is paying for it.
class CandidateBuildTimer
{
  public:
    // Milliseconds since the previous split, then restarts the segment.
    double Split()
    {
        const auto now = std::chrono::steady_clock::now();
        const double ms = std::chrono::duration<double, std::milli>(now - last_).count();
        last_ = now;
        return ms;
    }
    double TotalMs() const
    {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start_).count();
    }

  private:
    std::chrono::steady_clock::time_point start_ = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point last_ = start_;
};

std::vector<WordItem> PreservedMixedEnglishForInput(const std::vector<WordItem> &current, const std::string &input)
{
    if (input.empty() || !GetConfiguredMixedCandidatesEnabled() || !GetConfiguredEnglishCandidatesEnabled())
        return {};
    const SchemeType scheme = g_inputSession->current_scheme_type();
    if (scheme != SchemeType::Quanpin && scheme != SchemeType::Shuangpin)
        return {};
    return FanyImeIpc::PreservedMixedEnglish(current, input);
}

// 与 PrepareCandidateList 发混输请求时同一套条件：开关关了、光标截断了整串时，这些行本来就不会再查回来。
std::vector<WordItem> PreservedMixedRowsForInput(const std::vector<WordItem> &current, const std::string &input)
{
    if (input.empty() || !GetConfiguredMixedCandidatesEnabled())
        return {};
    const SchemeType scheme = g_inputSession->current_scheme_type();
    if (scheme != SchemeType::Quanpin && scheme != SchemeType::Shuangpin)
        return {};
    const bool whole_input = g_inputSession->prefix_end() == input.size();
    return FanyImeIpc::PreservedMixedRows(current, MixedRowsInput(), input, [&](CandidateSource source) {
        switch (source)
        {
        case CandidateSource::Emoji:
            return whole_input && GetConfiguredEmojiMixedInputEnabled();
        case CandidateSource::Kaomoji:
            return GetConfiguredKaomojiMixedInputEnabled();
        case CandidateSource::Symbol:
            return whole_input && GetConfiguredSymbolMixedInputEnabled();
        case CandidateSource::DateTime:
            return whole_input && GetConfiguredDateTimeCandidatesEnabled();
        default:
            return false;
        }
    });
}

// 普通候选的固定位置。五笔会话里五笔候选与（混输时追加的）拼音候选各按自己的上下文结算，分区规则与引擎
// InputSession::apply_candidate_positions 一致：五笔候选的上下文是带版本前缀的码（与写入时
// RankingKeysForCandidate 同一个键），不能拿码去按拼音切分；拼音候选照旧用拼音上下文。两区各自排好后按
// 「五笔在前、拼音在后」拼回，同词只留五笔那份。
static void ApplyFixedPositionsToQueriedCandidates(std::vector<WordItem> &items)
{
    const std::string user_db = user_dictionary::default_user_db_path();
    const bool single_letter = g_inputSession->get_pinyin_sequence().size() == 1;
    const bool helpcode = g_inputSession->has_active_helpcode();
    const auto find_in_session = [](const std::string &key, const std::string &value) {
        return g_inputSession->find_candidate(key, value);
    };
    if (g_inputSession->current_scheme_type() != SchemeType::Wubi)
    {
        user_dictionary::apply_fixed_positions(user_db, CurrentRankingContextKey(), items, single_letter,
                                               find_in_session, helpcode);
        return;
    }

    std::vector<WordItem> wubi_items;
    std::vector<WordItem> pinyin_items;
    for (auto &item : items)
        (item.scheme == SchemeType::Wubi ? wubi_items : pinyin_items).push_back(std::move(item));
    if (!wubi_items.empty())
        user_dictionary::apply_fixed_positions(user_db, WubiRankingContextKey(g_inputSession->get_pinyin_sequence()),
                                               wubi_items, single_letter, find_in_session, helpcode);
    // 会话的 find_candidate 查的是五笔码表，拼音分区不能拿它补词，固定在拼音上下文却不在本次结果里的词不补回。
    if (!pinyin_items.empty())
        user_dictionary::apply_fixed_positions(user_db, CurrentRankingContextKey(), pinyin_items, false, {}, helpcode);
    pinyin_items.erase(std::remove_if(pinyin_items.begin(), pinyin_items.end(),
                                      [&wubi_items](const WordItem &pinyin_item) {
                                          return std::any_of(wubi_items.begin(), wubi_items.end(),
                                                             [&pinyin_item](const WordItem &wubi_item) {
                                                                 return wubi_item.word == pinyin_item.word;
                                                             });
                                      }),
                       pinyin_items.end());
    items = std::move(wubi_items);
    items.insert(items.end(), std::make_move_iterator(pinyin_items.begin()),
                 std::make_move_iterator(pinyin_items.end()));
}

void PrepareCandidateList(uint64_t client_id, uint64_t activation_epoch)
{
    CandidateBuildTimer segment;
    // Zero means the branch taken this keystroke has no such segment, not that
    // the segment was instant.
    double queryMs = 0;
    double fixedPosMs = 0;

    auto &ui = Global::candidate_ui;
    // 界面线程随时可能改字形：展开、记下与组页显示（CandidateOutputText 读记下的值）都用这一次读到的字形。
    const std::string character_set = GetConfiguredCharacterSet();
    bool spelled_by_character_set = false;
    // 日期页的列表是选中入口时另查的，按会话重新组页就说明已经回到了普通候选。
    if (g_date_time_page_active)
    {
        g_date_time_page_active = false;
        g_date_time_page_keyword.clear();
        g_translation_saved_items.clear();
    }
    std::string pinyin = wstring_to_string(Global::PinyinString);
    const std::string current_input = g_inputSession->get_pinyin_sequence_with_cases();
    // 混输英文只活在 ui.items 里，引擎候选里没有。同一次输入的异步重排会把整页重建，英文行先原样带过
    // 重建，混输线程下一次回包仍会按最新规则替换它。只对普通拼音分支生效，Y/Emoji/日期等页面不动。
    std::vector<WordItem> preserved_english;
    std::vector<WordItem> preserved_mixed_rows;
    bool preserve_mixed_rows = false;
    std::vector<WordItem> items;
    if (g_english_input_mode)
    {
        // Do not expose transient Chinese/raw fallback candidates while the
        // dedicated English query is in flight.
    }
    else if (IsRadicalInput(current_input))
    {
        // 串里混进了 a-z 以外的字符（撇号、大写字母等；双拼的 ; 韵母除外）时查不到任何字，候选为空。
        items = g_inputSession->query_radical(current_input.substr(1), g_inputSession->current_scheme_type(),
                                              ConfiguredShuangpinProfile());
    }
    else if (IsQuickPhraseInput(current_input))
    {
        items = metasequoia::local_modes::query_quick_phrases(current_input.substr(1), 100,
                                                              ClientNegotiatedLongQuickPhrase(client_id))
                    .candidates;
    }
    else if (IsDateTimeInput(current_input))
    {
        items = OrderedDateTimeCandidates(DateTimeQueryInput(current_input));
    }
    else if (IsEmojiInput(current_input))
    {
        items = metasequoia::local_modes::query_emoji(current_input.substr(1), g_inputSession->current_scheme_type(),
                                                      10, ConfiguredShuangpinProfile())
                    .candidates;
    }
    else if (IsKaomojiInput(current_input))
    {
        items = metasequoia::local_modes::query_kaomoji(current_input.substr(1), g_inputSession->current_scheme_type(),
                                                        10, ConfiguredShuangpinProfile())
                    .candidates;
    }
    else if (IsSymbolInput(current_input))
    {
        // 一个分组可以有上百个符号（jt 箭头 148 个），整组都放进列表，靠翻页看全。
        // 双拼下分组码原样查在前，按双拼读成的全拼（小鹤 sj → san 的 三③）排在后面。
        items = metasequoia::local_modes::query_symbols(current_input.substr(1), g_inputSession->current_scheme_type(),
                                                        ConfiguredShuangpinProfile())
                    .candidates;
    }
    else if (IsJianpinInput(current_input))
    {
        const int limit = current_input.size() == 2 ? 24 : 100;
        items = metasequoia::local_modes::query_jianpin(current_input.substr(1), g_inputSession->current_scheme_type(),
                                                        limit, ConfiguredShuangpinProfile())
                    .candidates;
        const std::string typed = g_inputSession->get_pinyin_sequence();
        for (auto &item : items)
            item.pinyin = typed;
        queryMs = segment.Split();
        user_dictionary::apply_fixed_positions(user_dictionary::default_user_db_path(), CurrentRankingContextKey(),
                                               items, false);
        fixedPosMs = segment.Split();
        items = WithTraditionalVariantsFor(std::move(items), character_set);
        spelled_by_character_set = true;
    }
    else if (IsYModeInput(current_input))
    {
        // Show the typed English immediately; dictionary completions arrive asynchronously.
        items.emplace_back("", current_input.substr(1), 0, CandidateSource::Generated);
    }
    else if (!g_english_input_mode && IsVModeCompositionActive(current_input))
    {
        // V 模式：数字转中文或算式结果。候选来源是 Generated，选中时直接上屏，不进词库、不调频。
        items = metasequoia::local_modes::query_v_mode(current_input.substr(1));
    }
    else if (IsSpecialModeCompositionActive(current_input))
    {
        // A K/U/T/E/M/S/J/Y special-mode prefix that is not yet a complete input (e.g.
        // "K", "U", "U+", "Tw", "Txin", "E", "M", "S", "J", "Y"): do not translate it into
        // normal pinyin candidates. Leave items empty so only the raw typed text
        // shows as the fallback.
    }
    else
    {
        items = g_inputSession->get_candidates();
        if (!IsCandidateSubPageActive() && !GlobalIme::composition.creating_word.active)
        {
            preserved_english = PreservedMixedEnglishForInput(ui.items, EnglishInputKey());
            // 停手后的整句重查是同一输入的重建：只带英文的话，emoji、符号（du → °）等会先从屏上消失，
            // 混输线程虽会再回一次包补回来，但首屏会先缺一帧、再跳回来。
            preserved_mixed_rows = PreservedMixedRowsForInput(ui.items, current_input);
            preserve_mixed_rows = !preserved_english.empty() || !preserved_mixed_rows.empty();
        }
        queryMs = segment.Split();
        ApplyFixedPositionsToQueriedCandidates(items);
        PlaceQuickPhrases(items, current_input, client_id);
        fixedPosMs = segment.Split();
        // 异步候选还没回来，字母词和 AI 候选也要先在默认位置上；混输开关全关时这里就是它的最终位置。
        const auto original_state = CurrentOriginalInputState();
        const auto english_placement = CurrentEnglishPlacement(items);
        items = FanyImeIpc::ArrangeQueriedCandidatesForPage(
            std::move(items), g_inputSession->get_pinyin_sequence().size() == 1,
            [&](std::vector<WordItem> queried) {
                return WithTraditionalVariantsFor(std::move(queried), character_set);
            },
            english_placement, FanyImeIpc::ShouldOfferOriginalInput(current_input, original_state),
            [&](std::vector<WordItem> arranged) {
                return FanyImeIpc::WithOriginalInputCandidate(std::move(arranged), current_input, original_state);
            });
        spelled_by_character_set = true;
    }

    // R4：光标前缀为空时不造「整串假候选」——前缀为空就该没有候选（候选窗由调用方
    // 收起）。caret 未设置时 prefix_end 等于串长，此分支永不触发，现状零差异。
    if (items.empty() && !g_english_input_mode && !IsSpecialModeCompositionActive(current_input) &&
        !FanyImeIpc::IsCaretPrefixEmpty(g_inputSession->prefix_end(),
                                        g_inputSession->get_pinyin_sequence_with_cases().size()))
    {
        // A spelling carrying a literal '-', '_' or '+' cannot be split by the
        // engine, so every rebuild has to reproduce the same typed-string
        // fallback the key published; otherwise the next ShowCandidate drops the
        // only entry and Space has nothing to commit.
        const bool literal_spelling = current_input.find_first_of("-_+") != std::string::npos;
        // PinyinString is filled by the Show packet, not by the key packet, so
        // it can still hold the previous composition. Never publish an empty
        // fallback word: a commit would then answer Normal with no text.
        std::string fallback = literal_spelling ? current_input : pinyin;
        if (fallback.empty())
        {
            fallback = current_input;
        }
        if (!fallback.empty())
        {
            items.emplace_back(fallback, fallback, 1, CandidateSource::Fallback);
        }
        spelled_by_character_set = false;
    }

    // Whatever the branch above did that the two splits did not already claim.
    const double branchMs = segment.Split();
    const size_t itemCount = items.size();

    g_candidate_list_character_set = character_set;
    g_carried_highlight_spelling.reset();
    g_candidate_list_spelled_by_character_set = spelled_by_character_set;
    ui.set_items(std::move(items));
    // The identity travels with the page. Commit paths compare it with the live
    // composition so a page from an older input can never decide this key.
    ui.page_input = current_input;
    ui.page_prefix_end = g_inputSession->prefix_end();
    if (preserve_mixed_rows)
    {
        auto &rebuilt = ui.items;
        const auto take_unique = [&](std::vector<WordItem> &from, std::vector<WordItem> &to) {
            for (WordItem &item : from)
            {
                const auto same_word = [&](const WordItem &existing) { return existing.word == item.word; };
                if (std::none_of(rebuilt.begin(), rebuilt.end(), same_word) &&
                    std::none_of(to.begin(), to.end(), same_word))
                    to.push_back(std::move(item));
            }
        };
        std::vector<WordItem> english_additions;
        std::vector<WordItem> other_additions;
        take_unique(preserved_english, english_additions);
        take_unique(preserved_mixed_rows, other_additions);
        if (!english_additions.empty() || !other_additions.empty())
        {
            const size_t insert_at = (std::min)(static_cast<size_t>(1), rebuilt.size());
            rebuilt.insert(rebuilt.begin() + static_cast<std::ptrdiff_t>(insert_at),
                           std::make_move_iterator(english_additions.begin()),
                           std::make_move_iterator(english_additions.end()));
            // 其余来源的位置全由归一化按来源摆，追加的先后只决定同来源内的顺序，与原列表一致。
            rebuilt.insert(rebuilt.end(), std::make_move_iterator(other_additions.begin()),
                           std::make_move_iterator(other_additions.end()));
            FanyImeIpc::NormalizeMixedCandidateOrder(rebuilt, 1, CurrentEnglishPlacement(rebuilt));
            ui.item_total_count = static_cast<int>(rebuilt.size());
            CAND_DIAG_LOGF(L"mixed rows preserved english={} other={} input_units={}", english_additions.size(),
                           other_additions.size(), current_input.size());
        }
    }
    RefreshCandidatePageUi(false);
    PublishCandidateUiOwner(client_id, activation_epoch);
    const double uiMs = segment.Split();

    const SchemeType scheme = g_inputSession->current_scheme_type();
    g_dedicated_english_answer_pending = false;
    if (g_english_input_mode)
    {
        UpdateEnglishInput(current_input, client_id, activation_epoch, true);
        g_dedicated_english_answer_pending = !current_input.empty() && EnglishIme::IsRunning();
    }
    else if (IsYModeInput(current_input))
    {
        UpdateEnglishInput(current_input.substr(1), client_id, activation_epoch, true);
        g_dedicated_english_answer_pending = EnglishIme::IsRunning();
    }
    else
    {
        UpdateEnglishInput("");
    }
    const double englishMs = segment.Split();

    // 混输的英文、emoji、颜文字、日期时间交给同一条后台线程（MixedCandidates），查完一次合并。
    // 快捷短语不在这里：它要跟着翻页扩展重新放置，已经在上面同步混进去了。
    MixedCandidates::Request mixed;
    if (!g_english_input_mode && !IsSpecialModeCompositionActive(current_input) &&
        GetConfiguredMixedCandidatesEnabled() && (scheme == SchemeType::Quanpin || scheme == SchemeType::Shuangpin) &&
        !GlobalIme::composition.creating_word.active)
    {
        mixed.english = GetConfiguredEnglishCandidatesEnabled();
        mixed.english_min_prefix = static_cast<size_t>(GetConfiguredEnglishMixedInputMinChars());
        mixed.english_first_page_count = static_cast<size_t>(GetConfiguredEnglishMixedInputFirstPageCount());
        // emoji 和符号按整串编码精确匹配，光标前缀截断时整串不是用户要的编码。
        mixed.emoji = GetConfiguredEmojiMixedInputEnabled() && g_inputSession->prefix_end() == current_input.size();
        mixed.kaomoji = GetConfiguredKaomojiMixedInputEnabled();
        if (GetConfiguredSymbolMixedInputEnabled() && g_inputSession->prefix_end() == current_input.size())
            mixed.symbol_codes = SymbolMixedCodes(current_input, scheme);
        if (GetConfiguredDateTimeCandidatesEnabled() && g_inputSession->prefix_end() == current_input.size())
            mixed.date_time_keyword = DateTimeMixedKeyword(current_input, scheme);
        if (mixed.english || mixed.emoji || mixed.kaomoji || !mixed.symbol_codes.empty() ||
            !mixed.date_time_keyword.empty())
        {
            mixed.input = current_input;
            mixed.scheme = scheme;
        }
    }
    UpdateMixedInput(std::move(mixed), client_id, activation_epoch);
    const double mixedMs = segment.Split();

    CAND_DIAG_LOGF(L"candidate build total_ms={:.1f} query_ms={:.1f} fixed_pos_ms={:.1f} branch_ms={:.1f} "
                   L"ui_ms={:.1f} english_ms={:.1f} mixed_ms={:.1f} items={} input_units={}",
                   segment.TotalMs(), queryMs, fixedPosMs, branchMs, uiMs, englishMs, mixedMs, itemCount,
                   current_input.size());
}

// A commit or selection key may only use the page that belongs to the input it
// is committing. If the page was never built, or it was built for an older
// input, rebuild it from the engine before the caller reads page_words. The
// alternative is what produced the swallowed first character: an empty page
// turned space into OutofRange and a punctuation key into a Normal reply with
// no candidate, so TSF replaced the preedit with the punctuation alone.
bool EnsureCandidatePageForComposition(uint64_t client_id, uint64_t activation_epoch)
{
    if (!g_inputSession)
    {
        return false;
    }
    auto &ui = Global::candidate_ui;
    // Translation and date-time pages are deliberate sub-pages of the live
    // composition. Rebuilding the normal page here would silently replace the
    // page the user is selecting from.
    if (IsCandidateSubPageActive())
    {
        return !ui.page_words.empty();
    }
    const std::string raw = g_inputSession->get_pinyin_sequence_with_cases();
    FanyImeIpc::CommitPageState state;
    state.page_has_words = !ui.page_words.empty();
    state.composition_empty = raw.empty();
    state.page_matches_composition =
        state.composition_empty || (ui.page_input == raw && ui.page_prefix_end == g_inputSession->prefix_end());
    if (FanyImeIpc::CommitPageUsable(state))
    {
        return true;
    }
    if (!FanyImeIpc::ShouldRebuildCommitPage(state))
    {
        return false;
    }
    CAND_DIAG_LOGF(L"candidate-page-rebuild reason={} input_units={} page_units={} page_input_units={}",
                   state.page_has_words ? L"stale" : L"missing", raw.size(), ui.page_words.size(),
                   ui.page_input.size());
    PrepareCandidateList(client_id, activation_epoch);
    state.page_has_words = !ui.page_words.empty();
    state.page_matches_composition =
        state.composition_empty || (ui.page_input == raw && ui.page_prefix_end == g_inputSession->prefix_end());
    const bool usable = FanyImeIpc::CommitPageUsable(state);
    if (!usable)
    {
        CAND_DIAG_LOGF(L"candidate-page-rebuild-empty input_units={} page_units={}", raw.size(), ui.page_words.size());
    }
    return usable;
}

namespace
{
// 只换当前列表的写法，不重新组页：翻页扩展出的候选、已插入的云候选、混输结果按原来的先后顺序留着；AI
// 候选按归一化规则重摆。
// 写法全归列表里别的底词的候选（「余」「馀」同在列表时的「馀」）切到繁体时挂在前面的组首上（排在最前时挂在
// 归属底词的组首上），切回简体时收拢后放回组首后面，不丢。高亮落在切换前那种写法上：切到简体时带出那种写法
// （g_carried_highlight_spelling），切回繁体时找回它；组里没有它、或新列表里没有那个底词时，落在组首或第一页
// 第一项。
void RespellCandidateListKeepingHighlight(const std::string &character_set)
{
    auto &ui = Global::candidate_ui;
    const size_t highlighted_index = static_cast<size_t>(ui.current_page_start() + ui.selected_index_in_page);
    const bool selection_started = ui.selection_started;
    const auto placement = CurrentEnglishPlacement(ui.items);
    auto respelled = FanyImeIpc::RespellCandidateList(
        std::move(ui.items), highlighted_index, ui.page_size,
        [&](std::vector<WordItem> items) {
            return FanyImeIpc::ExpandedWithAiPlacement(
                std::move(items), placement, [&](std::vector<WordItem> expanded) {
                    return WithTraditionalVariantsFor(std::move(expanded), character_set);
                });
        },
        g_carried_highlight_spelling);
    g_carried_highlight_spelling = std::move(respelled.carried);
    ui.set_items(std::move(respelled.items));
    ui.page_index = respelled.highlight.page_index;
    ui.selected_index_in_page = respelled.highlight.index_in_page;
    ui.selection_started = selection_started;
}
} // namespace

bool RespellCandidatesForCharacterSetChange()
{
    if (!g_inputSession || Global::candidate_ui.items.empty() || IsCandidateSubPageActive() ||
        g_candidate_list_character_set == GetConfiguredCharacterSet())
        return false;
    if (!FanyImeIpc::CandidateListFollowsCharacterSet(g_inputSession->current_scheme_type(),
                                                      /*radical_candidate_list=*/IsRadicalCandidateListActive(),
                                                      /*english_input_mode=*/g_english_input_mode))
        return false;
    const FanyImeIpc::CandidateUiOwner owner = SnapshotCandidateUiOwner();
    if (!owner || !IsPipeActivationCurrent(owner.client_id, owner.activation_epoch))
        return false;
    const std::string character_set = GetConfiguredCharacterSet();
    g_candidate_list_character_set = character_set;
    // 没有按字形展开过写法的列表原样留着，显示时按新字形逐项转换（CandidateOutputText）。
    if (g_candidate_list_spelled_by_character_set)
        RespellCandidateListKeepingHighlight(character_set);
    RefreshCandidatePageUi(false);
    RequestShowCandidateWindow();
    PushUiLessCandidatesToOwner();
    return true;
}
} // namespace FanyNamedPipe
