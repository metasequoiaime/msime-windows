#include "../../core/data_path.h"
#include "../../core/input_session.h"
#include "../../japanese/japanese_sentence_decoder.h"
#include "../../japanese/japanese_completion.h"
#include "../../providers/japanese_candidate_provider.h"
#include "../../schemes/japanese_romaji_scheme.h"
#include <sqlite3.h>
#include <unordered_set>
#include "../../user_dictionary/user_dictionary_journal.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace
{
void require(bool value, const char *message)
{
    if (!value)
        throw std::runtime_error(message);
}

void make_model(const std::filesystem::path &path)
{
    struct Lemma
    {
        std::string reading;
        std::string surface;
        std::uint32_t cost;
        std::uint16_t right_id = 0;
    };
    std::vector<Lemma> lemmas = {{"か", "蚊", 100},
                                 {"かわ", "川", 7000},
                                 {"かわいい", "可愛い", 5},
                                 {"しんよう", "信用", 4000},
                                 {"しんようそ", "新要素", 1},
                                 {"は", "は", 100},
                                 {"はし", "橋", 4500},
                                 {"はし", "箸", 5000},
                                 {"はしる", "走る", 1},
                                 {"わたし", "私", 2000},
                                 {"わたしはしる", "私は走る", 1},
                                 {"いと", "意図", 1000},
                                 {"し", "し", 1000},
                                 {"いとし", "愛し", 1650},
                                 {"いとしい", "愛しい", 3000},
                                 {"くれ", "くれ", 500},
                                 {"ー", "ー", 300},
                                 {"く", "く", 100},
                                 {"しょ", "所", 100},
                                 {"こーひーまめ", "コーヒー豆", 100},
                                 {"し", "詩", 100},
                                 {"き", "木", 100},
                                 {"ん", "ン", 100},
                                 {"っ", "ッ", 100}};
    // More losing paths than fit in a beam. Only the final connection
    // distinguishes the winner from cheaper, otherwise identical homophones.
    for (unsigned i = 0; i < 16; ++i)
        lemmas.push_back({"てすと", "candidate" + std::to_string(10 + i), 100 + i, 1});
    lemmas.push_back({"てすと", "candidate99", 400, 0});
    std::stable_sort(lemmas.begin(), lemmas.end(),
                     [](const Lemma &a, const Lemma &b) { return a.reading < b.reading; });
    std::string strings;
    for (const auto &lemma : lemmas)
        strings += lemma.reading + lemma.surface;

    // A tiny MSJPDT1 model with two connection classes. Cheap longer words deliberately
    // outrank exact readings by lexical cost, so this checks conversion versus prediction.
    std::ofstream output(path, std::ios::binary);
    const auto integer = [&](std::uint64_t value, int width) {
        for (int i = 0; i < width; ++i)
            output.put(static_cast<char>((value >> (i * 8)) & 255));
    };
    const std::uint64_t connection_offset = 56 + 20 * lemmas.size();
    output.write("MSJPDT1", 8);
    integer(1, 4);
    integer(lemmas.size(), 4);
    integer(2, 4);
    integer(0, 4);
    integer(56, 8);
    integer(connection_offset, 8);
    integer(connection_offset + 8, 8);
    integer(strings.size(), 8);
    std::uint64_t offset = 0;
    for (const auto &lemma : lemmas)
    {
        integer(offset, 4);
        integer(lemma.reading.size(), 2);
        integer(offset + lemma.reading.size(), 4);
        integer(lemma.surface.size(), 2);
        integer(0, 2);
        integer(lemma.right_id, 2);
        integer(lemma.cost, 4);
        offset += lemma.reading.size() + lemma.surface.size();
    }
    for (int cost : {0, 0, 5000, 0})
        integer(cost, 2);
    output << strings;
    require(output.good(), "Could not write Japanese model fixture.");
}

std::vector<WordItem> query(JapaneseCandidateProvider &provider, const std::string &romaji)
{
    JapaneseRomajiScheme scheme;
    scheme.set_raw_input(romaji, romaji);
    return provider.query(scheme.build_request());
}

size_t position(const std::vector<WordItem> &candidates, const std::string &word)
{
    const auto found =
        std::find_if(candidates.begin(), candidates.end(), [&](const WordItem &item) { return item.word == word; });
    require(found != candidates.end(), "Expected Japanese candidate is missing.");
    return static_cast<size_t>(found - candidates.begin());
}

void run_test(const std::filesystem::path &root)
{
    std::filesystem::create_directories(root);
    const auto model = root / "dict_japanese.dat";
    const auto database = root / "msime.db";
    make_model(model);
    require(japanese::JapaneseSentenceDecoder(metasequoia::path_to_utf8(model)).ready(),
            "Japanese model fixture did not load.");
    sqlite3 *db = nullptr;
    require(sqlite3_open(metasequoia::path_to_utf8(database).c_str(), &db) == SQLITE_OK,
            "Could not open Japanese dictionary fixture.");
    const int status =
        sqlite3_exec(db,
                     "CREATE TABLE japanese_lexicon(code TEXT,value TEXT,weight INTEGER,PRIMARY KEY(code,value));"
                     "INSERT INTO japanese_lexicon VALUES('nihongo','日本語',100);"
                     "INSERT INTO japanese_lexicon VALUES('qja','蛇',90),('qju','樹',90),('qjo','序',90);"
                     "WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i<80) "
                     "INSERT INTO japanese_lexicon SELECT 'qfoo','fixture-'||i,100-i FROM n;",
                     nullptr, nullptr, nullptr);
    sqlite3_close(db);
    require(status == SQLITE_OK, "Could not populate Japanese dictionary fixture.");

    JapaneseCandidateProvider provider(metasequoia::path_to_utf8(database), metasequoia::path_to_utf8(model));
    const auto homophones = query(provider, "foo");
    require(std::count_if(homophones.begin(), homophones.end(),
                          [](const auto &item) {
                              return item.word.compare(0, 8, "fixture-") == 0 && item.pinyin == "foo";
                          }) == 80,
            "The prefix prediction budget hid exact matches in the original Japanese lexicon.");
    require(query(provider, "tesuto").front().word == "candidate99",
            "Pruning removed the best completed path before considering its terminal connection.");
    {
        const auto journal = metasequoia::path_to_utf8(root / "personal.db");
        JapaneseCandidateProvider personal(metasequoia::path_to_utf8(database), metasequoia::path_to_utf8(model),
                                           journal);
        const std::string code = "hashi";
        auto choices = query(personal, code);
        require(choices.size() > 1 && !choices[1].canonical_pinyin.empty(), "Missing canonical reading.");
        auto selected = choices[1];
        bool changed = true;
        for (int hit = 1; hit <= 2; ++hit)
            require(user_dictionary::adjust_candidate_ranking(
                        "", journal, "japanese:" + selected.canonical_pinyin, choices, selected.canonical_pinyin,
                        selected.word, "pin", 1, 2, false, &changed, user_dictionary::DictionaryKind::Japanese) &&
                        changed == (hit == 2),
                    "Japanese learning ignored its trigger count.");
        JapaneseCandidateProvider reopened(metasequoia::path_to_utf8(database), metasequoia::path_to_utf8(model),
                                           journal);
        require(query(reopened, "hasi").front().word == selected.word,
                "A learned rank was not shared across spellings.");
        const std::string user_word = "test-user-entry";
        require(reopened.create_word(SchemeType::JapaneseRomaji, selected.canonical_pinyin, user_word) == 0 &&
                    query(personal, code).front().word == user_word,
                "A user entry added by reading was unavailable.");
        require(reopened.delete_by_pinyin_and_word(SchemeType::JapaneseRomaji, code, user_word) == 0 &&
                    query(personal, code).front().word == selected.word,
                "Deleting a user entry did not restore ranking.");
    }
    const auto scripts = query(provider, "hashi");
    require(position(scripts, "はし") < 7 && position(scripts, "ハシ") < 7, "Literal kana fell off the first page.");
    const auto hashi = query(provider, "hashi");
    require(position(hashi, "橋") < position(hashi, "走る"), "Prediction displaced exact reading 橋.");
    require(position(hashi, "箸") < position(hashi, "走る"), "Prediction displaced exact reading 箸.");
    const auto shinyou = query(provider, "shin'you");
    require(position(shinyou, "信用") < position(shinyou, "新要素"), "Prediction displaced exact reading 信用.");
    const auto sentence = query(provider, "watashiha");
    require(position(sentence, "私は") < position(sentence, "私は走る"),
            "Prediction displaced a complete reading spanning multiple lemmas.");
    // Lemmas covering only a prefix of the reading (川, 蚊) are not conversions of
    // what was typed, so they must not push the whole-word prediction down.
    const auto kawai = query(provider, "kawai");
    require(position(kawai, "可愛い") < position(kawai, "川"), "Prefix fragment 川 outranked a prediction.");
    require(position(kawai, "可愛い") < position(kawai, "蚊"), "Prefix fragment 蚊 outranked a prediction.");
    require(hashi[position(hashi, "走る")].weight <= hashi[position(hashi, "箸")].weight,
            "A prediction outweighs the exact conversion ranked above it.");

    const auto pending = query(provider, "kaw");
    require(!pending.empty() && pending.front().word == "可愛い",
            "An unfinished consonant lost its phrase predictions.");
    const auto kana = query(provider, "ka");
    require(kana.size() >= 2 && kana[0].word == "か" && kana[1].word == "カ",
            "Single-kana candidates lost their priority.");
    const auto hyphen = query(provider, "-");
    require(hyphen.size() == 2 && hyphen[0].word == "ー" && hyphen[1].word == "-",
            "Long-vowel key changed its candidates.");
    require(std::count_if(hashi.begin(), hashi.end(), [](const WordItem &item) { return item.word == "橋"; }) == 1,
            "An exact reading was duplicated by prefix predictions.");

    JapaneseCandidateProvider without_model(metasequoia::path_to_utf8(database),
                                            metasequoia::path_to_utf8(root / "missing.dat"));
    const auto dictionary_only = query(without_model, "nihongo");
    require(position(dictionary_only, "日本語") == 0,
            "Dictionary-only conversion stopped working without the optional model.");

    for (const auto &[spelling, word] : std::initializer_list<std::pair<std::string, std::string>>{
             {"zya", "蛇"}, {"jya", "蛇"}, {"zyu", "樹"}, {"zyo", "序"}})
    {
        const auto whole = query(without_model, spelling);
        const auto part = query(without_model, spelling + "ka");
        require(whole[position(whole, word)].pinyin == spelling && part[position(part, word)].pinyin == spelling &&
                    without_model.find_candidate(SchemeType::JapaneseRomaji, spelling, word).has_value(),
                "An alias lost a legacy word or consumed the wrong number of original keys.");
    }
    const auto database_prefix = query(without_model, "nihongoha");
    require(database_prefix[position(database_prefix, "日本語")].pinyin == "nihongo",
            "A dictionary-only prefix consumed the suffix.");

    // 方案默认是 Quanpin：漏标的日文候选会被调频当拼音词写进拼音日志（#869）。
    const auto japanese_scheme = [](const std::vector<WordItem> &items) {
        return std::all_of(items.begin(), items.end(),
                           [](const WordItem &item) { return item.scheme == SchemeType::JapaneseRomaji; });
    };
    require(japanese_scheme(hashi) && japanese_scheme(kana) && japanese_scheme(hyphen) &&
                japanese_scheme(dictionary_only),
            "A Japanese candidate was left tagged with the default pinyin scheme.");
    const auto found = without_model.find_candidate(SchemeType::JapaneseRomaji, "nihongo", "日本語");
    require(found.has_value() && found->scheme == SchemeType::JapaneseRomaji,
            "find_candidate returned a Japanese candidate without its scheme.");

    // 候选保留实际输入的前缀，不能把后续音节也算进选中项。
    require(kawai[position(kawai, "川")].pinyin == "kawa" && kawai[position(kawai, "蚊")].pinyin == "ka",
            "A prefix candidate consumed the entire Japanese reading.");
    const auto contracted = query(provider, "kyaha");
    require(std::none_of(contracted.begin(), contracted.end(), [](const WordItem &item) { return item.word == "木"; }),
            "A prefix candidate split the middle of a contracted kana.");

    const metasequoia::RuntimePaths paths{root, root, root / "cache", root};
    const auto type = [](metasequoia::InputSession &session, const std::string &input) {
        for (const char ch : input)
            require(session.handle_character(ch).handled, "Japanese input was rejected.");
    };
    std::string learned;
    {
        metasequoia::InputSession session(SchemeType::Quanpin, 0, true, true, true, paths);
        session.set_frequency_adjustment({metasequoia::FrequencyAdjustmentMode::Pin, 1, 1});
        require(session.handle_character('R', true).handled, "Temporary Japanese did not start.");
        type(session, "hashi");
        require(session.candidates().size() > 1, "Fixture needs competing spellings.");
        learned = session.candidates()[1].word;
        require(session.select_candidate(1).commit == learned, "Selection did not commit the chosen alternative.");
    }
    {
        metasequoia::InputSession reopened(SchemeType::JapaneseRomaji, 0, true, true, true, paths);
        type(reopened, "hasi");
        require(!reopened.candidates().empty() && reopened.candidates().front().word == learned,
                "The native Japanese session lost a selection learned in temporary Japanese.");
    }
    const auto check_selection = [&](const std::string &input, const std::string &word, const std::string &rest) {
        metasequoia::InputSession session(SchemeType::JapaneseRomaji, 0, true, true, false, paths);
        type(session, input);
        const auto selected = session.select_candidate(word);
        require(selected.commit == word && session.preedit() == rest && session.has_composition(),
                "Selecting a Japanese prefix lost or changed the remaining input.");
    };
    check_selection("ka'mi", "か", "mi");
    check_selection("kawai", "川", "i");
    check_selection("aaaaaaaaa", "ああ", "aaaaaaa");
    check_selection("kyakyak", "キャ", "kyak");
    const auto repeated = query(provider, "aaaaaaaaa");
    require(std::is_sorted(repeated.begin(), repeated.end(),
                           [](const auto &a, const auto &b) { return a.pinyin.size() > b.pinyin.size(); }),
            "Shorter Japanese prefixes appeared ahead of longer candidates.");
    for (size_t length = 1; length < 9; ++length)
    {
        const auto found = std::find_if(repeated.begin(), repeated.end(), [&](const auto &item) {
            return item.pinyin == std::string(length, 'a') && item.word.size() == length * std::string("あ").size();
        });
        require(found != repeated.end(), "A complete romaji boundary had no selectable Japanese prefix.");
    }
    check_selection("watashiha", "私", "ha");
    check_selection("shiha", "詩", "ha");
    check_selection("siha", "詩", "ha");
    check_selection("n'ha", "ン", "ha");
    check_selection("nnha", "ン", "ha");
    check_selection("kka", "ッ", "ka");
    check_selection("kaw", "か", "w");
    check_selection("kaw", "カ", "w");
    check_selection("ka'ta", "か", "ta");

    // 固定候选位打开时 candidates() 走混排列表，分段选词后要按剩余输入重建。
    metasequoia::InputSession pinned(SchemeType::JapaneseRomaji, 0, true, true, false, paths);
    pinned.enable_fixed_positions();
    type(pinned, "kawai");
    require(pinned.select_candidate("川").commit == "川" && pinned.preedit() == "i",
            "Pinned selection lost the suffix.");
    require(!pinned.candidates().empty() && std::all_of(pinned.candidates().begin(), pinned.candidates().end(),
                                                        [](const WordItem &item) { return item.pinyin == "i"; }),
            "Pinned candidates still belonged to the input before the selection.");

    // Windows 分段选词直接调用 transition；公开会话接口还要正确结束整词和补全候选。
    metasequoia::InputSession segmented(SchemeType::JapaneseRomaji, 0, true, true, false, paths);
    segmented.set_pinyin_sequence_with_cases("WatashiHA");
    segmented.recompute_candidates();
    const auto item = segmented.candidates()[position(segmented.candidates(), "私")];
    const auto transition =
        segmented.advance_composition_after_selection(item.pinyin, item.word, item.canonical_pinyin, item.scheme);
    const auto progress = segmented.update_creating_word_progress("", "", item.word, transition);
    require(transition.continues_composition && transition.consumed_raw_input_with_cases == "Watashi" &&
                segmented.preedit() == "HA" && progress.preedit == "私HA" && !progress.completed,
            "The Windows selection transition did not preserve the Japanese suffix.");
    require(segmented.select_candidate("は").commit == "は" && !segmented.has_composition(),
            "The final Japanese segment did not finish composition.");
    type(segmented, "kaw");
    require(segmented.select_candidate("可愛い").commit == "可愛い" && !segmented.has_composition(),
            "A prediction left input behind after committing the complete candidate.");

    metasequoia::InputSession temporary(SchemeType::Quanpin, 0, true, true, false, paths);
    require(temporary.handle_character('R', true).handled, "Temporary Japanese did not start.");
    type(temporary, "'ka'mi");
    require(temporary.select_candidate("か").commit == "か" && temporary.preedit() == "Rmi",
            "The leading R-mode delimiter consumed the next segment.");
    require(temporary.select_candidate("み").commit == "み" && temporary.scheme() == SchemeType::Quanpin,
            "R mode did not finish after its last explicit segment.");
    require(temporary.handle_character('R', true).handled, "Temporary Japanese did not restart.");
    type(temporary, "kawai");
    require(temporary.select_candidate("川").commit == "川" && temporary.preedit() == "Ri" &&
                temporary.local_input_mode() == metasequoia::LocalInputMode::TemporaryJapanese,
            "Partial selection exited temporary Japanese before the suffix was selected.");
    require(temporary.select_candidate("い").commit == "い" && !temporary.has_composition() &&
                temporary.scheme() == SchemeType::Quanpin,
            "Completing temporary Japanese did not restore the original scheme.");
}
} // namespace

int main(int argc, char **argv)
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("msime-japanese-candidates-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    int result = 0;
    try
    {
        run_test(root);
        if (argc == 2)
        {
            require(japanese::JapaneseSentenceDecoder(argv[1]).ready(), "Release model did not load.");
            JapaneseCandidateProvider provider(metasequoia::path_to_utf8(root / "msime.db"), argv[1]);
            // Release-model accuracy is measured by eval_japanese_candidates on external held-out text.
            // Here exercise the production dictionary across onsets and assert structural invariants.
            for (char onset = 'a'; onset <= 'z'; ++onset)
            {
                for (const std::string suffix : {"", "a", "aen", "yout", "aimas"})
                {
                    const auto raw = std::string(1, onset) + suffix;
                    bool reached_prefix = false;
                    std::unordered_set<std::string> surfaces;
                    for (const auto &item : query(provider, raw))
                    {
                        const bool full = item.pinyin.size() == raw.size();
                        require(!item.word.empty() && surfaces.insert(item.word).second,
                                "A release-model candidate was empty or duplicated.");
                        require(raw.compare(0, item.pinyin.size(), item.pinyin) == 0 && !(reached_prefix && full),
                                "A prediction consumed a non-prefix or followed a partial conversion.");
                        reached_prefix |= !full;
                    }
                }
            }
        }
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        result = 1;
    }
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return result;
}
