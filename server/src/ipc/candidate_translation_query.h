#pragma once

#include "engine/common/helpcode_utils.h"
#include "engine/contracts/quick_phrase_text.h"
#include "engine/core/word_item.h"
#include "english/english_ime.h"

#include <string>
#include <utility>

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
// - Emoji, kaomoji, symbols, date/time rows and long quick phrases never get a gloss.
inline bool CandidateTranslationQuery(const WordItem &item, EnglishIme::TranslationQuery &query)
{
    const std::string &visible = item.word;
    if (visible.empty() || (item.source == CandidateSource::QuickPhrase && QuickPhraseText::NeedsLongCommit(visible)))
        return false;
    if (item.source == CandidateSource::Emoji || item.source == CandidateSource::Kaomoji ||
        item.source == CandidateSource::Symbol || item.source == CandidateSource::DateTime)
        return false;
    if (item.source == CandidateSource::EnglishDictionary && !item.pinyin.empty())
    {
        query = {item.pinyin, EnglishIme::TranslationDirection::EnglishToChinese};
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
        query = {std::move(normalized), EnglishIme::TranslationDirection::EnglishToChinese};
        return true;
    }
    if (HelpcodeUtils::count_han_chars(visible) > 0)
    {
        query = {visible, EnglishIme::TranslationDirection::ChineseToEnglish};
        return true;
    }
    return false;
}
} // namespace FanyImeIpc
