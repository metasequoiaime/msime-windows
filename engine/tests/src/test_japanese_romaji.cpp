#include "../../core/data_path.h"
#include "../../japanese/japanese_sentence_decoder.h"
#include "../../japanese/romaji_converter.h"
#include "../../contracts/romaji_preedit.h"
#include "../../contracts/jis_kana.h"
#include <algorithm>
#include "../../providers/japanese_candidate_provider.h"
#include "../../schemes/japanese_romaji_scheme.h"
#include <sqlite3.h>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <stdexcept>
#include <tuple>
#include <string>

namespace
{
void require(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}

void test_pending_predictions(const std::filesystem::path &root)
{
    std::filesystem::create_directories(root);
    const auto model = root / "dict_japanese.dat";
    const auto database = root / "msime.db";
    // One-token MSJPDT1 fixture, using the explicit little-endian test layout.
    const std::string reading = "おんながわ";
    const std::string surface = "女川";
    std::ofstream output(model, std::ios::binary);
    const auto integer = [&](std::uint64_t value, int width) {
        for (int i = 0; i < width; ++i)
            output.put(static_cast<char>((value >> (i * 8)) & 255));
    };
    output.write("MSJPDT1", 8);
    integer(1, 4);
    integer(1, 4);
    integer(1, 4);
    integer(0, 4);
    integer(56, 8);
    integer(76, 8);
    integer(78, 8);
    integer(reading.size() + surface.size(), 8);
    integer(0, 4);
    integer(reading.size(), 2);
    integer(reading.size(), 4);
    integer(surface.size(), 2);
    integer(0, 2);
    integer(0, 2);
    integer(1, 4);
    integer(0, 2);
    output << reading << surface;
    output.close();
    require(japanese::JapaneseSentenceDecoder(metasequoia::path_to_utf8(model)).ready(),
            "Japanese prediction fixture did not load.");
    sqlite3 *db = nullptr;
    require(sqlite3_open(metasequoia::path_to_utf8(database).c_str(), &db) == SQLITE_OK,
            "Could not create Japanese dictionary fixture.");
    const int status =
        sqlite3_exec(db, "CREATE TABLE japanese_lexicon(code TEXT,value TEXT,weight INTEGER,PRIMARY KEY(code,value));",
                     nullptr, nullptr, nullptr);
    sqlite3_close(db);
    require(status == SQLITE_OK, "Could not create Japanese dictionary table.");

    JapaneseCandidateProvider provider(metasequoia::path_to_utf8(database), metasequoia::path_to_utf8(model));
    for (const std::string spelling : {"onnnag", "on'nag", "ONNNAG"})
    {
        JapaneseRomajiScheme scheme;
        scheme.set_raw_input(spelling, spelling);
        const auto candidates = provider.query(scheme.build_request());
        if (candidates.empty() || candidates.front().word != surface)
            throw std::runtime_error("Nasal spelling lost its pending prediction: " + spelling);
    }
}

void run_test(const std::filesystem::path &root)
{
    struct Case
    {
        const char *romaji;
        const char *hiragana;
    };
    // nn completes one nasal without leaving a pending n, matching Mozc's
    // default romanji-hiragana table. n' remains an explicit separator.
    const Case cases[] = {{"n", "ん"},
                          {"nn", "ん"},
                          {"NN", "ん"},
                          {"nnn", "んん"},
                          {"nnnn", "んん"},
                          {"nna", "んあ"},
                          {"nni", "んい"},
                          {"nnya", "んや"},
                          {"na", "な"},
                          {"ni", "に"},
                          {"nya", "にゃ"},
                          {"ann", "あん"},
                          {"annai", "あんあい"},
                          {"annnai", "あんない"},
                          {"onnna", "おんな"},
                          {"rennai", "れんあい"},
                          {"ren'ai", "れんあい"},
                          {"ren'nai", "れんない"},
                          {"konnichiha", "こんいちは"},
                          {"konnnichiha", "こんにちは"},
                          {"kon'nichiha", "こんにちは"},
                          {"shin'you", "しんよう"},
                          {"shinnya", "しんや"},
                          {"kanpai", "かんぱい"},
                          {"nihongo", "にほんご"},
                          {"gakkou", "がっこう"},
                          {"matcha", "まっちゃ"},
                          {"kitchin", "きっちん"},
                          {"xtu", "っ"},
                          {"ltu", "っ"},
                          {"n-", "んー"},
                          {"zyajazyujuzzyojo", "じゃじゃじゅじゅっじょじょ"},
                          {"dyu", "ぢゅ"},
                          {"zyi", "じぃ"},
                          {"ji", "じ"},
                          {"cye", "ちぇ"},
                          {"kwi", "くぃ"},
                          {"ko-hi-", "こーひー"}};
    for (const auto &item : cases)
    {
        const auto converted = japanese::ConvertRomaji(item.romaji);
        if (converted.hiragana != item.hiragana || !converted.pending.empty() || !converted.complete)
            throw std::runtime_error(std::string("Unexpected romaji conversion for ") + item.romaji);
    }

    for (const auto &[first, second] :
         std::initializer_list<std::pair<const char *, const char *>>{{"zy", "jy"}, {"ty", "cy"}})
        for (char vowel : std::string("aiueo"))
        {
            const auto a = std::string(first) + vowel, b = std::string(second) + vowel;
            const auto x = japanese::ConvertRomaji(a), y = japanese::ConvertRomaji(b);
            require(x.complete && y.complete && x.hiragana == y.hiragana &&
                        japanese::DictionarySpelling(a, x) == japanese::DictionarySpelling(b, y),
                    "Equivalent spellings disagree on their kana or dictionary key.");
        }
    require(japanese::KanaForRomajiPrefix("zy") == japanese::KanaForRomajiPrefix("jy") &&
                japanese::DictionaryReading("ZYASYU") == japanese::DictionaryReading("jashu"),
            "Pending spellings or user dictionary readings differ.");
    for (const auto &[raw, kana] : std::initializer_list<std::pair<const char *, const char *>>{{"t'i", "てぃ"},
                                                                                                {"d'yu", "でゅ"},
                                                                                                {"kwi", "くぃ"},
                                                                                                {"hwi", "ふぃ"},
                                                                                                {"who", "うぉ"},
                                                                                                {"qeki", "くぇき"},
                                                                                                {"wyi", "ゐ"},
                                                                                                {"xka", "ゕ"},
                                                                                                {"lke", "ゖ"}})
    {
        const auto converted = japanese::ConvertRomaji(japanese::FirstRomajiSegment(raw));
        require(converted.complete && converted.hiragana == kana && japanese::DictionaryReading(raw) == kana,
                "An alternative input disagrees with its dictionary reading or segmentation.");
    }
    const Case displays[] = {{"R", "R"},
                             {"Ri", "R'i"},
                             {"Rit", "R'i't"},
                             {"Rito", "R'i'to"},
                             {"Ritos", "R'i'to's"},
                             {"Ritosi", "R'i'to'si"},
                             {"Rkit", "R'ki't"},
                             {"Rkitt", "R'ki'tt"},
                             {"Rkitte", "R'ki'tte"},
                             {"Rmatcha", "R'ma'tcha"},
                             {"Rka-", "R'ka-"},
                             {"Rka-n", "R'ka-n"},
                             {"Rka-nn", "R'ka-nn"},
                             {"Rka-'nn", "R'ka-'nn"},
                             {"Rko-hi-", "R'ko-hi-"},
                             {"Rkat'ika", "R'ka't'i'ka"},
                             {"Rzyazyu", "R'zya'zyu"},
                             {"Rjjazzyo", "R'jja'zzyo"},
                             {"Rkure-kusyo", "R'ku're-ku'syo"},
                             {"R'i'to's", "R'i'to's"},
                             {"R'ki'tt", "R'ki'tt"},
                             {"R'ki'tte", "R'ki'tte"},
                             {"R'ka'mi", "R'ka'mi"},
                             {"Rshin'you", "R'shi'n'yo'u"},
                             {"RKyo", "R'Kyo"},
                             {"Rky", "R'ky"}};
    for (const auto &item : displays)
    {
        const auto rendered = japanese::FormatRomajiPreedit(item.romaji, true);
        const std::string raw = item.romaji;
        const std::string expected = item.hiragana;
        require(rendered.text == std::wstring(expected.begin(), expected.end()) &&
                    rendered.caret.size() == raw.size() + 1,
                "Unexpected romaji display or caret map.");
        for (size_t i = 1; i <= raw.size(); ++i)
            require(rendered.text[rendered.caret[i] - 1] == raw[i - 1], "A raw key lost its display position.");
    }
    require(japanese::FormatRomajiPreedit("kitte", false).text == L"ki'tte", "Full Japanese gained an R prefix.");

    const auto selected = japanese::FormatRomajiPreedit("Rwww", true, L"言わ");
    require(selected.text == L"R'言わ'www" && selected.caret == std::vector<size_t>{0, 4, 6, 7, 8},
            "Temporary mode marker or caret misplaced after selecting a prefix.");
    require(japanese::FormatRomajiPreedit("R'ta", true, L"言わ").text == L"R'言わ'ta" &&
                japanese::FormatRomajiPreedit("R", true, L"言わ").text == L"R'言わ" &&
                japanese::FormatRomajiPreedit("ta", false, L"言わ").text == L"言わta",
            "Explicit separator, empty suffix or ordinary Japanese preedit regressed.");

    require(japanese::DictionaryReading("xn'ka") == "んか" && japanese::DictionaryReading("xnn'ya") == "んんや",
            "Explicit nasal lost a following boundary.");
    using japanese::PreeditStyle;
    for (const auto style : {PreeditStyle::Segmented, PreeditStyle::Raw, PreeditStyle::Kana})
    {
        const auto rendered = japanese::FormatJapanesePreedit("Rmonogatar", true, L"", style, false);
        const auto expected = style == PreeditStyle::Raw    ? L"Rmonogatar"
                              : style == PreeditStyle::Kana ? L"R'ものがたr"
                                                            : L"R'mo'no'ga'ta'r";
        require(rendered.text == expected && rendered.caret.size() == std::string_view("Rmonogatar").size() + 1 &&
                    std::is_sorted(rendered.caret.begin(), rendered.caret.end()) &&
                    rendered.caret.back() == rendered.text.size(),
                "Japanese display style or caret map incorrect.");
        for (const bool temporary : {false, true})
            for (const bool jis : {false, true})
                for (const auto suffix : {"", "chuu", "'ta'r"})
                    for (const std::wstring_view prefix : {L"", L"世界", L"世界中", L"𠮷野"})
                    {
                        const auto raw = (temporary ? std::string("R") : std::string()) + suffix;
                        const auto display = japanese::FormatJapanesePreedit(raw, temporary, prefix, style, jis);
                        const auto span = display.confirmed;
                        require(span.length == prefix.size() && display.text.substr(span.start, span.length) == prefix,
                                "The underline must cover exactly the selected text.");
                        if (!prefix.empty())
                            require(span.start == (temporary ? (jis || style == PreeditStyle::Raw ? 1u : 2u) : 0u),
                                    "The mode marker and its separator must stay outside the underline.");
                    }
        require(japanese::FormatJapanesePreedit("Rchita", true, {}, style, true).text == L"Rちた",
                "JIS layout must always display direct kana.");
    }
    require(japanese::FormatKanaCommit("ka", false) == L"か", "Enter must commit the displayed kana reading.");
    require(japanese::FormatKanaCommit("Rka", true) == L"か",
            "Temporary Japanese must not commit its display-only R marker.");
    require(japanese::FormatKanaCommit("Rsh", true, L"前") == L"前sh",
            "Enter must keep the selected prefix and unresolved romaji.");
    require(japanese::FormatKanaCommit("kitte", false, L"前") == L"前きって",
            "Enter must convert completed kana after the selected prefix.");
    require(japanese::FormatKanaCommit("R'ta", true) == L"た",
            "Display separators must not leak into the Enter commit text.");
    // Exercise the same open suffix after different completed syllables and mode markers.
    for (const bool temporary : {false, true})
        for (const std::string stem : {"", "you", "kitte"})
        {
            const auto raw = (temporary ? "R" + stem : stem);
            const std::wstring stemKana = japanese::FormatKanaPreedit(stem, false).text;
            for (const auto &[keys, expected] :
                 std::initializer_list<std::pair<const char *, const wchar_t *>>{{"n", L"n"},
                                                                                 {"N", L"N"},
                                                                                 {"ny", L"ny"},
                                                                                 {"nya", L"にゃ"},
                                                                                 {"na", L"な"},
                                                                                 {"nn", L"ん"},
                                                                                 {"nnn", L"んn"},
                                                                                 {"n'", L"ん"},
                                                                                 {"xn", L"ん"},
                                                                                 {"nk", L"んk"},
                                                                                 {"nkya", L"んきゃ"},
                                                                                 {"n-", L"んー"},
                                                                                 {"sh", L"sh"},
                                                                                 {"kk", L"っk"}})
            {
                const auto preedit =
                    japanese::FormatJapanesePreedit(raw + keys, temporary, L"前", PreeditStyle::Kana, false);
                const auto prefix = temporary ? L"R'前" : L"前";
                require(preedit.text == prefix + stemKana + expected &&
                            preedit.text.substr(preedit.confirmed.start, preedit.confirmed.length) == L"前" &&
                            preedit.caret.size() == raw.size() + std::string_view(keys).size() + 1 &&
                            std::is_sorted(preedit.caret.begin(), preedit.caret.end()) &&
                            preedit.caret.back() == preedit.text.size(),
                        "Live kana preview must preserve unresolved keys and their caret positions.");
            }
        }
    for (const auto spelling :
         {"ka",  "sya",    "nka",  "nya", "gya", "thi", "zye", "fyu",  "kya", "sha", "ja",  "ka'sya",
          "ssa", "matcha", "n'ya", "kkt", "kky", "ny",  "sh",  "sh'y", "R",   "t'i", "xtsu"})
    {
        std::string raw = spelling;
        const auto units = japanese::FormatKanaPreedit(raw, false, {}, true);
        size_t caret = 0;
        for (size_t i = 0; i < units.text.size(); ++i)
        {
            const auto at = caret;
            japanese::EditRomajiUnits(raw, caret, 0x27, 0);
            require(raw == spelling && units.caret[caret] == i + 1, "Movement must cross one unit without respelling.");
            auto backward = caret;
            auto forward = at;
            auto backText = raw;
            auto delText = raw;
            japanese::EditRomajiUnits(backText, backward, 0x08, 0);
            japanese::EditRomajiUnits(delText, forward, 0x2e, 0);
            auto expected = units.text;
            expected.erase(i, 1);
            const auto remaining = japanese::FormatKanaPreedit(delText, false, {}, true);
            require(backText == delText && forward == backward && remaining.text == expected &&
                        remaining.caret[forward] == i,
                    "Deleting one unit must preserve the remaining reading and caret.");
        }
        for (size_t i = units.text.size(); i > 0; --i)
        {
            japanese::EditRomajiUnits(raw, caret, 0x25, 0);
            require(raw == spelling && units.caret[caret] == i - 1, "Left must reverse right across kana units.");
        }
    }
    for (const auto &[raw, first, last] : {std::tuple{"sya", "shi", "lya"}, std::tuple{"nka", "nn", "ka"}})
    {
        std::string text = raw;
        size_t caret = text.size();
        japanese::EditRomajiUnits(text, caret, 0x25, 0);
        require(caret == 1 && text == raw, "Caret must preserve the original roman spelling.");
        auto other = text;
        auto middle = caret;
        japanese::EditRomajiUnits(other, middle, 0x2e, 0);
        japanese::EditRomajiUnits(text, caret, 0x08, 0);
        require(other == first && text == last, "Detached kana must have an independently typable spelling.");
    }
    // The temporary marker occupies one slot of the same TSF raw buffer.
    for (const auto capacity : {japanese::JapaneseRawCapacity, japanese::JapaneseRawCapacity - 1})
    {
        for (const size_t extra : {size_t{0}, size_t{1}, size_t{2}})
        {
            const std::string prefix(capacity - 4 + extra, 'a');
            const auto expected = prefix + (extra == 0 ? "ltsu" : "k");
            for (unsigned key : {0x08u, 0x2eu})
            {
                auto raw = prefix + "kk";
                size_t caret = raw.size() - (key == 0x2e);
                japanese::EditRomajiUnits(raw, caret, key, 0, capacity);
                require(raw == expected && caret == raw.size(),
                        "Delete the requested unit and respell only when the result fits.");
            }
        }
        std::string chain(capacity, 'k');
        size_t caret = chain.size();
        japanese::EditRomajiUnits(chain, caret, 0x08, 0, capacity);
        require(chain == std::string(capacity - 1, 'k') && caret == chain.size(),
                "Overflow must leave every unselected raw key intact even after a long geminate chain.");
    }
    std::string jisRaw;
    size_t cursor = 0;
    for (auto scan : {0x1e, 0x10, 0x02})
        japanese::EditJisKana(jisRaw, cursor, 0, japanese::JisKanaKey(scan, false));
    require(japanese::FormatKanaPreedit(jisRaw, false).text == L"ちたぬ", "JIS number or letter row mismatch.");
    japanese::EditJisKana(jisRaw, cursor, 0x08, 0);
    japanese::EditJisKana(jisRaw, cursor, 0, L'゛');
    japanese::EditJisKana(jisRaw, cursor, 0, L'は');
    japanese::EditJisKana(jisRaw, cursor, 0, L'゜');
    require(japanese::FormatKanaPreedit(jisRaw, false).text == L"ちだぱ", "JIS editing and voicing mismatch.");
    require(japanese::JisKanaKey(0x33, true) == L'、' && japanese::JisKanaKey(0x34, true) == L'。' &&
                japanese::JisKanaKey(0x73, false) == L'ろ' && japanese::JisKanaKey(0x7d, false) == L'ー',
            "JIS symbol keys mismatch.");
    const auto pending = japanese::ConvertRomaji("nnk");
    require(pending.hiragana == "ん" && pending.pending == "k" && !pending.complete,
            "A consonant after nn should remain pending without duplicating the nasal.");

    JapaneseRomajiScheme scheme;
    scheme.handle_key('N', 0, u'n');
    scheme.handle_key('N', 0, u'n');
    const auto nasal = scheme.build_request();
    require(nasal.raw_input == "nn" && nasal.segmentation == "ん",
            "The scheme must retain both typed keys while converting a single nasal.");
    scheme.handle_key('A', 0, u'a');
    require(scheme.build_request().segmentation == "んあ", "A vowel after nn reused the second n.");
    scheme.handle_key(ImeKey::Backspace, 0, 0);
    require(scheme.build_request().segmentation == "ん", "Deleting the vowel duplicated the nasal.");
    scheme.handle_key(ImeKey::Backspace, 0, 0);
    require(scheme.build_request().raw_input == "n", "Backspace did not remove exactly one typed key.");
    require(japanese::ScriptTextFromRomaji("nihongo", 0x75) == L"にほんご", "F6 must convert romaji to hiragana.");
    require(japanese::ScriptTextFromRomaji("nihongo", 0x76) == L"ニホンゴ", "F7 must convert romaji to katakana.");
    require(japanese::ScriptTextFromRomaji("nihongo", 0x77) == L"ﾆﾎﾝｺﾞ",
            "F8 must convert romaji to half-width katakana.");
    require(japanese::ScriptTextFromRomaji("nihongo", 0x78) == L"ｎｉｈｏｎｇｏ",
            "F9 must convert romaji to full-width alphanumeric.");
    require(japanese::ScriptTextFromRomaji("kitte", 0x77) == L"ｷｯﾃ", "Geminate kana must stay in the conversion.");
    require(japanese::ConvertScriptText(L"にほんご", 0x76) == L"ニホンゴ",
            "Selected hiragana must convert to katakana.");
    require(japanese::ConvertScriptText(L"ニホンゴ", 0x77) == L"ﾆﾎﾝｺﾞ",
            "Selected katakana must convert to half-width katakana.");
    require(japanese::ConvertScriptText(L"ﾆﾎﾝｺﾞ", 0x75) == L"にほんご",
            "Selected half-width katakana must convert to hiragana.");
    require(japanese::ConvertScriptText(L"nihongo", 0x76) == L"ニホンゴ", "Selected romaji must convert to katakana.");
    require(japanese::ConvertScriptText(L"abc123", 0x78) == L"ａｂｃ１２３",
            "Selected ASCII letters and digits must convert to full-width.");
    require(japanese::ConvertScriptText(L"日本語", 0x76) == L"日本語", "Kanji without a reading must stay untouched.");
    require(japanese::ConvertScriptText(L"abc", 0x76) == L"abc", "An incomplete romaji run must stay untouched.");
    test_pending_predictions(root);
}
} // namespace

int main()
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("msime-japanese-romaji-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    int result = 0;
    try
    {
        run_test(root);
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        result = 1;
    }
    std::filesystem::remove_all(root);
    return result;
}
