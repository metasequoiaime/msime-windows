#pragma once

#include <string>
#include <string_view>
#include <optional>
#include <vector>

namespace japanese
{
struct RomajiConversion
{
    struct Segment
    {
        size_t input_end;
        size_t hiragana_end;
    };
    std::string hiragana;
    std::string pending;
    bool complete = false;
    // 保存实际按键边界，避免把 shi/si、nn/n' 等写法反向转换成另一种罗马音。
    std::vector<Segment> segments;
    std::optional<size_t> InputLengthForHiragana(size_t length) const;
};

// First user-delimited word; n' belongs to the nasal spelling.
std::string_view FirstRomajiSegment(std::string_view raw);
RomajiConversion ConvertRomaji(std::string_view input);
// Canonical romaji for querying the legacy spelling-keyed lexicon. raw must be lowercase.
std::string DictionarySpelling(std::string_view raw, const RomajiConversion &converted,
                               std::vector<size_t> *prefix_lengths = nullptr);
// Shared key for user words entered as romaji, hiragana or katakana.
std::string DictionaryReading(std::string_view input);
std::string HiraganaToKatakana(std::string_view hiragana);
std::string HiraganaToRomaji(std::string_view kana);
bool IsSingleKanaConversion(const RomajiConversion &conversion);

// F6-F9 script conversion. The key is the Windows virtual-key value (VK_F6..VK_F9),
// shared by the Server and the TSF so both convert the same reading or selected
// document text the same way.
std::wstring ScriptTextFromRomaji(std::string_view raw, unsigned key);
std::wstring ConvertScriptText(std::wstring_view text, unsigned key);

// Romaji prefixes such as "k" or "ky" map to every table kana whose spelling
// starts with that prefix. This is the Japanese counterpart of Google Pinyin's
// half spelling id (shengmu).
std::vector<std::string> KanaForRomajiPrefix(std::string_view pending);
} // namespace japanese
