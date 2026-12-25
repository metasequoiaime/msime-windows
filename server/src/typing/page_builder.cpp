#include "typing/page_builder.h"

#include "ai/jev_candidate_policy.h"
#include "engine/core/candidate_traits.h"
#include "engine/quanpin/quanpin_query.h"
#include "engine/quanpin/quanpin_utils.h"
#include "ipc/candidate_display_text.h"
#include "ipc/candidate_translation_policy.h"
#include "ipc/candidate_translation_query.h"
#include "ipc/candidate_wubi_code_hint_policy.h"
#include "ipc/traditional_variant_expansion_policy.h"
#include "utils/common_utils.h"
#include "window/candidate_view_model.h"

#include <algorithm>
#include <utf8.h>

namespace typing
{
namespace
{
// 卷轴展开面板一次最多带出的后续候选数。滚到底部时界面会请求再展开一批，
// 已加载的候选超过这个数时只显示前面这些。
constexpr std::size_t kExpandedCandidateLimit = 300;

class PageContext
{
  public:
    PageContext(const CandidateList &list, const Annotations &annotations, const PageSettings &settings)
        : list_(list), annotations_(annotations), settings_(settings), translation_page_(list.TranslationPageActive()),
          radical_page_(settings.radical_composition && !translation_page_),
          // 副候选框里装的是译文，不是这次输入的候选：助记码、云/AI 角标和「右侧译文」都不适用，
          // 而且译义缓存里还留着原候选的译文，照常查会把译文再标注一遍。
          show_helpcodes_(!translation_page_ && settings.helpcode_hints),
          convert_(FanyImeIpc::ShouldConvertCandidateTextToTraditional(
              (list.SubPageActive() ? settings.configured_character_set : list.CharacterSet()) == "traditional",
              settings.scheme, radical_page_))
    {
        wubi_hint_.session_scheme = settings.scheme;
        wubi_hint_.mixed_pinyin = settings.wubi_mixed_pinyin;
        wubi_hint_.hint_enabled = settings.wubi_code_hint;
        wubi_hint_.ui_less_mode = settings.ui_less;
        wubi_hint_.sub_page_active = list.SubPageActive();
        wubi_hint_.radical_page = radical_page_;
        wubi_hint_.translation_page = translation_page_;
    }

    std::string OutputText(const WordItem &item) const
    {
        return FanyImeIpc::CandidateOutputTextFor(item, convert_, settings_.to_traditional);
    }

    CandidateViewItem TextView(const WordItem &item, const std::string &output_text) const
    {
        CandidateViewItem view;
        // 含换行的候选用首行加 ↵ 显示（目前只有多行快捷短语）。提交与调频读 item.word，不受影响。
        view.text = FanyImeIpc::CandidateDisplayText(output_text);
        if (settings_.show_autocorrect_marker && !item.corrected_from.empty() && !item.jianpin_expansion)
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
        return view;
    }

    void Annotate(const WordItem &item, CandidateViewItem &view) const
    {
        const bool uppercase_all_helpcodes = settings_.scheme == SchemeType::Quanpin;
        if (radical_page_)
        {
            // U 模式：候选上反显该字的读音（多音字最多两个，逗号分隔的原文由表带来）。读音随
            // 拆字表烘进来（见 engine/radical/NOTICE.md），表里查不到的极生僻字留空，属可接受降级。
            // 只有逗号的脏数据会让 ReadingAnnotation 返回空串，别再拼出一个空白注解。
            if (const std::string annotation = FanyImeIpc::ReadingAnnotation(item.reading); !annotation.empty())
            {
                view.annotation = " " + annotation;
            }
        }
        else if (item.source == CandidateSource::Generated && show_helpcodes_)
        {
            // Generated whole-sentence candidates carry the raw spelling in
            // item.pinyin.  When helpcodes are enabled, do not expose that
            // full preedit; sentence annotations must use the normal
            // first/last-character helpcode rule instead.  If the helpcode
            // cannot be computed, leave the annotation empty rather than
            // falling back to the raw preedit.
            view.annotation = settings_.helpcode_annotation(item.word, uppercase_all_helpcodes);
        }
        // 英文、日期、快捷短语这类合成候选的 word 不是词库里的词，注解与反查都先按来源排掉。
        // 辅助码提示只在拼音/双拼会话出现，与五笔码互斥，用 else if 把「一条候选只有一个注解
        // 来源」写进结构。
        if (show_helpcodes_ && !is_synthesized_source(item.source))
            view.annotation = settings_.helpcode_annotation(item.word, uppercase_all_helpcodes);
        else if (FanyImeIpc::WubiCodeHintAnnotatesRow(wubi_hint_, item.source, item.scheme))
            view.annotation = settings_.wubi_annotation(item.word);
    }

    std::string Badge(const WordItem &item) const
    {
        if (!list_.SubPageActive() && item.word == list_.AiPicked().word && Jev::IsPoolSource(item) &&
            item.fixed_position == 0)
            return " 〔Jev〕";
        if (item.source == CandidateSource::CloudSuggestion)
            return " ☁️";
        if (item.source == CandidateSource::AiSuggestion)
            return settings_.ai_badge;
        // 整句来源标签与设置页名称保持一致，方便同时比较四个来源。两家选中同一句时只剩一行，
        // 标签归先保留下来的来源；开启去重补位后，其余来源会改为显示自己的下一条不同结果。
        // Generated/Fallback 也被原样上屏、英文、日期等合成候选借用，只有引擎标了整句联想的才挂标签。
        // 设置页可整体关闭这组标签，候选本身和排序不受影响。
        if (!settings_.show_sentence_source_badge)
            return {};
        if (item.source == CandidateSource::Generated && item.sentence_association)
            return " 〔Trigram〕";
        if (item.source == CandidateSource::Fallback && item.sentence_association)
            return " 〔Unigram〕";
        if (item.source == CandidateSource::NeuralDesktop)
            return " 〔神经D〕";
        if (item.source == CandidateSource::NeuralKeyboard)
            return " 〔神经K〕";
        if (item.source == CandidateSource::Collocation)
            return settings_.collocation_badge;
        return {};
    }

    std::string Gloss(const WordItem &item, CandidateViewItem &view, std::vector<std::string> &phonetic_terms) const
    {
        std::string raw_translation;
        bool dictionary_translation = false;
        EnglishIme::TranslationQuery query;
        const bool has_query =
            !translation_page_ && FanyImeIpc::CandidateTranslationQuery(item, query, settings_.to_simplified);
        const bool english_source = has_query && query.direction == EnglishIme::TranslationDirection::EnglishToChinese;
        const GlossDisplay &display = english_source ? settings_.english_gloss : settings_.chinese_gloss;
        if (has_query && display.enabled)
        {
            const typing::Gloss *gloss = annotations_.FindGloss(TranslationIdentity(query, display.target_language));
            if (gloss != nullptr && FanyImeIpc::MayShowGloss(query, gloss->from_dictionary))
            {
                raw_translation = gloss->text;
                dictionary_translation = gloss->from_dictionary;
            }
        }
        view.translation = FanyImeIpc::FormatTranslationGlossForDisplay(
            raw_translation, display.show_pos, display.single_sense, display.single_sense && dictionary_translation);
        // 音标：英文候选标它自己（不依赖英文候选翻译开关）；中文候选只在译成英语时标英文译文的音标。
        const bool phonetics_allowed = !translation_page_ && !settings_.ui_less && !list_.SubPageActive();
        std::string term;
        if (english_source && phonetics_allowed && settings_.english_phonetics)
            term = query.key;
        else if (has_query && !english_source && phonetics_allowed && settings_.chinese_phonetics &&
                 settings_.chinese_gloss.target_language == "en" && !raw_translation.empty())
            term = FanyImeIpc::TranslationPhoneticTerm(raw_translation);
        if (!term.empty())
        {
            if (const std::string *ipa = annotations_.FindPhonetic(term))
                view.phonetic = *ipa;
            phonetic_terms.push_back(std::move(term));
        }
        return raw_translation;
    }

  private:
    const CandidateList &list_;
    const Annotations &annotations_;
    const PageSettings &settings_;
    const bool translation_page_;
    const bool radical_page_;
    const bool show_helpcodes_;
    const bool convert_;
    FanyImeIpc::WubiCodeHintContext wubi_hint_;
};
} // namespace

PageBuild BuildPage(CandidateList &list, const Annotations &annotations, const PageSettings &settings)
{
    Global::CandidateUiState &ui = list.ui;
    ui.clear_page();
    const PageContext context(list, annotations, settings);
    const int start = ui.current_page_start();
    const int count = ui.current_page_count();

    PageBuild build;
    build.snapshot = std::make_shared<Global::CandidatePageSnapshot>();
    Global::CandidatePageSnapshot &page = *build.snapshot;

    std::vector<std::string> output_texts;
    output_texts.reserve(count);
    page.page_views.reserve(count);
    for (int i = 0; i < count; ++i)
    {
        const WordItem &item = ui.items[start + i];
        output_texts.push_back(context.OutputText(item));
        page.page_views.push_back(context.TextView(item, output_texts.back()));
    }
    ApplyFuzzyPinyinHintsToPage(ui.items.begin() + start, ui.items.begin() + start + count, page.page_views,
                                settings.scheme, settings.typed_pinyin, quanpin::split_segments,
                                quanpin::canonical_umlaut_spelling, settings.show_fuzzy_pinyin_hint);

    std::string candidate_string;
    int longest = 0;
    for (int i = 0; i < count; ++i)
    {
        const WordItem &item = ui.items[start + i];
        CandidateViewItem &view = page.page_views[i];
        context.Annotate(item, view);
        view.badge = context.Badge(item);
        view.fixed_position = item.fixed_position > 0;
        const std::string raw_translation = context.Gloss(item, view, build.phonetic_terms);
        const std::string visible = view.text + view.annotation + view.badge;
        longest = (std::max)(longest, static_cast<int>(utf8::distance(visible.begin(), visible.end())));
        if (i != 0)
            candidate_string += ",";
        candidate_string += CandidateViewHtml(view);
        // Ctrl+Enter consumes the original senses, independently of display preferences.
        page.page_glosses.push_back(string_to_wstring(raw_translation));
        page.page_words.push_back(string_to_wstring(output_texts[i]));
    }
    build.max_word_length = (std::max)(longest, 2);

    page.candidate_string = string_to_wstring(candidate_string);
    page.page_index = ui.page_index;
    page.page_start = start;
    page.selected_index_in_page =
        count > 0 ? std::clamp(ui.selected_index_in_page, 0, count - 1) : ui.selected_index_in_page;
    // 字母选词只在 V 组合且列表真是候选时成立：只剩兜底原样串时按字母选中的是同一套键，但列表不是候选。
    page.letter_labels =
        settings.v_mode_composition && !ui.items.empty() && ui.items.front().source == CandidateSource::Generated;
    page.page_count = count;
    page.page_item_count = count;
    page.has_previous_page = ui.has_prev_page();
    page.has_next_page = ui.has_next_page() || (ui.is_current_page_full() && settings.can_expand_candidates());
    if (settings.expand_panel_open && !settings.ui_less)
    {
        // 展开面板只显示文字，徽标、辅助码与译文仍只在首行（当前页）上。
        const std::size_t first = static_cast<std::size_t>(start + count);
        const std::size_t end = (std::min)(ui.items.size(), first + kExpandedCandidateLimit);
        page.expanded_start = static_cast<int>(first);
        for (std::size_t i = first; i < end; ++i)
            page.expanded_words.push_back(
                string_to_wstring(FanyImeIpc::CandidateDisplayText(context.OutputText(ui.items[i]))));
    }
    if (count > 0)
    {
        const int highlighted = start + page.selected_index_in_page;
        if (highlighted >= 0 && static_cast<std::size_t>(highlighted) < ui.items.size())
            page.dr_dict_dock_word =
                string_to_wstring(settings.dock_word(ui.items[static_cast<std::size_t>(highlighted)]));
    }
    ui.page_views = page.page_views;
    ui.page_words = page.page_words;
    ui.page_glosses = page.page_glosses;
    ui.cur_page_max_word_len = build.max_word_length;
    ui.cur_page_item_cnt = page.page_item_count;
    if (!ui.page_words.empty())
    {
        ui.selected_index_in_page = page.selected_index_in_page;
        ui.selected_text = ui.page_words[ui.selected_index_in_page];
    }
    return build;
}
} // namespace typing
