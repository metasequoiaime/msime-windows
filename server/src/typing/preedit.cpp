#include "typing/preedit.h"

#include <algorithm>
#include <vector>
#include "engine/contracts/ipc_protocol_limits.h"
#include "engine/contracts/preedit_caret_map.h"
#include "utils/common_utils.h"
#include "utils/shuangpin_preedit_display.h"

namespace typing
{
namespace
{
japanese::RomajiPreedit TemporaryPinyinPreedit(const CompositionView &view, const std::string &raw,
                                               const std::wstring &selected)
{
    auto split = view.segmented_pinyin;
    if (!split.empty() && split.front() == 'R')
        split.erase(0, 1);
    while (!split.empty() && split.front() == '\'')
        split.erase(0, 1);
    japanese::RomajiPreedit result;
    result.text = L"R";
    if (!split.empty() || !selected.empty() || raw.size() > 1)
        result.text += L'\'';
    result.text += selected;
    const auto start = result.text.size();
    result.text += string_to_wstring(split);
    result.caret = {0, start};
    size_t pos = start;
    for (size_t i = 1; i < raw.size(); ++i)
    {
        // Explicit and displayed syllable separators have the same caret boundary.
        if (raw[i] != '\'')
            while (pos < result.text.size() && result.text[pos] == L'\'')
                ++pos;
        if (pos < result.text.size() && result.text[pos] == wchar_t(raw[i]))
            ++pos;
        result.caret.push_back(pos);
    }
    return result;
}

std::wstring InsertCaretBySegmentation(const CompositionView &view)
{
    const std::wstring word = string_to_wstring(view.word_prefix);
    std::wstring preedit = word + string_to_wstring(view.segmented_pinyin);
    const std::string &raw = view.raw_input_with_cases;
    const size_t caret = (std::min)(view.caret_position, raw.size());
    const size_t letters_before_caret = caret - static_cast<size_t>(std::count(raw.begin(), raw.begin() + caret, '\''));

    size_t display_pos = (std::min)(word.size(), preedit.size());
    size_t seen_letters = 0;
    while (display_pos < preedit.size() && seen_letters < letters_before_caret)
    {
        if (preedit[display_pos] != L'\'')
        {
            ++seen_letters;
        }
        ++display_pos;
    }
    if (caret > 0 && raw[caret - 1] == '\'')
    {
        while (display_pos < preedit.size() && preedit[display_pos] == L'\'')
        {
            ++display_pos;
        }
    }
    preedit.insert(display_pos, 1, L'\uE000');
    return preedit;
}
} // namespace

std::wstring FormatPreedit(const CompositionView &view, const PreeditSettings &settings,
                           japanese::PreeditRange *confirmed)
{
    if (confirmed)
        *confirmed = {};
    if (view.japanese_romaji || view.temporary_japanese)
    {
        const auto selected = string_to_wstring(view.word_prefix);
        auto formatted = view.japanese_romaji
                             ? japanese::FormatJapanesePreedit(view.raw_input_with_cases, view.temporary_japanese,
                                                               selected, settings.window_japanese_style,
                                                               view.japanese_kana, settings.japanese_edit_by_kana)
                             : TemporaryPinyinPreedit(view, view.raw_input_with_cases, selected);
        if (confirmed)
            *confirmed = formatted.confirmed;
        const auto offset = formatted.caret[(std::min)(view.caret_position, formatted.caret.size() - 1)];
        formatted.text.insert(offset, 1, L'\uE000');
        return formatted.text;
    }
    if (settings.window_shuangpin_quanpin && view.has_shuangpin_forms)
    {
        const std::string &raw = view.raw_input_with_cases;
        const ShuangpinQuanpinPreedit quanpin = BuildShuangpinQuanpinPreedit(
            raw, view.shuangpin_raw_segmentation, view.shuangpin_quanpin_segmentation, /*keep_separators=*/true);
        const std::wstring word = string_to_wstring(view.word_prefix);
        std::wstring preedit = word + string_to_wstring(quanpin.text);
        const size_t caret = (std::min)(view.caret_position, raw.size());
        preedit.insert(word.size() + quanpin.caret_map[caret], 1, L'\uE000');
        return preedit;
    }
    return InsertCaretBySegmentation(view);
}

std::wstring FormatTsfPreedit(const CompositionView &view, const PreeditSettings &settings, const std::wstring &word,
                              const std::string &raw)
{
    if (view.japanese_romaji)
    {
        const auto formatted =
            japanese::FormatJapanesePreedit(raw, view.temporary_japanese, word, settings.tsf_japanese_style,
                                            view.japanese_kana, settings.japanese_edit_by_kana);
        auto encoded = FanyImePreeditCaretMap::Encode(formatted.text, formatted.caret);
        // The Japanese TSF rebuilds the caret map locally. A long input still
        // needs a preedit reply when its decimal offsets would exceed the frame.
        if (encoded.size() > FanyImePipeLimits::CandidateTextMaxLength)
            return formatted.text;
        return encoded;
    }
    if (view.temporary_japanese && !raw.empty() && raw.front() == 'R')
    {
        const auto formatted = TemporaryPinyinPreedit(view, raw, word);
        return FanyImePreeditCaretMap::Encode(formatted.text, formatted.caret);
    }
    if (!settings.tsf_shuangpin_quanpin)
    {
        return word + string_to_wstring(view.segmented_pinyin);
    }
    if (!view.has_shuangpin_forms)
    {
        // 原始按键样式只是为了双拼才改由回包驱动，其余组合（特殊模式、英文模式等）照旧显示按键。
        return word + string_to_wstring(settings.tsf_raw_style ? raw : view.segmented_pinyin);
    }
    const ShuangpinQuanpinPreedit quanpin =
        BuildShuangpinQuanpinPreedit(raw, view.shuangpin_raw_segmentation, view.shuangpin_quanpin_segmentation,
                                     /*keep_separators=*/!settings.tsf_raw_style);
    std::vector<std::size_t> caret_map;
    caret_map.reserve(quanpin.caret_map.size());
    for (const std::size_t position : quanpin.caret_map)
    {
        caret_map.push_back(word.size() + position);
    }
    return FanyImePreeditCaretMap::Encode(word + string_to_wstring(quanpin.text), caret_map);
}

bool CarriesPreedit(std::string_view tsf_style, bool temporary_japanese_mode, bool quanpin_session)
{
    return tsf_style == "pinyin" || (tsf_style == "raw" && temporary_japanese_mode && quanpin_session);
}
} // namespace typing
