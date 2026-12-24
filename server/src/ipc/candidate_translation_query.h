#pragma once

#include "cloud/translation_gloss.h"
#include "engine/common/helpcode_utils.h"
#include "engine/core/word_item.h"
#include "english/english_ime.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
// The canonical lookup key and direction a candidate's gloss is requested and cached under, regardless of whether
// translations are switched on for that direction. Header-only so tests can pin the exact key the request path and
// the repaint check use, without linking the IPC stack.
//
// - Chinese candidates key on item.word, the simplified base word: in Traditional mode the displayed text lives in
//   item.output_text, but the dictionary only knows the simplified form.
// - english.db rows key on item.pinyin, the dictionary's own lowercase key.
// - Other ASCII words (English mixed into Chinese input) key on their lowercased text.
// - Emoji, kaomoji, symbols and date/time rows never get a gloss.
// - Zhuyin candidates come straight from the native Traditional dictionary, so item.word is already Traditional and
//   there is no simplified base word to key on. The caller passes to_simplified (OpenCC in the Server) and the key
//   becomes its simplified form; the test-only overload below leaves the text unchanged.
template <typename ToSimplified>
bool CandidateTranslationQuery(const WordItem &item, EnglishIme::TranslationQuery &query, ToSimplified &&to_simplified)
{
    const std::string &visible = item.word;
    if (visible.empty())
        return false;
    if (item.source == CandidateSource::Emoji || item.source == CandidateSource::Kaomoji ||
        item.source == CandidateSource::Symbol || item.source == CandidateSource::DateTime)
        return false;
    const bool online_allowed = item.source != CandidateSource::QuickPhrase;
    if (item.source == CandidateSource::EnglishDictionary && !item.pinyin.empty())
    {
        query = {item.pinyin, EnglishIme::TranslationDirection::EnglishToChinese, online_allowed};
        return true;
    }

    bool has_ascii_letter = false;
    bool english = true;
    std::string normalized;
    normalized.reserve(visible.size());
    for (const unsigned char ch : visible)
    {
        if (ch >= 'A' && ch <= 'Z')
        {
            normalized.push_back(static_cast<char>(ch + ('a' - 'A')));
            has_ascii_letter = true;
        }
        else if (ch >= 'a' && ch <= 'z')
        {
            normalized.push_back(static_cast<char>(ch));
            has_ascii_letter = true;
        }
        else if (ch == ' ' || ch == '-' || ch == '\'')
        {
            normalized.push_back(static_cast<char>(ch));
        }
        else
        {
            english = false;
            break;
        }
    }
    if (english && has_ascii_letter)
    {
        query = {std::move(normalized), EnglishIme::TranslationDirection::EnglishToChinese, online_allowed};
        return true;
    }
    if (HelpcodeUtils::count_han_chars(visible) > 0)
    {
        query = {item.scheme == SchemeType::Zhuyin ? std::string(to_simplified(visible)) : visible,
                 EnglishIme::TranslationDirection::ChineseToEnglish, online_allowed};
        return true;
    }
    return false;
}

inline bool CandidateTranslationQuery(const WordItem &item, EnglishIme::TranslationQuery &query)
{
    return CandidateTranslationQuery(item, query, [](const std::string &text) { return text; });
}

inline void AddPageTranslationQuery(std::vector<EnglishIme::TranslationQuery> &queries,
                                    EnglishIme::TranslationQuery query)
{
    const auto existing = std::find_if(queries.begin(), queries.end(), [&](const auto &other) {
        return other.key == query.key && other.direction == query.direction;
    });
    if (existing == queries.end())
        queries.push_back(std::move(query));
    else
        existing->online_allowed = existing->online_allowed || query.online_allowed;
}

inline void AddOnlineMiss(std::vector<EnglishIme::TranslationQuery> &misses,
                          const EnglishIme::TranslationResult &result)
{
    if (!result.online_allowed)
        return;
    const bool translatable = result.direction == EnglishIme::TranslationDirection::EnglishToChinese
                                  ? CloudTranslation::IsCloudTranslatableEnglish(result.key)
                                  : CloudTranslation::IsCloudTranslatableChinese(result.key);
    if (translatable)
        misses.push_back({result.key, result.direction, result.online_allowed});
}

inline bool MayShowGloss(const EnglishIme::TranslationQuery &query, bool from_dictionary)
{
    return query.online_allowed || from_dictionary;
}
} // namespace FanyImeIpc
