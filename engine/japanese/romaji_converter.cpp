#include "romaji_converter.h"
#include "../contracts/romaji_preedit.h"
#include "../contracts/jis_kana.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>
#include <utf8/cpp17.h>
#include <vector>

namespace
{
std::unordered_map<std::string, std::string> BaseRomajiTable()
{
    return {
        {"a", "あ"},     {"i", "い"},     {"u", "う"},     {"e", "え"},     {"o", "お"},     {"ka", "か"},
        {"ki", "き"},    {"ku", "く"},    {"ke", "け"},    {"ko", "こ"},    {"ga", "が"},    {"gi", "ぎ"},
        {"gu", "ぐ"},    {"ge", "げ"},    {"go", "ご"},    {"sa", "さ"},    {"shi", "し"},   {"si", "し"},
        {"su", "す"},    {"se", "せ"},    {"so", "そ"},    {"za", "ざ"},    {"ji", "じ"},    {"zi", "じ"},
        {"zu", "ず"},    {"ze", "ぜ"},    {"zo", "ぞ"},    {"ta", "た"},    {"chi", "ち"},   {"ti", "ち"},
        {"tsu", "つ"},   {"tu", "つ"},    {"te", "て"},    {"to", "と"},    {"da", "だ"},    {"di", "ぢ"},
        {"du", "づ"},    {"de", "で"},    {"do", "ど"},    {"na", "な"},    {"ni", "に"},    {"nu", "ぬ"},
        {"ne", "ね"},    {"no", "の"},    {"ha", "は"},    {"hi", "ひ"},    {"fu", "ふ"},    {"hu", "ふ"},
        {"he", "へ"},    {"ho", "ほ"},    {"ba", "ば"},    {"bi", "び"},    {"bu", "ぶ"},    {"be", "べ"},
        {"bo", "ぼ"},    {"pa", "ぱ"},    {"pi", "ぴ"},    {"pu", "ぷ"},    {"pe", "ぺ"},    {"po", "ぽ"},
        {"ma", "ま"},    {"mi", "み"},    {"mu", "む"},    {"me", "め"},    {"mo", "も"},    {"ya", "や"},
        {"yu", "ゆ"},    {"yo", "よ"},    {"ra", "ら"},    {"ri", "り"},    {"ru", "る"},    {"re", "れ"},
        {"ro", "ろ"},    {"wa", "わ"},    {"wo", "を"},    {"nn", "ん"},    {"kya", "きゃ"}, {"kyu", "きゅ"},
        {"kyo", "きょ"}, {"gya", "ぎゃ"}, {"gyu", "ぎゅ"}, {"gyo", "ぎょ"}, {"sha", "しゃ"}, {"shu", "しゅ"},
        {"sho", "しょ"}, {"sya", "しゃ"}, {"syu", "しゅ"}, {"syo", "しょ"}, {"ja", "じゃ"},  {"ju", "じゅ"},
        {"jo", "じょ"},  {"jya", "じゃ"}, {"jyu", "じゅ"}, {"jyo", "じょ"}, {"cha", "ちゃ"}, {"chu", "ちゅ"},
        {"cho", "ちょ"}, {"cya", "ちゃ"}, {"cyu", "ちゅ"}, {"cyo", "ちょ"}, {"tya", "ちゃ"}, {"tyu", "ちゅ"},
        {"tyo", "ちょ"}, {"nya", "にゃ"}, {"nyu", "にゅ"}, {"nyo", "にょ"}, {"hya", "ひゃ"}, {"hyu", "ひゅ"},
        {"hyo", "ひょ"}, {"bya", "びゃ"}, {"byu", "びゅ"}, {"byo", "びょ"}, {"pya", "ぴゃ"}, {"pyu", "ぴゅ"},
        {"pyo", "ぴょ"}, {"mya", "みゃ"}, {"myu", "みゅ"}, {"myo", "みょ"}, {"rya", "りゃ"}, {"ryu", "りゅ"},
        {"ryo", "りょ"}, {"fa", "ふぁ"},  {"fi", "ふぃ"},  {"fe", "ふぇ"},  {"fo", "ふぉ"},  {"va", "ゔぁ"},
        {"vi", "ゔぃ"},  {"vu", "ゔ"},    {"ve", "ゔぇ"},  {"vo", "ゔぉ"},  {"wi", "うぃ"},  {"we", "うぇ"},
        {"she", "しぇ"}, {"je", "じぇ"},  {"che", "ちぇ"}, {"tsa", "つぁ"}, {"tsi", "つぃ"}, {"tse", "つぇ"},
        {"tso", "つぉ"}, {"thi", "てぃ"}, {"dhi", "でぃ"}, {"twu", "とぅ"}, {"dwu", "どぅ"}, {"kwa", "くぁ"},
        {"gwa", "ぐぁ"}, {"xa", "ぁ"},    {"xi", "ぃ"},    {"xu", "ぅ"},    {"xe", "ぇ"},    {"xo", "ぉ"},
        {"la", "ぁ"},    {"li", "ぃ"},    {"lu", "ぅ"},    {"le", "ぇ"},    {"lo", "ぉ"},    {"xya", "ゃ"},
        {"xyu", "ゅ"},   {"xyo", "ょ"},   {"lya", "ゃ"},   {"lyu", "ゅ"},   {"lyo", "ょ"},   {"xtsu", "っ"},
        {"ltsu", "っ"},  {"xwa", "ゎ"},   {"lwa", "ゎ"},   {"xtu", "っ"},   {"ltu", "っ"},   {"fyu", "ふゅ"},
        {"tye", "ちぇ"}, {"sye", "しぇ"}, {"jye", "じぇ"}, {"vya", "ゔゃ"}, {"vyu", "ゔゅ"}, {"vyo", "ゔょ"},
        {"xn", "ん"},    {"ye", "いぇ"},  {"xka", "ゕ"},   {"xke", "ゖ"},   {"wyi", "ゐ"},   {"wye", "ゑ"},
        {"wha", "うぁ"}, {"who", "うぉ"}, {"-", "ー"},
    };
}

// Preferred spellings are used only for legacy dictionaries keyed by romaji.
// The preedit and each candidate's consumed length always use the original keys.
const std::unordered_map<std::string, std::string> &SpellingAliases()
{
    static const auto aliases = [] {
        std::unordered_map<std::string, std::string> out = {
            {"si", "shi"},   {"zi", "ji"},     {"ti", "chi"},   {"tu", "tsu"},  {"hu", "fu"},    {"xtu", "xtsu"},
            {"ltu", "xtsu"}, {"ltsu", "xtsu"}, {"hwyu", "fyu"}, {"cye", "che"}, {"cyi", "tyi"},  {"zyi", "jyi"},
            {"wu", "u"},     {"hwi", "fi"},    {"whi", "wi"},   {"whe", "we"},  {"whu", "u"},    {"ca", "ka"},
            {"ci", "shi"},   {"cu", "ku"},     {"ce", "se"},    {"co", "ko"},   {"qa", "kwa"},   {"qi", "kwi"},
            {"qu", "ku"},    {"qe", "kwe"},    {"qo", "kwo"},   {"t'i", "thi"}, {"t'yu", "thu"}, {"d'i", "dhi"},
            {"d'yu", "dhu"}, {"t'u", "twu"},   {"d'u", "dwu"},
        };
        for (const char vowel : std::string_view("aueo"))
        {
            const auto add = [&](const char *from, const char *to) {
                out.emplace(std::string(from) + vowel, std::string(to) + vowel);
            };
            add("zy", "j");
            add("jy", "j");
            add("sy", "sh");
            add("ty", "ch");
            add("cy", "ch");
            if (vowel != 'u')
                add("hw", "f");
        }
        for (const auto suffix : {"a", "i", "u", "e", "o", "ya", "yi", "yu", "ye", "yo", "wa", "ka", "ke"})
            out.emplace(std::string("l") + suffix, std::string("x") + suffix);
        return out;
    }();
    return aliases;
}

const std::unordered_map<std::string, std::string> &RomajiTable()
{
    static const auto table = [] {
        auto entries = BaseRomajiTable();
        // One mora per spelling, including the small-i and small-e extensions.
        constexpr const char *small_y[] = {"ゃ", "ぃ", "ゅ", "ぇ", "ょ"};
        constexpr const char *small_vowels[] = {"ぁ", "ぃ", "ぅ", "ぇ", "ぉ"};
        constexpr std::string_view vowels = "aiueo";
        const auto row = [&](std::string prefix, std::string kana, const char *const *suffix) {
            for (size_t i = 0; i < vowels.size(); ++i)
                entries.emplace(prefix + vowels[i], kana + suffix[i]);
        };
        constexpr std::pair<const char *, const char *> palatal[] = {
            {"ky", "き"}, {"gy", "ぎ"}, {"sy", "し"}, {"jy", "じ"}, {"ty", "ち"}, {"dy", "ぢ"},
            {"ny", "に"}, {"hy", "ひ"}, {"by", "び"}, {"py", "ぴ"}, {"my", "み"}, {"ry", "り"},
            {"vy", "ゔ"}, {"fy", "ふ"}, {"th", "て"}, {"dh", "で"}, {"xy", ""}};
        for (const auto &[prefix, kana] : palatal)
            row(prefix, kana, small_y);
        constexpr std::pair<const char *, const char *> labial[] = {{"kw", "く"}, {"gw", "ぐ"}, {"sw", "す"},
                                                                    {"zw", "ず"}, {"tw", "と"}, {"dw", "ど"}};
        for (const auto &[prefix, kana] : labial)
            row(prefix, kana, small_vowels);
        for (const auto &[alias, preferred] : SpellingAliases())
            entries.emplace(alias, entries.at(preferred));
        return entries;
    }();
    return table;
}

// Distinguish a quote belonging to an accepted (possibly unfinished) mora
// from a boundary the user explicitly typed between words.
bool IsSpellingApostrophe(std::string_view raw, size_t quote)
{
    if (!quote)
        return false;
    static const auto spellings = [] {
        std::vector<std::string> keys;
        for (const auto &[key, kana] : RomajiTable())
            if (key.find('\'') == 1)
                keys.push_back(key);
        return keys;
    }();
    const auto tail = raw.substr(quote - 1);
    for (const auto &key : spellings)
    {
        const auto length = (std::min)(tail.size(), key.size());
        if (std::equal(key.begin(), key.begin() + length, tail.begin(),
                       [](char a, unsigned char b) { return a == std::tolower(b); }))
            return true;
    }
    return false;
}

bool IsConsonant(char ch)
{
    return ch >= 'a' && ch <= 'z' && ch != 'a' && ch != 'i' && ch != 'u' && ch != 'e' && ch != 'o';
}
} // namespace

namespace japanese
{
std::string_view FirstRomajiSegment(std::string_view raw)
{
    const auto first = raw.find_first_not_of('\'');
    if (first == raw.npos)
        return raw.substr(raw.size());
    size_t nasals = 0;
    for (size_t i = first; i < raw.size(); ++i)
    {
        if (raw[i] == '\'' && nasals % 2 == 0 && !IsSpellingApostrophe(raw, i))
            return raw.substr(first, i - first);
        const bool nasal = raw[i] == 'n' || raw[i] == 'N';
        const bool explicit_nasal = i > first && (raw[i - 1] == 'x' || raw[i - 1] == 'X');
        nasals = nasal && !explicit_nasal ? nasals + 1 : 0;
    }
    return raw.substr(first);
}

namespace
{
// A live spelling may still accept more keys. Committing or looking up a complete
// reading also allows the input boundary itself to resolve a final syllabic n.
enum class InputBoundary
{
    Open,
    Closed
};

RomajiConversion ParseRomaji(std::string_view input, InputBoundary boundary)
{
    std::string normalized(input);
    std::transform(normalized.begin(), normalized.end(), normalized.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

    RomajiConversion result;
    const auto &table = RomajiTable();
    size_t index = 0;
    const auto append = [&](const std::string &kana, size_t input_length) {
        result.hiragana += kana;
        index += input_length;
        result.segments.push_back({index, result.hiragana.size()});
    };
    while (index < normalized.size())
    {
        if (normalized[index] == 'n')
        {
            if (index + 1 == normalized.size())
            {
                if (boundary == InputBoundary::Open)
                {
                    result.pending = normalized.substr(index);
                    break;
                }
                append("ん", 1);
                continue;
            }
            const char next = normalized[index + 1];
            // Both spellings complete one nasal; the next key starts a new syllable.
            if (next == '\'' || next == 'n')
            {
                append("ん", 2);
                continue;
            }
            // 长音符 '-' 不是元音，和辅音一样让前面的 n 收成 ん。
            if (next == '-' || (IsConsonant(next) && next != 'y'))
            {
                append("ん", 1);
                continue;
            }
        }

        // Hepburn gemination before chi/cha (matcha, kitchin).
        if (normalized.compare(index, 3, "tch") == 0)
        {
            append("っ", 1);
            continue;
        }

        if (index + 1 < normalized.size() && normalized[index] == normalized[index + 1] &&
            IsConsonant(normalized[index]) && normalized[index] != 'n')
        {
            append("っ", 1);
            continue;
        }

        bool matched = false;
        const size_t remaining = normalized.size() - index;
        for (size_t length = (std::min)(size_t{4}, remaining); length > 0; --length)
        {
            const auto found = table.find(normalized.substr(index, length));
            if (found == table.end())
            {
                continue;
            }
            append(found->second, length);
            matched = true;
            break;
        }
        if (!matched)
        {
            result.pending = normalized.substr(index);
            break;
        }
    }
    result.complete = !result.hiragana.empty() && result.pending.empty();
    return result;
}
} // namespace

RomajiConversion ConvertRomaji(std::string_view input)
{
    return ParseRomaji(input, InputBoundary::Closed);
}

std::string DictionarySpelling(std::string_view raw, const RomajiConversion &converted,
                               std::vector<size_t> *prefix_lengths)
{
    if (prefix_lengths)
        prefix_lengths->assign(raw.size() + 1, 0);
    std::string spelling;
    size_t start = 0;
    for (const auto &segment : converted.segments)
    {
        std::string typed(raw.substr(start, segment.input_end - start));
        const auto alias = SpellingAliases().find(typed);
        spelling += alias == SpellingAliases().end() ? typed : alias->second;
        start = segment.input_end;
        if (prefix_lengths)
            (*prefix_lengths)[start] = spelling.size();
    }
    spelling += raw.substr(start);
    return spelling;
}

namespace
{
std::string StandaloneSpelling(wchar_t kana)
{
    if (kana < 128)
        return std::string(1, static_cast<char>(kana));
    if (kana == L'ん')
        return "nn";
    auto spelling = HiraganaToRomaji(utf8::utf32to8(std::u32string(1, kana)));
    if (!spelling.empty() && spelling.front() == 'x')
        spelling.front() = 'l';
    return spelling;
}
} // namespace

RomajiPreedit FormatKanaPreedit(std::string_view raw, bool temporary, std::wstring_view selected, bool edit_by_kana)
{
    RomajiPreedit out;
    const bool marker = temporary && !raw.empty() && raw.front() == 'R';
    if (marker)
        out.text += L'R';
    out.text += selected;
    out.caret.assign(raw.size() + 1, out.text.size());
    if (marker)
    {
        out.caret.front() = 0;
        raw.remove_prefix(1);
    }
    size_t offset = 0;
    while (offset < raw.size())
    {
        if (raw[offset] == '\'')
        {
            out.caret[marker + ++offset] = out.text.size();
            continue;
        }
        const auto chunk = FirstRomajiSegment(raw.substr(offset));
        const auto boundary = offset + chunk.size() == raw.size() ? InputBoundary::Open : InputBoundary::Closed;
        const auto converted = ParseRomaji(chunk, boundary);
        size_t from = 0, bytes = 0;
        for (const auto &segment : converted.segments)
        {
            for (size_t i = from; i < segment.input_end; ++i)
                out.caret[marker + offset + i] = out.text.size();
            const size_t firstCell = out.text.size();
            auto kana = converted.hiragana.cbegin() + bytes;
            const auto end = converted.hiragana.cbegin() + segment.hiragana_end;
            while (kana != end)
                out.text += static_cast<wchar_t>(utf8::next(kana, end)); // The mora table contains only BMP kana.
            // Allocate the spelling of a trailing small kana from the right.
            // For contracted spellings use the longest matching tail, leaving
            // at least one original key for each preceding visible character.
            if (edit_by_kana)
            {
                size_t split = segment.input_end;
                for (size_t cell = out.text.size(); cell > firstCell + 1; --cell)
                {
                    const auto spelling = StandaloneSpelling(out.text[cell - 1]);
                    const size_t previousCells = cell - 1 - firstCell;
                    size_t n = 0;
                    while (n < spelling.size() && split - n > from + previousCells &&
                           std::tolower(static_cast<unsigned char>(chunk[split - n - 1])) ==
                               spelling[spelling.size() - n - 1])
                        ++n;
                    const size_t count = (std::max)(size_t{1}, n);
                    std::fill_n(out.caret.begin() + marker + offset + split - count, count, cell - 1);
                    split -= count;
                }
            }
            out.caret[marker + offset + segment.input_end] = out.text.size();
            from = segment.input_end;
            bytes = segment.hiragana_end;
        }
        for (size_t i = from; i < chunk.size(); ++i)
        {
            out.text += static_cast<unsigned char>(chunk[i]);
            out.caret[marker + offset + i + 1] = out.text.size();
        }
        offset += chunk.size();
    }
    return out;
}

std::wstring FormatKanaCommit(std::string_view raw, bool temporary, std::wstring_view selected)
{
    const size_t marker = temporary && !raw.empty() && raw.front() == 'R' ? 1 : 0;
    return FormatKanaPreedit(raw.substr(marker), false, selected).text;
}

void EditRomajiUnits(std::string &raw, size_t &caret, unsigned key, wchar_t ch, size_t capacity)
{
    const auto display = FormatKanaPreedit(raw, false, {}, true);
    caret = (std::min)(caret, raw.size());
    if (display.text.empty())
    {
        // A manually typed separator can be the entire remaining buffer.
        if (key == 0x25)
            caret = 0;
        else if (key == 0x27)
            caret = raw.size();
        else if (key == 0x08 && caret)
            raw.erase(--caret, 1);
        else if (key == 0x2e && caret < raw.size())
            raw.erase(caret, 1);
        else if (ch && !JisEditKey(key) && raw.size() < capacity)
            raw.insert(caret++, 1, static_cast<char>(ch));
        return;
    }
    const size_t cell = display.caret[caret];
    const auto boundary = [&](size_t pos) -> size_t {
        if (pos == display.text.size())
            return raw.size();
        return std::lower_bound(display.caret.begin(), display.caret.end(), pos) - display.caret.begin();
    };
    const bool backward = key == 0x08 || key == 0x25;
    const size_t next = backward ? (cell ? cell - 1 : 0) : (std::min)(cell + 1, display.text.size());
    if (key == 0x25 || key == 0x27)
    {
        caret = boundary(next);
        return;
    }
    const bool deleting = key == 0x08 || key == 0x2e;
    if (deleting && cell == next)
        return;
    const size_t left = deleting ? (std::min)(cell, next) : cell;
    const size_t right = deleting ? (std::max)(cell, next) : cell;
    const size_t from = boundary(left), to = boundary(right);
    std::string before = raw.substr(0, from);
    std::string after = raw.substr(to);
    const auto rendered = [](const std::string &keys) { return FormatKanaPreedit(keys, false).text; };
    const auto wantLeft = display.text.substr(0, left);
    const auto wantRight = display.text.substr(right);
    if (deleting && rendered(before + after) == wantLeft + wantRight &&
        FormatKanaPreedit(before + after, false, {}, true).caret[before.size()] == left)
    {
        caret = before.size();
        raw = before + after;
        return;
    }

    // Retain the user's spelling wherever it still reads the same in isolation.
    // A contextual nasal, a doubled consonant or a fragment of a contraction
    // can lose its reading at the cut. Repair outwards only as far as necessary.
    std::string replacement;
    for (size_t i = left; i && rendered(before) != wantLeft; --i)
    {
        replacement = StandaloneSpelling(display.text[i - 1]) + replacement;
        before = raw.substr(0, boundary(i - 1)) + replacement;
    }
    replacement.clear();
    for (size_t i = right; i < display.text.size() && rendered(after) != wantRight; ++i)
    {
        replacement += StandaloneSpelling(display.text[i]);
        after = replacement + raw.substr(boundary(i + 1));
    }
    if (!deleting)
        before += static_cast<char>(ch);
    else if (!before.empty() && !after.empty() && rendered(before + after) != wantLeft + wantRight &&
             rendered(before + "'" + after) == wantLeft + wantRight)
        before += '\'';
    // A physical deletion always fits. If respelling its neighbours would
    // exceed the buffer, apply only the requested edit to the original keys.
    if (before.size() + after.size() > capacity)
    {
        if (deleting)
        {
            raw.erase(from, to - from);
            caret = from;
        }
        else if (raw.size() < capacity)
        {
            raw.insert(from, 1, static_cast<char>(ch));
            caret = from + 1;
        }
        return;
    }
    caret = before.size();
    raw = before + after;
}

wchar_t EditJisKana(std::string &raw, size_t &caret, unsigned key, wchar_t kana)
{
    caret = (std::min)(caret, raw.size());
    const auto rendered = FormatKanaPreedit(raw, false);
    // Each JIS stroke inserts one complete kana. Interior roman letters all map
    // to its left edge, so edits and cursor movement use visible kana boundaries.
    const auto cell = rendered.caret[caret];
    const auto startAt = [&](size_t pos) {
        return size_t(std::lower_bound(rendered.caret.begin(), rendered.caret.end(), pos) - rendered.caret.begin());
    };
    const auto start = startAt(cell);
    const auto left = cell ? startAt(cell - 1) : start;
    const auto right = cell < rendered.text.size() ? startAt(cell + 1) : start;
    if (key == 0x25 || key == 0x27)
    {
        caret = key == 0x25 ? left : right;
        return 0;
    }
    if (key == 0x08 || key == 0x2e)
    {
        const auto from = key == 0x08 ? left : start;
        raw.erase(from, (key == 0x08 ? start : right) - from);
        caret = from;
        return 0;
    }
    auto from = start;
    if (kana == L'゛' || kana == L'゜')
    {
        if (!cell)
            return kana;
        constexpr std::wstring_view plain = L"うかきくけこさしすせそたちつてとはひふへほ";
        constexpr std::wstring_view voiced = L"ゔがぎぐげござじずぜぞだぢづでどばびぶべぼ";
        constexpr std::wstring_view semi = L"ぱぴぷぺぽ";
        wchar_t prev = rendered.text[cell - 1];
        auto i = plain.find(prev);
        if (i == plain.npos)
            i = voiced.find(prev);
        if (i == plain.npos && semi.find(prev) != semi.npos)
            i = plain.size() - semi.size() + semi.find(prev);
        if (i == plain.npos || (kana == L'゜' && i < plain.size() - semi.size()))
            return kana;
        kana = kana == L'゛' ? voiced[i] : semi[i - (plain.size() - semi.size())];
        from = left;
    }
    const auto spelling = kana == L'ん' ? std::string("nn") : HiraganaToRomaji(utf8::utf32to8(std::u32string(1, kana)));
    if (!spelling.empty())
    {
        raw.replace(from, start - from, spelling);
        caret = from + spelling.size();
    }
    return 0;
}

std::string DictionaryReading(std::string_view input)
{
    if (!utf8::is_valid(input.begin(), input.end()))
        return {};
    std::string result;
    while (!input.empty())
    {
        if (static_cast<unsigned char>(input.front()) >= 128)
        {
            auto it = input.begin();
            auto cp = utf8::next(it, input.end());
            if (cp >= U'ァ' && cp <= U'ヶ')
                cp -= 0x60;
            if (cp != U'ー' && (cp < U'ぁ' || cp > U'ゖ'))
                return {};
            utf8::append(cp, std::back_inserter(result));
            input.remove_prefix(it - input.begin());
            continue;
        }
        const auto count = input.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ'-");
        if (count == 0)
            return {};
        auto part = input.substr(0, count);
        input.remove_prefix(part.size());
        while (!part.empty())
        {
            auto segment = FirstRomajiSegment(part);
            if (segment.empty())
                break;
            const auto conversion = ConvertRomaji(segment);
            part.remove_prefix(segment.data() - part.data() + segment.size());
            if (!conversion.pending.empty() &&
                (!part.empty() || !input.empty() || KanaForRomajiPrefix(conversion.pending).empty()))
                return {};
            result += conversion.hiragana + conversion.pending;
        }
    }
    return result;
}

RomajiPreedit FormatRomajiPreedit(std::string_view raw, bool temporary, std::wstring_view selected)
{
    RomajiPreedit out;
    out.caret.reserve(raw.size() + 1);
    out.caret.push_back(0);
    size_t offset = 0;
    const auto copy = [&](size_t count) {
        while (count--)
        {
            out.text += raw[offset++];
            out.caret.push_back(out.text.size());
        }
    };
    const bool has_marker = temporary && !raw.empty() && raw.front() == 'R';
    if (has_marker)
        copy(1);
    while (offset < raw.size())
    {
        if (raw[offset] == '\'')
        {
            copy(1);
            continue;
        }
        auto end = raw.find('\'', offset);
        while (end != raw.npos && IsSpellingApostrophe(raw, end))
            end = raw.find('\'', end + 1);
        const auto chunk = raw.substr(offset, end == raw.npos ? raw.npos : end - offset);
        const auto converted = ConvertRomaji(chunk);
        const auto syllable = [&](size_t size) {
            if (!out.text.empty() && out.text.back() != '\'' && out.text.back() != '-')
                out.text += '\'';
            copy(size);
        };
        size_t printed = 0;
        size_t kana_start = 0;
        size_t key_start = 0;
        for (const auto &segment : converted.segments)
        {
            // A one-key っ is the onset of the following syllable: ki'tt -> ki'tte.
            const bool onset = segment.input_end == key_start + 1 &&
                               converted.hiragana.compare(kana_start, segment.hiragana_end - kana_start, "っ") == 0;
            if (!onset)
            {
                if (printed > 0 && chunk[printed] == '-')
                    copy(segment.input_end - printed);
                else
                    syllable(segment.input_end - printed);
                printed = segment.input_end;
            }
            key_start = segment.input_end;
            kana_start = segment.hiragana_end;
        }
        if (printed < chunk.size())
            syllable(chunk.size() - printed);
    }
    if (!selected.empty())
    {
        // R is the mode marker for the whole composition. Its following separator
        // precedes the selected text; the existing syllable separator stays with the suffix.
        const size_t insertion = has_marker ? 1 : 0;
        out.text.insert(insertion, selected);
        if (has_marker)
            out.text.insert(insertion, 1, L'\'');
        for (size_t i = insertion; i < out.caret.size(); ++i)
            out.caret[i] += selected.size() + insertion;
    }
    return out;
}

RomajiPreedit FormatJapanesePreedit(std::string_view raw, bool temporary, std::wstring_view selected,
                                    PreeditStyle style, bool jis, bool edit_by_kana)
{
    const size_t marker = temporary && !raw.empty() && raw.front() == 'R' ? 1 : 0;
    RomajiPreedit out;
    if (jis || style == PreeditStyle::Kana)
    {
        out = FormatKanaPreedit(raw, temporary, selected, edit_by_kana && !jis);
        if (!jis && marker && (raw.size() > marker || !selected.empty()))
        {
            out.text.insert(1, 1, L'\'');
            for (size_t i = marker; i < out.caret.size(); ++i)
                ++out.caret[i];
        }
    }
    else if (style == PreeditStyle::Segmented)
    {
        out = FormatRomajiPreedit(raw, temporary, selected);
    }
    else
    {
        out.text.assign(raw.begin(), raw.begin() + marker);
        out.text += selected;
        out.caret.assign(raw.size() + 1, out.text.size());
        if (marker)
            out.caret.front() = 0;
        for (size_t i = marker; i < raw.size(); ++i)
        {
            if (raw[i] != '\'' || IsSpellingApostrophe(raw, i))
                out.text += static_cast<unsigned char>(raw[i]);
            out.caret[i + 1] = out.text.size();
        }
    }
    if (!selected.empty())
        out.confirmed = {out.caret[marker] - selected.size(), selected.size()};
    return out;
}

std::optional<size_t> RomajiConversion::InputLengthForHiragana(size_t length) const
{
    for (const auto &segment : segments)
        if (segment.hiragana_end == length)
            return segment.input_end;
    return std::nullopt;
}

std::string HiraganaToKatakana(std::string_view hiragana)
{
    std::u32string codepoints = utf8::utf8to32(hiragana);
    for (char32_t &codepoint : codepoints)
    {
        if (codepoint >= U'ぁ' && codepoint <= U'ゖ')
        {
            codepoint += 0x60;
        }
    }
    return utf8::utf32to8(codepoints);
}

bool IsSingleKanaConversion(const RomajiConversion &conversion)
{
    if (!conversion.complete || conversion.hiragana.empty())
        return false;
    const auto codepoints = utf8::utf8to32(conversion.hiragana);
    return codepoints.size() == 1 && codepoints.front() >= U'ぁ' && codepoints.front() <= U'ゖ';
}

const std::vector<std::pair<std::string, std::string>> &KanaToRomajiTable()
{
    static const std::vector<std::pair<std::string, std::string>> table = [] {
        std::vector<std::pair<std::string, std::string>> entries;
        entries.reserve(RomajiTable().size());
        for (const auto &entry : RomajiTable())
            entries.emplace_back(entry.second, entry.first);
        std::sort(entries.begin(), entries.end(), [](const auto &a, const auto &b) {
            if (a.first.size() != b.first.size())
                return a.first.size() > b.first.size();
            const bool a_alias = SpellingAliases().count(a.second) != 0;
            const bool b_alias = SpellingAliases().count(b.second) != 0;
            if (a_alias != b_alias)
                return !a_alias;
            if (a.second.size() != b.second.size())
                return a.second.size() > b.second.size();
            return a.second < b.second;
        });
        std::vector<std::pair<std::string, std::string>> unique;
        for (const auto &entry : entries)
        {
            if (std::none_of(unique.begin(), unique.end(), [&](const auto &seen) { return seen.first == entry.first; }))
                unique.push_back(entry);
        }
        return unique;
    }();
    return table;
}

std::string HiraganaToRomaji(std::string_view kana)
{
    std::u32string codepoints = utf8::utf8to32(kana);
    for (char32_t &codepoint : codepoints)
    {
        if (codepoint >= U'ァ' && codepoint <= U'ヶ')
            codepoint -= 0x60;
    }
    const std::string hiragana = utf8::utf32to8(codepoints);
    std::string romaji;
    const auto &table = KanaToRomajiTable();
    size_t index = 0;
    while (index < hiragana.size())
    {
        if (hiragana.compare(index, 3, "っ") == 0 || hiragana.compare(index, 3, "ッ") == 0)
        {
            index += 3;
            std::string next;
            for (const auto &entry : table)
            {
                if (index + entry.first.size() <= hiragana.size() &&
                    hiragana.compare(index, entry.first.size(), entry.first) == 0)
                {
                    next = entry.second;
                    break;
                }
            }
            if (!next.empty() && IsConsonant(next.front()))
                romaji.push_back(next.front());
            else
                romaji += "xtsu";
            continue;
        }
        if (hiragana.compare(index, 3, "ん") == 0)
        {
            romaji.push_back('n');
            index += 3;
            continue;
        }
        bool matched = false;
        for (const auto &entry : table)
        {
            if (index + entry.first.size() <= hiragana.size() &&
                hiragana.compare(index, entry.first.size(), entry.first) == 0)
            {
                romaji += entry.second;
                index += entry.first.size();
                matched = true;
                break;
            }
        }
        if (!matched)
        {
            const unsigned char lead = static_cast<unsigned char>(hiragana[index]);
            index += lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : 4;
        }
    }
    return romaji;
}

std::vector<std::string> KanaForRomajiPrefix(std::string_view pending)
{
    if (pending.empty())
        return {};
    std::string prefix(pending);
    std::transform(prefix.begin(), prefix.end(), prefix.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });

    std::vector<std::string> kana;
    for (const auto &entry : RomajiTable())
    {
        if (entry.first.size() >= prefix.size() && entry.first.compare(0, prefix.size(), prefix) == 0)
        {
            kana.push_back(entry.second);
        }
    }
    std::sort(kana.begin(), kana.end());
    kana.erase(std::unique(kana.begin(), kana.end()), kana.end());
    return kana;
}

namespace
{
constexpr unsigned kScriptKeyF6 = 0x75;
constexpr unsigned kScriptKeyF7 = 0x76;
constexpr unsigned kScriptKeyF8 = 0x77;
constexpr unsigned kScriptKeyF9 = 0x78;

constexpr wchar_t kHalfwidthKatakanaToFullwidth[] =
    L"ヲァィゥェォャュョッーアイウエオカキクケコサシスセソタチツテトナニヌネノハヒフヘホマミムメモヤユヨラリルレロワン";

std::wstring Utf8ToWide(std::string_view text)
{
    const std::u32string codepoints = utf8::utf8to32(text);
    std::wstring wide;
    wide.reserve(codepoints.size());
    for (const char32_t codepoint : codepoints)
        wide.push_back(static_cast<wchar_t>(codepoint));
    return wide;
}

bool IsHiragana(wchar_t ch)
{
    return (ch >= 0x3041 && ch <= 0x3096) || ch == 0x309D || ch == 0x309E;
}

bool IsKatakana(wchar_t ch)
{
    return (ch >= 0x30A1 && ch <= 0x30F6) || ch == 0x30FC || ch == 0x30FD || ch == 0x30FE;
}

bool IsHalfwidthKatakana(wchar_t ch)
{
    return ch >= 0xFF61 && ch <= 0xFF9F;
}

wchar_t HiraganaToKatakanaChar(wchar_t ch)
{
    if ((ch >= 0x3041 && ch <= 0x3096) || ch == 0x309D || ch == 0x309E)
        return static_cast<wchar_t>(ch + 0x60);
    return ch;
}

wchar_t KatakanaToHiraganaChar(wchar_t ch)
{
    if ((ch >= 0x30A1 && ch <= 0x30F6) || ch == 0x30FD || ch == 0x30FE)
        return static_cast<wchar_t>(ch - 0x60);
    return ch;
}

wchar_t FullwidthToHalfwidthBase(wchar_t full)
{
    for (size_t i = 0; i < sizeof(kHalfwidthKatakanaToFullwidth) / sizeof(kHalfwidthKatakanaToFullwidth[0]); ++i)
        if (kHalfwidthKatakanaToFullwidth[i] == full)
            return static_cast<wchar_t>(0xFF66 + i);
    switch (full)
    {
    case L'。':
        return 0xFF61;
    case L'「':
        return 0xFF62;
    case L'」':
        return 0xFF63;
    case L'、':
        return 0xFF64;
    case L'・':
        return 0xFF65;
    default:
        return 0;
    }
}

std::wstring KatakanaToHalfwidth(wchar_t full)
{
    wchar_t base = full;
    wchar_t mark = 0;
    switch (full)
    {
    case L'ガ':
        base = L'カ', mark = 0xFF9E;
        break;
    case L'ギ':
        base = L'キ', mark = 0xFF9E;
        break;
    case L'グ':
        base = L'ク', mark = 0xFF9E;
        break;
    case L'ゲ':
        base = L'ケ', mark = 0xFF9E;
        break;
    case L'ゴ':
        base = L'コ', mark = 0xFF9E;
        break;
    case L'ザ':
        base = L'サ', mark = 0xFF9E;
        break;
    case L'ジ':
        base = L'シ', mark = 0xFF9E;
        break;
    case L'ズ':
        base = L'ス', mark = 0xFF9E;
        break;
    case L'ゼ':
        base = L'セ', mark = 0xFF9E;
        break;
    case L'ゾ':
        base = L'ソ', mark = 0xFF9E;
        break;
    case L'ダ':
        base = L'タ', mark = 0xFF9E;
        break;
    case L'ヂ':
        base = L'チ', mark = 0xFF9E;
        break;
    case L'ヅ':
        base = L'ツ', mark = 0xFF9E;
        break;
    case L'デ':
        base = L'テ', mark = 0xFF9E;
        break;
    case L'ド':
        base = L'ト', mark = 0xFF9E;
        break;
    case L'バ':
        base = L'ハ', mark = 0xFF9E;
        break;
    case L'ビ':
        base = L'ヒ', mark = 0xFF9E;
        break;
    case L'ブ':
        base = L'フ', mark = 0xFF9E;
        break;
    case L'ベ':
        base = L'ヘ', mark = 0xFF9E;
        break;
    case L'ボ':
        base = L'ホ', mark = 0xFF9E;
        break;
    case L'ヴ':
        base = L'ウ', mark = 0xFF9E;
        break;
    case L'パ':
        base = L'ハ', mark = 0xFF9F;
        break;
    case L'ピ':
        base = L'ヒ', mark = 0xFF9F;
        break;
    case L'プ':
        base = L'フ', mark = 0xFF9F;
        break;
    case L'ペ':
        base = L'ヘ', mark = 0xFF9F;
        break;
    case L'ポ':
        base = L'ホ', mark = 0xFF9F;
        break;
    default:
        break;
    }
    const wchar_t half = FullwidthToHalfwidthBase(base);
    if (!half)
        return std::wstring(1, full);
    std::wstring result(1, half);
    if (mark)
        result.push_back(mark);
    return result;
}

std::wstring HalfwidthToFullwidth(wchar_t base, wchar_t mark)
{
    switch (base)
    {
    case 0xFF61:
        return L"。";
    case 0xFF62:
        return L"「";
    case 0xFF63:
        return L"」";
    case 0xFF64:
        return L"、";
    case 0xFF65:
        return L"・";
    default:
        break;
    }
    if (base < 0xFF66 || base > 0xFF9D)
        return std::wstring(1, base);
    const wchar_t full = kHalfwidthKatakanaToFullwidth[base - 0xFF66];
    if (mark == 0)
        return std::wstring(1, full);
    wchar_t voiced = 0;
    if (mark == 0xFF9E)
    {
        switch (full)
        {
        case L'カ':
            voiced = L'ガ';
            break;
        case L'キ':
            voiced = L'ギ';
            break;
        case L'ク':
            voiced = L'グ';
            break;
        case L'ケ':
            voiced = L'ゲ';
            break;
        case L'コ':
            voiced = L'ゴ';
            break;
        case L'サ':
            voiced = L'ザ';
            break;
        case L'シ':
            voiced = L'ジ';
            break;
        case L'ス':
            voiced = L'ズ';
            break;
        case L'セ':
            voiced = L'ゼ';
            break;
        case L'ソ':
            voiced = L'ゾ';
            break;
        case L'タ':
            voiced = L'ダ';
            break;
        case L'チ':
            voiced = L'ヂ';
            break;
        case L'ツ':
            voiced = L'ヅ';
            break;
        case L'テ':
            voiced = L'デ';
            break;
        case L'ト':
            voiced = L'ド';
            break;
        case L'ハ':
            voiced = L'バ';
            break;
        case L'ヒ':
            voiced = L'ビ';
            break;
        case L'フ':
            voiced = L'ブ';
            break;
        case L'ヘ':
            voiced = L'ベ';
            break;
        case L'ホ':
            voiced = L'ボ';
            break;
        case L'ウ':
            voiced = L'ヴ';
            break;
        default:
            break;
        }
    }
    else if (mark == 0xFF9F)
    {
        switch (full)
        {
        case L'ハ':
            voiced = L'パ';
            break;
        case L'ヒ':
            voiced = L'ピ';
            break;
        case L'フ':
            voiced = L'プ';
            break;
        case L'ヘ':
            voiced = L'ペ';
            break;
        case L'ホ':
            voiced = L'ポ';
            break;
        default:
            break;
        }
    }
    if (voiced)
        return std::wstring(1, voiced);
    std::wstring result(1, full);
    result.push_back(mark == 0xFF9E ? 0x309B : 0x309C);
    return result;
}

void AppendScriptTarget(std::wstring &out, wchar_t fullwidthKatakana, unsigned key)
{
    const wchar_t kana = HiraganaToKatakanaChar(fullwidthKatakana);
    if (key == kScriptKeyF6)
        out += KatakanaToHiraganaChar(kana);
    else if (key == kScriptKeyF7)
        out += kana;
    else
        out += KatakanaToHalfwidth(kana);
}

bool IsAsciiLetter(wchar_t ch)
{
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z');
}
} // namespace

std::wstring ScriptTextFromRomaji(std::string_view raw, unsigned key)
{
    if (key == kScriptKeyF9)
    {
        std::wstring fullwidth;
        for (const char ch : raw)
        {
            if (ch == '\'')
                continue;
            if (ch >= '!' && ch <= '~')
                fullwidth.push_back(static_cast<wchar_t>(0xFF01 + (ch - '!')));
            else
                fullwidth.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
        }
        return fullwidth;
    }
    std::wstring text;
    std::string_view rest = raw;
    while (!rest.empty())
    {
        const auto segment = FirstRomajiSegment(rest);
        if (segment.empty())
            break;
        const auto converted = ConvertRomaji(segment);
        const auto kana = Utf8ToWide(converted.hiragana);
        for (const wchar_t ch : kana)
            AppendScriptTarget(text, ch, key);
        const auto consumed = converted.segments.empty() ? 0 : converted.segments.back().input_end;
        const auto pending = segment.substr(consumed);
        text.append(pending.begin(), pending.end());
        rest.remove_prefix(static_cast<size_t>(segment.data() - rest.data()) + segment.size());
    }
    return text;
}

std::wstring ConvertScriptText(std::wstring_view text, unsigned key)
{
    if (key == kScriptKeyF9)
    {
        std::wstring out;
        for (size_t i = 0; i < text.size(); ++i)
        {
            const wchar_t ch = text[i];
            if (IsHalfwidthKatakana(ch))
            {
                const wchar_t mark =
                    i + 1 < text.size() && (text[i + 1] == 0xFF9E || text[i + 1] == 0xFF9F) ? text[++i] : 0;
                out += HalfwidthToFullwidth(ch, mark);
            }
            else if (ch == L' ')
            {
                out += static_cast<wchar_t>(0x3000);
            }
            else if (ch >= 0x21 && ch <= 0x7E)
            {
                out += static_cast<wchar_t>(ch + 0xFEE0);
            }
            else
            {
                out += ch;
            }
        }
        return out;
    }
    std::wstring out;
    for (size_t i = 0; i < text.size();)
    {
        const wchar_t ch = text[i];
        if (IsAsciiLetter(ch))
        {
            size_t end = i;
            std::string romaji;
            while (end < text.size() && IsAsciiLetter(text[end]))
            {
                const wchar_t letter = text[end];
                romaji.push_back(static_cast<char>(letter >= L'A' && letter <= L'Z' ? letter - L'A' + 'a' : letter));
                ++end;
            }
            const auto converted = ConvertRomaji(romaji);
            if (converted.complete && converted.pending.empty() && !converted.hiragana.empty())
            {
                for (const wchar_t kana : Utf8ToWide(converted.hiragana))
                    AppendScriptTarget(out, kana, key);
            }
            else
            {
                out.append(text.data() + i, end - i);
            }
            i = end;
            continue;
        }
        if (IsHalfwidthKatakana(ch))
        {
            const wchar_t mark =
                i + 1 < text.size() && (text[i + 1] == 0xFF9E || text[i + 1] == 0xFF9F) ? text[++i] : 0;
            for (const wchar_t full : HalfwidthToFullwidth(ch, mark))
            {
                if (IsKatakana(full) || IsHiragana(full))
                    AppendScriptTarget(out, full, key);
                else
                    out += full;
            }
            ++i;
            continue;
        }
        if (IsHiragana(ch) || IsKatakana(ch))
        {
            if (ch == 0x30FC || ch == 0x30FD || ch == 0x30FE)
            {
                if (key == kScriptKeyF8)
                    out += KatakanaToHalfwidth(ch);
                else
                    out += key == kScriptKeyF6 ? KatakanaToHiraganaChar(ch) : ch;
            }
            else
            {
                const wchar_t full = HiraganaToKatakanaChar(ch);
                AppendScriptTarget(out, full, key);
            }
            ++i;
            continue;
        }
        out += ch;
        ++i;
    }
    return out;
}
} // namespace japanese
