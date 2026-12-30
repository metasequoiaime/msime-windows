#include <metasequoia/session.h>
#include "quanpin/fuzzy_pinyin.h"
#include "quanpin/quanpin_dictionary.h"
#include "quanpin/quanpin_query.h"
#include "../../core/input_session.h"
#include <sqlite3.h>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <functional>
#include <stdexcept>

using namespace metasequoia;
void require(bool value, const std::string &message)
{
    if (!value)
        throw std::runtime_error(message);
}
void type(Session &session, const std::string &text)
{
    for (char c : text)
        require(session.character(c).handled, "character rejected");
}
std::size_t index(Session &session, const std::string &word)
{
    const auto snapshot = session.snapshot();
    for (std::size_t i = 0; i < snapshot.candidates.size(); ++i)
        if (snapshot.candidates[i].word == word)
            return i;
    throw std::runtime_error("Missing " + word + " for " + snapshot.preedit);
}
bool contains(const std::vector<WordItem> &items, const std::string &word)
{
    return std::any_of(items.begin(), items.end(), [&](const auto &item) { return item.word == word; });
}
std::size_t position(const std::vector<WordItem> &items, const std::string &word)
{
    for (std::size_t i = 0; i < items.size(); ++i)
        if (items[i].word == word)
            return i;
    throw std::runtime_error("Missing " + word);
}
using CaseBody = std::function<void(const std::filesystem::path &)>;

struct ResegRow
{
    std::string key;
    std::string word;
    std::int64_t weight;
    std::string jp = {};
};

FuzzyPinyinOptions rules_of(std::initializer_list<FuzzyPinyinRule> rules)
{
    FuzzyPinyinOptions options;
    for (const auto rule : rules)
        options.rules |= static_cast<std::uint32_t>(rule);
    return options;
}

void insert_reseg_row(sqlite3 *db, const ResegRow &row)
{
    const auto table = quanpin::build_table_name(quanpin::split_segments(row.key));
    std::string escaped;
    for (const char c : row.key)
    {
        escaped += c;
        if (c == '\'')
            escaped += c;
    }
    const auto sql = "CREATE TABLE IF NOT EXISTS " + table +
                     "(key TEXT,jp TEXT,value TEXT,weight INTEGER);INSERT INTO " + table + " VALUES('" + escaped +
                     "','" + row.jp + "','" + row.word + "'," + std::to_string(row.weight) + ");";
    require(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK,
            "fixture insert " + row.key + ": " + sqlite3_errmsg(db));
}

void build_reseg_fixture(const std::filesystem::path &directory, const std::vector<ResegRow> &rows)
{
    std::filesystem::create_directories(directory);
    sqlite3 *db = nullptr;
    require(sqlite3_open((directory / "msime.db").u8string().c_str(), &db) == SQLITE_OK, "open fixture");
    try
    {
        require(sqlite3_exec(db, "BEGIN", nullptr, nullptr, nullptr) == SQLITE_OK, "begin fixture");
        for (const auto &row : rows)
            insert_reseg_row(db, row);
        require(sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr) == SQLITE_OK, "commit fixture");
    }
    catch (...)
    {
        sqlite3_close(db);
        throw;
    }
    sqlite3_close(db);
    std::filesystem::create_directories(directory / "helpcodes");
    std::ofstream(directory / "helpcodes" / "zrm_helpcode_big_unique.txt") << "中=ab\n";
}

RuntimePaths reseg_paths(const std::filesystem::path &directory)
{
    return RuntimePaths{directory, directory, directory, directory};
}

SessionOptions reseg_session(const std::filesystem::path &directory, FuzzyPinyinOptions fuzzy)
{
    SessionOptions options;
    options.paths = reseg_paths(directory);
    options.helpcode = false;
    options.autocorrect_types = 0;
    options.learning = false;
    options.fuzzy_pinyin = fuzzy;
    return options;
}

void type_input(InputSession &session, const std::string &text)
{
    for (const char character : text)
        require(session.handle_character(character).handled, "character rejected");
}

bool run_reseg_cases()
{
    const auto root =
        std::filesystem::temp_directory_path() /
        ("msime-fuzzy-reseg-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{root};
    bool passed = true;
    std::size_t next = 0;
    const auto run = [&](const std::string &name, const std::vector<ResegRow> &rows, const CaseBody &body) {
        const auto directory = root / std::to_string(next++);
        try
        {
            build_reseg_fixture(directory, rows);
            body(directory);
            std::cout << "ok " << name << '\n';
        }
        catch (const std::exception &error)
        {
            std::cerr << "FAILED " << name << ": " << error.what() << '\n';
            passed = false;
        }
    };
    const std::vector<ResegRow> shuang_fang_rows = {
        {"shuang", "双", 100}, {"shuang'fang", "双方", 1000}, {"su", "苏", 100}};

    run("shuangpin eg under EN_ENG gives en 恩 as a fuzzy row, and an eng row at 0.2 or more of its weight stays first",
        {{"eng", "嗯", 300}, {"en", "恩", 1000}}, [](const std::filesystem::path &directory) {
            InputSession session(SchemeType::Shuangpin, GetXiaoheShuangpinProfile(), reseg_paths(directory));
            session.set_fuzzy_pinyin_options(rules_of({FuzzyPinyinRule::EN_ENG}));
            type_input(session, "eg");
            const auto candidates = session.candidates();
            require(contains(candidates, "恩") && contains(candidates, "嗯"), "fixture rows missing from eg");
            require(candidates[position(candidates, "恩")].fuzzy, "en 恩 is not a fuzzy row");
            require(position(candidates, "嗯") < position(candidates, "恩"),
                    "eng row worth 0.3 of en 恩 fell behind the fuzzy row");
        });
    run("input display for suangfang separates at the reading boundary when shuangfang leads", shuang_fang_rows,
        [](const std::filesystem::path &directory) {
            InputSession session(SchemeType::Quanpin, 0u, false, true, false, reseg_paths(directory));
            session.set_fuzzy_pinyin_options(rules_of({FuzzyPinyinRule::S_SH}));
            type_input(session, "suangfang");
            require(!session.candidates().empty() && session.candidates().front().word == "双方",
                    "shuangfang was not the first candidate");
            const auto display = session.get_pinyin_segmentation_with_cases();
            require(display == "suang'fang", "display did not separate at the reading boundary: [" + display + "]");
        });
    run("session selecting the prefix row shuang leaves fang in the composition", shuang_fang_rows,
        [](const std::filesystem::path &directory) {
            Session session(reseg_session(directory, rules_of({FuzzyPinyinRule::S_SH})));
            type(session, "suangfang");
            require(session.select(index(session, "双")).commit == "双", "prefix row did not commit");
            require(session.snapshot().editing_text == "fang", "remaining input after the prefix row is not fang");
        });
    run("fuzzy-only spellings that are also prefixes still expand: zua/cua/sua/nia/len",
        {{"zhua", "抓", 1000},
         {"shua", "刷", 1000},
         {"chua", "欻", 1000},
         {"lia", "俩", 1000},
         {"nen", "嫩", 1000},
         {"leng", "冷", 1000},
         {"zhua'ren", "抓人", 1000},
         {"zuan", "钻", 10000}},
        [](const std::filesystem::path &directory) {
            {
                Session session(reseg_session(directory, rules_of({FuzzyPinyinRule::Z_ZH})));
                type(session, "zua");
                require(contains(session.snapshot().candidates, "抓"), "zua did not match zhua");
                require(contains(session.snapshot().candidates, "钻"), "zua lost prefix completion for zuan");
                require(session.select(index(session, "抓")).commit == "抓" && session.snapshot().preedit.empty(),
                        "zua selection did not consume the whole input");
            }
            {
                Session session(reseg_session(directory, rules_of({FuzzyPinyinRule::S_SH})));
                type(session, "sua");
                require(contains(session.snapshot().candidates, "刷"), "sua did not match shua");
            }
            {
                Session session(reseg_session(directory, rules_of({FuzzyPinyinRule::C_CH})));
                type(session, "cua");
                require(contains(session.snapshot().candidates, "欻"), "cua did not match chua");
            }
            {
                Session session(reseg_session(directory, rules_of({FuzzyPinyinRule::N_L})));
                type(session, "nia");
                require(contains(session.snapshot().candidates, "俩"), "nia did not match lia");
            }
            {
                Session session(reseg_session(directory, rules_of({FuzzyPinyinRule::N_L})));
                type(session, "len");
                require(contains(session.snapshot().candidates, "嫩"), "len did not match nen");
            }
            {
                Session session(reseg_session(directory, rules_of({FuzzyPinyinRule::Z_ZH})));
                type(session, "zuaren");
                require(contains(session.snapshot().candidates, "抓人"), "zuaren did not match zhua'ren");
            }
        });
    run("shuangpin fuzzy-only codes expand and consume both keys",
        {{"shuang", "双", 1000},
         {"zhuang", "装", 1000},
         {"chuang", "窗", 1000},
         {"zhua", "抓", 1000},
         {"shuang'pin", "双拼", 1000}},
        [](const std::filesystem::path &directory) {
            {
                auto options = reseg_session(directory, rules_of({FuzzyPinyinRule::S_SH}));
                options.scheme = SchemeType::Shuangpin;
                options.shuangpin_profile = GetXiaoheShuangpinProfile();
                Session session(options);
                type(session, "sl");
                const auto snapshot = session.snapshot();
                std::string dump;
                for (const auto &c : snapshot.candidates)
                    dump += c.word + "[" + c.pinyin + "|" + c.canonical_pinyin + (c.fuzzy ? "|fuzzy" : "") + "] ";
                require(contains(snapshot.candidates, "双"), "xiaohe sl did not match shuang: " + dump);
                require(session.select(index(session, "双")).commit == "双", "xiaohe sl selection failed: " + dump);
                require(session.snapshot().editing_text.empty(),
                        "xiaohe sl selection left input behind: " + session.snapshot().editing_text);
            }
            {
                auto options = reseg_session(directory, rules_of({FuzzyPinyinRule::Z_ZH}));
                options.scheme = SchemeType::Shuangpin;
                options.shuangpin_profile = GetXiaoheShuangpinProfile();
                Session session(options);
                type(session, "zl");
                require(contains(session.snapshot().candidates, "装"), "xiaohe zl did not match zhuang");
            }
            {
                auto options = reseg_session(directory, rules_of({FuzzyPinyinRule::C_CH}));
                options.scheme = SchemeType::Shuangpin;
                options.shuangpin_profile = GetXiaoheShuangpinProfile();
                Session session(options);
                type(session, "cl");
                require(contains(session.snapshot().candidates, "窗"), "xiaohe cl did not match chuang");
            }
            {
                auto options = reseg_session(directory, rules_of({FuzzyPinyinRule::Z_ZH}));
                options.scheme = SchemeType::Shuangpin;
                options.shuangpin_profile = GetXiaoheShuangpinProfile();
                Session session(options);
                type(session, "zx");
                require(contains(session.snapshot().candidates, "抓"), "xiaohe zx did not match zhua");
                require(session.select(index(session, "抓")).commit == "抓", "xiaohe zx selection failed");
                require(session.snapshot().editing_text.empty(), "xiaohe zx selection left input behind");
            }
            {
                auto options = reseg_session(directory, rules_of({FuzzyPinyinRule::S_SH}));
                options.scheme = SchemeType::Shuangpin;
                options.shuangpin_profile = GetZiranmaShuangpinProfile();
                Session session(options);
                type(session, "sdpn");
                const auto snapshot = session.snapshot();
                require(contains(snapshot.candidates, "双拼"), "ziranma sdpn did not match shuangpin");
                require(session.select(index(session, "双拼")).commit == "双拼", "sdpn selection failed");
                require(session.snapshot().editing_text.empty(), "sdpn selection left input behind");
            }
            {
                auto options = reseg_session(directory, {});
                options.scheme = SchemeType::Shuangpin;
                options.shuangpin_profile = GetXiaoheShuangpinProfile();
                Session session(options);
                type(session, "sl");
                bool whole_match = false;
                for (const auto &candidate : session.snapshot().candidates)
                    whole_match = whole_match || (candidate.word == "双" && candidate.pinyin == "sl");
                require(!whole_match, "fuzzy-off sl still matched shuang as one syllable");
            }
        });
    const auto shuangpin_session = [](const std::filesystem::path &directory, const ShuangpinProfile &profile,
                                      FuzzyPinyinOptions fuzzy) {
        auto options = reseg_session(directory, fuzzy);
        options.scheme = SchemeType::Shuangpin;
        options.shuangpin_profile = profile;
        return options;
    };
    run("shuangpin fuzzy-only codes keep the two-initial words and rank with them by weight",
        {{"zi'liao", "资料", 9000000, "zl"},
         {"zhuang", "装", 1000000},
         {"zuo'le", "座了", 10, "zl"},
         {"shuang", "双", 9000000},
         {"suo'lve", "所略", 1000, "sl"},
         {"fang", "方", 1000}},
        [&](const std::filesystem::path &directory) {
            const auto xiaohe = GetXiaoheShuangpinProfile();
            {
                Session session(shuangpin_session(directory, xiaohe, rules_of({FuzzyPinyinRule::Z_ZH})));
                type(session, "zl");
                const auto candidates = session.snapshot().candidates;
                require(position(candidates, "资料") < position(candidates, "装"), "frequent 资料 lost to 装");
                require(position(candidates, "装") < position(candidates, "座了"), "装 is behind rare 座了");
                require(session.select(index(session, "资料")).commit == "资料", "资料 did not commit");
                require(session.snapshot().editing_text.empty(), "资料 left input behind");
            }
            {
                Session session(shuangpin_session(directory, xiaohe, rules_of({FuzzyPinyinRule::S_SH})));
                type(session, "slfh");
                require(session.select(index(session, "双")).commit == "双", "双 did not commit");
                require(session.snapshot().editing_text == "fh",
                        "双 should consume sl only: " + session.snapshot().editing_text);
                require(contains(session.snapshot().candidates, "方"), "the rest is not read as fang");
            }
            {
                Session session(shuangpin_session(directory, xiaohe, rules_of({FuzzyPinyinRule::S_SH})));
                type(session, "s'l");
                for (const auto &candidate : session.snapshot().candidates)
                    require(candidate.word != "双" || candidate.pinyin != "sl", "a typed separator was ignored");
            }
        });
    std::vector<ResegRow> shei_rows = {{"shei", "谁", 1064240}, {"shei", "誰", 0},     {"shi", "是", 9000000},
                                       {"shi", "时", 5000000},  {"si", "四", 2000000}, {"shang", "上", 8000000},
                                       {"su", "苏", 100}};
    for (int i = 0; i < 30; ++i)
        shei_rows.push_back({"shi", "垫" + std::to_string(i), 1000 + i});
    const auto session_masked = [](unsigned autocorrect) {
        return [autocorrect](const std::filesystem::path &directory, FuzzyPinyinOptions fuzzy) {
            auto options = reseg_session(directory, fuzzy);
            options.autocorrect_types = autocorrect;
            return options;
        };
    };
    {
        const auto session_for = session_masked(0);
        run("sei under S_SH leads with the whole-input 谁 once, ahead of 誰", shei_rows,
            [&](const std::filesystem::path &directory) {
                Session session(session_for(directory, rules_of({FuzzyPinyinRule::S_SH})));
                type(session, "sei");
                const auto candidates = session.snapshot().candidates;
                require(!candidates.empty() && candidates.front().word == "谁",
                        "first candidate is " + (candidates.empty() ? std::string("none") : candidates.front().word));
                const auto &first = candidates.front();
                require(first.fuzzy && first.pinyin == "sei" && first.canonical_pinyin == "shei",
                        "first candidate reading is " + first.pinyin + "/" + first.canonical_pinyin);
                require(std::count_if(candidates.begin(), candidates.end(),
                                      [](const WordItem &item) { return item.word == "谁"; }) == 1,
                        "谁 is listed more than once");
                require(position(candidates, "谁") < position(candidates, "誰"), "weightless 誰 is ahead of 谁");
            });
    }
    const auto session_for = session_masked(0xf);
    for (const std::string word : {"谁", "誰"})
    {
        run("selecting " + word + " for sei consumes all three letters", shei_rows,
            [&](const std::filesystem::path &directory) {
                Session session(session_for(directory, rules_of({FuzzyPinyinRule::S_SH})));
                type(session, "sei");
                require(session.select(index(session, word)).commit == word, "word did not commit");
                require(session.snapshot().editing_text.empty(),
                        "input left behind: " + session.snapshot().editing_text);
            });
    }
    run("a fuzzy row read across an extra letter still consumes that letter",
        {{"shuo", "说", 1000000}, {"suo", "所", 500000}, {"hua", "话", 500000}},
        [](const std::filesystem::path &directory) {
            auto options = reseg_session(directory, rules_of({FuzzyPinyinRule::S_SH}));
            options.autocorrect_types = quanpin::kAutocorrectInsertion;
            Session session(options);
            type(session, "suolhua");
            const auto selected = index(session, "说");
            require(session.snapshot().candidates.at(selected).fuzzy, "说 is not a fuzzy row");
            require(session.select(selected).commit == "说", "word did not commit");
            require(session.snapshot().editing_text == "hua", "remaining input is " + session.snapshot().editing_text);
        });
    return passed;
}

int main()
{
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("msime-fuzzy-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup()
        {
            std::error_code ec;
            std::filesystem::remove_all(path, ec);
        }
    } cleanup{directory};
    try
    {
        // 建目录也得在 try 里：这是这批测试最靠前的一次可能失败的系统调用，漏在外面就又变成
        // 逃出 main 的异常，ctest 只看得到 0xC0000409，看不到到底哪个路径被拒了。
        std::filesystem::create_directories(directory);
        sqlite3 *db = nullptr;
        require(sqlite3_open((directory / "msime.db").u8string().c_str(), &db) == SQLITE_OK, "open fixture");
        const auto insert_weighted = [&](const std::string &key, const std::string &word, std::int64_t weight) {
            const auto segments = quanpin::split_segments(key);
            const auto table = quanpin::build_table_name(segments);
            std::string escaped;
            for (char c : key)
            {
                escaped += c;
                if (c == '\'')
                    escaped += c;
            }
            const auto sql = "CREATE TABLE IF NOT EXISTS " + table +
                             "(key TEXT,jp TEXT,value TEXT,weight INTEGER);INSERT INTO " + table + " VALUES('" +
                             escaped + "','','" + word + "'," + std::to_string(weight) + ");";
            require(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr) == SQLITE_OK,
                    "fixture insert " + key + ": " + sqlite3_errmsg(db));
        };
        const auto insert = [&](const std::string &key, const std::string &word) { insert_weighted(key, word, 100); };
        const std::vector<std::pair<std::string, std::string>> pairs = {
            {"zan", "zhan"}, {"can", "chan"}, {"san", "shan"}, {"na", "la"},      {"fa", "ha"},     {"ran", "lan"},
            {"ban", "bang"}, {"ben", "beng"}, {"bin", "bing"}, {"lian", "liang"}, {"guan", "guang"}};
        for (std::size_t i = 0; i < pairs.size(); ++i)
        {
            insert(pairs[i].first, "原" + std::to_string(i));
            insert(pairs[i].second, "糊" + std::to_string(i));
        }
        insert("zong", "宗");
        insert("zhong", "中");
        insert("guo", "国");
        insert("zhong'guo", "中国");
        // 回归夹具：权重取自出货词库的真实量级。xian->西安对先是真歧义（比值 3.3% 过门槛），
        // xie->西鄂、jiang->激昂被门槛拒收；youdian->尤迪安的键更长（you'di'an），旧排序按
        // 原始键长比较时，即使模糊音没有产出任何变体也会把它顶到第一。
        insert_weighted("xian", "先", 1662684);
        insert_weighted("xi'an", "西安", 55003);
        // 填充到首页之外：西安 的自然位置必须真的掉出前 6，保护位才有事可做。
        insert_weighted("xian", "现", 1500000);
        insert_weighted("xian", "线", 1400000);
        insert_weighted("xian", "县", 1300000);
        insert_weighted("xian", "限", 1200000);
        insert_weighted("xian", "显", 1100000);
        insert_weighted("xian", "险", 1000000);
        insert_weighted("huan", "换", 1662684);
        insert_weighted("huan", "还", 1500000);
        insert_weighted("huan", "欢", 1400000);
        insert_weighted("huan", "环", 1300000);
        insert_weighted("huan", "患", 1200000);
        insert_weighted("huan", "缓", 1100000);
        insert_weighted("huan", "幻", 1000000);
        insert_weighted("hu'an", "湖岸", 55003);
        insert_weighted("xie", "些", 3752167);
        insert_weighted("xie", "蟹", 10000);
        insert_weighted("xi'e", "西鄂", 6);
        insert_weighted("jiang", "将", 2629219);
        insert_weighted("jiang", "僵", 94955);
        insert_weighted("ji'ang", "激昂", 23740);
        insert_weighted("you'dian", "邮电", 999);
        insert_weighted("you'di'an", "尤迪安", 7);
        // 调频之后的备选切分：吉安 的权重（766925）是用户按 promote 调出来的，它已经把自己
        // 排到自然第 5 位。保护位不能再把它拽到第 2 位——那等于用一个固定槽位覆盖掉调频的
        // 结果，用户看到的就是「选一次就跳到第二，再怎么调也只能是第二」。
        insert_weighted("jian", "见", 3460998);
        insert_weighted("jian", "间", 3067939);
        insert_weighted("jian", "剑", 1151704);
        insert_weighted("jian", "件", 935235);
        insert_weighted("jian", "建", 598616);
        insert_weighted("jian", "检", 500000);
        insert_weighted("ji'an", "吉安", 766925);
        insert_weighted("ji'an", "积案", 9420);
        // 混排：权重取自出货词库。min 的生僻字权重为 0，旧实现把 ming 整组垫在它们后面。
        insert_weighted("min", "民", 902697);
        insert_weighted("min", "敏", 196615);
        insert_weighted("min", "缗", 0);
        insert_weighted("min", "黾", 0);
        insert_weighted("ming", "明", 2864492);
        insert_weighted("ming", "名", 1804559);
        insert_weighted("ming", "瞑", 6405);
        // 整句：lin'yi'bian 没有整词，词格要走模糊读音的 ling'yi（另一）才拼得出「另一边」。
        insert_weighted("lin", "林", 1435296);
        insert_weighted("ling", "另", 608814);
        insert_weighted("yi", "一", 5000000);
        insert_weighted("bian", "边", 800000);
        insert_weighted("ling'yi", "另一", 50000);
        sqlite3_close(db);
        std::filesystem::create_directories(directory / "helpcodes");
        std::ofstream(directory / "helpcodes" / "zrm_helpcode_big_unique.txt") << "中=ab\n宗=cd\n国=ef\n";
        RuntimePaths paths{directory, directory, directory, directory};
        QuanpinDictionary dictionary({}, paths);
        for (std::size_t i = 0; i < pairs.size(); ++i)
        {
            FuzzyPinyinOptions fuzzy{1u << i};
            const auto forward = dictionary.query(pairs[i].first, pairs[i].first, false, fuzzy);
            require(contains(forward, "糊" + std::to_string(i)), "missing forward rule " + std::to_string(i));
            require(
                contains(dictionary.query(pairs[i].second, pairs[i].second, false, fuzzy), "原" + std::to_string(i)),
                "missing reverse rule");
            require(!contains(dictionary.query(pairs[i].first, pairs[i].first, 0u), "糊" + std::to_string(i)),
                    "fuzzy polluted exact cache");
            require(!contains(dictionary.query(pairs[i].first, pairs[i].first, false,
                                               FuzzyPinyinOptions{1u << ((i + 1) % pairs.size())}),
                              "糊" + std::to_string(i)),
                    "unselected rule expanded");
        }
        // 回归断言：备选切分的保护位与模糊音分支的排序不得把罕见重码顶到主读音前面。
        const FuzzyPinyinOptions fuzzy_on{1u};
        const auto xian_list = dictionary.query("xian", "xian", 0u, fuzzy_on);
        require(xian_list.at(0).word == "先" && xian_list.at(1).word == "西安",
                "西安 must keep its protected second slot");
        const auto huan_list = dictionary.query("huan", "huan", 0u, fuzzy_on);
        require(huan_list.at(0).word == "换" && huan_list.at(1).word == "还" && position(huan_list, "湖岸") == 4,
                "a split syllable must stay on the first page without outranking common characters");
        const auto xie_list = dictionary.query("xie", "xie", 0u, fuzzy_on);
        require(xie_list.at(0).word == "些" && xie_list.at(1).word == "蟹" && position(xie_list, "西鄂") > 1,
                "rare re-segmentation outranked the exact reading");
        const auto jiang_list = dictionary.query("jiang", "jiang", 0u, fuzzy_on);
        require(jiang_list.at(0).word == "将" && jiang_list.at(1).word == "僵" && position(jiang_list, "激昂") > 1,
                "rare homophone word outranked the exact reading");
        const auto jian_list = dictionary.query("jian", "jian", 0u, fuzzy_on);
        require(position(jian_list, "吉安") == 4, "protected slot overrode a tuned candidate's earned rank");
        const auto youdian_list = dictionary.query("youdian", "you'dian", 0u, fuzzy_on);
        require(youdian_list.at(0).word == "邮电" && position(youdian_list, "尤迪安") > 0,
                "longer alternative key outranked the exact reading");
        // 模糊读音按折后权重与敲出的读音混排：常用的「明」「名」进到「敏」前面，生僻字垫底，
        // 敲出读音的首字「民」不让位。
        const FuzzyPinyinOptions in_ing{static_cast<std::uint32_t>(FuzzyPinyinRule::IN_ING)};
        const auto min_list = dictionary.query("min", "min", 0u, in_ing);
        require(min_list.at(0).word == "民", "exact reading lost the lead");
        require(position(min_list, "明") < position(min_list, "敏") &&
                    position(min_list, "名") < position(min_list, "敏"),
                "frequent fuzzy reading was not interleaved");
        require(position(min_list, "明") < position(min_list, "缗") &&
                    position(min_list, "敏") < position(min_list, "瞑"),
                "fuzzy merge ignored weights");
        require(min_list.at(position(min_list, "明")).fuzzy && !min_list.at(0).fuzzy, "fuzzy flag lost");
        // 回归 #1172：词格先猜出的整句与模糊读音的词库行同词时，留下的必须是词库行。
        // 留下整句的话，选中时 adjust_candidate_ranking 会把它当非词库来源直接回滚，
        // 用户怎么选都调不动。整句的 canonical 是猜出来的读音，可能和词库行不同，
        // 所以两种都验：qingdian 的「亲电」猜成 qin'dian，zhixin 的「执行」猜成 zhi'xin。
        {
            WordItem guessed("qing'dian", "亲电", 1234, CandidateSource::Generated, "qin'dian");
            guessed.sentence_association = true;
            WordItem real("qing'dian", "亲电", 166, CandidateSource::Database, "qin'dian");
            real.fuzzy = true;
            const auto merged =
                quanpin::merge_fuzzy_candidates(std::vector<WordItem>{guessed}, std::vector<WordItem>{real},
                                                [](const WordItem &item) { return item.pinyin.size(); });
            require(merged.size() == 1 && merged.front().source == CandidateSource::Database &&
                        merged.front().weight == 166 && merged.front().fuzzy,
                    "guessed sentence shadowed the fuzzy dictionary row");
        }
        {
            WordItem guessed("zhi'xin", "执行", 1, CandidateSource::Fallback, "zhi'xin");
            guessed.sentence_association = true;
            WordItem real("zhi'xin", "执行", 549104, CandidateSource::Database, "zhi'xing");
            real.fuzzy = true;
            const auto merged =
                quanpin::merge_fuzzy_candidates(std::vector<WordItem>{guessed}, std::vector<WordItem>{real},
                                                [](const WordItem &item) { return item.pinyin.size(); });
            require(merged.size() == 1 && merged.front().weight == 549104,
                    "guessed sentence with a different canonical shadowed the fuzzy row");
        }
        // 精确读音的词库行本来就是可调频的，模糊同词照旧去重，不抢它的位置。
        {
            WordItem exact_row("qing'dian", "亲电", 1548, CandidateSource::Database, "qing'dian");
            WordItem fuzzy_row("qing'dian", "亲电", 166, CandidateSource::Database, "qin'dian");
            fuzzy_row.fuzzy = true;
            const auto merged =
                quanpin::merge_fuzzy_candidates(std::vector<WordItem>{exact_row}, std::vector<WordItem>{fuzzy_row},
                                                [](const WordItem &item) { return item.pinyin.size(); });
            require(merged.size() == 1 && merged.front().weight == 1548,
                    "fuzzy row displaced the exact dictionary row");
        }
        // 整句：词格收模糊读音的跨度，canonical 记真实读音，pinyin 仍是敲的。
        SentenceAssociationOptions lattice_only;
        lattice_only.word_lattice = true;
        dictionary.set_sentence_association(lattice_only);
        const auto sentence_list = dictionary.query("linyibian", "lin'yi'bian", 0u, in_ing);
        const auto &sentence = sentence_list.at(position(sentence_list, "另一边"));
        require(sentence.pinyin == "lin'yi'bian" && sentence.canonical_pinyin == "ling'yi'bian",
                "fuzzy sentence identity lost");
        require(!contains(dictionary.query("linyibian", "lin'yi'bian", 0u), "另一边"),
                "fuzzy lattice leaked into exact cache");
        dictionary.set_sentence_association({});
        require(quanpin::fuzzy_syllables("zh", {0x7ff}) == std::vector<std::string>{"zh"},
                "incomplete initial changed");
        require(quanpin::fuzzy_syllables("bian", {1u << 6}) == std::vector<std::string>{"bian"},
                "an rule changed ian final");
        require(quanpin::fuzzy_segmentations(quanpin::Segments(20, "lan"), {0x7ff}).size() <= 63,
                "unbounded fuzzy beam");
        // 模糊专属拼写无论是否能再补成合法音节都要翻：sua/zua/cua 既是 suan/cuan/zuan 的
        // 前缀，也是 shua/chua/zhua 的模糊写法；nia、len、fe、ho、ra、ro、din、ten、tin 同理。
        {
            const auto s_sh = rules_of({FuzzyPinyinRule::S_SH});
            const auto z_zh = rules_of({FuzzyPinyinRule::Z_ZH});
            const auto c_ch = rules_of({FuzzyPinyinRule::C_CH});
            const auto n_l = rules_of({FuzzyPinyinRule::N_L});
            const auto f_h = rules_of({FuzzyPinyinRule::F_H});
            const auto r_l = rules_of({FuzzyPinyinRule::R_L});
            const auto en_eng = rules_of({FuzzyPinyinRule::EN_ENG});
            const auto in_ing = rules_of({FuzzyPinyinRule::IN_ING});
            const auto check = [](const char *typed, FuzzyPinyinOptions options, std::vector<std::string> expected,
                                  const char *message) {
                require(quanpin::fuzzy_syllables(typed, options) == expected, message);
            };
            check("sua", s_sh, {"shua"}, "sua did not expand to shua");
            check("zua", z_zh, {"zhua"}, "zua did not expand to zhua");
            check("cua", c_ch, {"chua"}, "cua did not expand to chua");
            check("nia", n_l, {"lia"}, "nia did not expand to lia");
            check("len", n_l, {"nen"}, "len did not expand to nen");
            check("len", r_l, {"ren"}, "len did not expand to ren");
            check("len", en_eng, {"leng"}, "len did not expand to leng");
            check("fe", f_h, {"he"}, "fe did not expand to he");
            check("ho", f_h, {"fo"}, "ho did not expand to fo");
            check("no", n_l, {"lo"}, "no did not expand to lo");
            check("ra", r_l, {"la"}, "ra did not expand to la");
            check("ro", r_l, {"lo"}, "ro did not expand to lo");
            check("din", in_ing, {"ding"}, "din did not expand to ding");
            check("ten", en_eng, {"teng"}, "ten did not expand to teng");
            check("tin", in_ing, {"ting"}, "tin did not expand to ting");
            check("zuan", z_zh, {"zuan", "zhuan"}, "legal syllable lost itself or its fuzzy reading");
            require(quanpin::fuzzy_resegment("zua", z_zh) == quanpin::Segments{"zua"},
                    "prefix zua was not resegmented as a fuzzy-only syllable");
            require(quanpin::fuzzy_resegment("zuaren", z_zh) == quanpin::Segments{"zua", "ren"},
                    "zuaren did not resegment at zua");
            require(quanpin::fuzzy_syllables("suang", s_sh) == std::vector<std::string>{"shuang"},
                    "fuzzy-only spelling suang no longer expands");
            require(quanpin::fuzzy_resegment("suangfang", s_sh) == quanpin::Segments{"suang", "fang"},
                    "suangfang did not resegment at suang");
            require(quanpin::fuzzy_resegment("suangf", s_sh) == quanpin::Segments{"suang", "f"} ||
                        quanpin::fuzzy_resegment("suangf", s_sh) == quanpin::Segments{"suang"},
                    "trailing incomplete part broke the resegmentation");
        }
        // 整串模糊行不插到纠错裁决和固定位前面，也不删同词的非模糊行。
        {
            const auto letters = [](const WordItem &item) {
                std::size_t count = 0;
                for (const char ch : item.pinyin)
                    count += ch != '\'';
                return count;
            };
            WordItem verdict("zai'zhe'li", "在这里", 10, CandidateSource::Database, "zai'zhe'li");
            verdict.corrected_from = "ziazheli";
            WordItem pinned("suang", "爽", 1, CandidateSource::UserDatabase, "suang");
            pinned.fixed_position = 2;
            WordItem whole("suang", "双", 1000000, CandidateSource::Database, "shuang");
            whole.fuzzy = true;
            WordItem duplicate("suang", "双", 5, CandidateSource::UserDatabase, "suang");
            const auto placed = quanpin::place_whole_fuzzy_candidates(std::vector<WordItem>{verdict, pinned},
                                                                      std::vector<WordItem>{whole}, 5, letters);
            require(placed.size() == 3 && placed[0].word == "在这里" && placed[1].word == "爽" &&
                        placed[2].word == "双",
                    "whole fuzzy row jumped ahead of a correction verdict or a pinned candidate");
            const auto kept = quanpin::place_whole_fuzzy_candidates(std::vector<WordItem>{duplicate},
                                                                    std::vector<WordItem>{whole}, 5, letters);
            require(kept.size() == 1 && kept[0].source == CandidateSource::UserDatabase && !kept[0].fuzzy,
                    "whole fuzzy row erased a same-word user dictionary row");
        }
        SessionOptions options;
        options.paths = paths;
        options.helpcode = false;
        options.autocorrect_types = 0;
        options.learning = false;
        options.fuzzy_pinyin.rules = 1;
        Session session(options);
        type(session, "zongguo");
        auto view = session.snapshot();
        const auto selected = view.candidates[index(session, "中国")];
        require(selected.pinyin == "zong'guo" && selected.canonical_pinyin == "zhong'guo",
                "typed/canonical identity lost");
        require(session.select(index(session, "中")).commit == "中" && session.snapshot().editing_text == "guo",
                "partial selection consumed canonical length");
        require(session.finish().commit == "国", "remaining composition failed");
        type(session, "zhong");
        require(session.select(index(session, "宗")).commit == "宗" && session.snapshot().preedit.empty(),
                "reverse selection left input behind");
        options.scheme = SchemeType::Shuangpin;
        Session doublePinyin(options);
        type(doublePinyin, "zsgo");
        require(doublePinyin.select(index(doublePinyin, "中")).commit == "中" &&
                    doublePinyin.snapshot().editing_text == "go",
                "shuangpin fuzzy consumption");
        require(doublePinyin.finish().commit == "国", "shuangpin suffix failed");
        options.helpcode = true;
        Session helped(options);
        type(helped, "zsaB");
        require(helped.select(index(helped, "中")).commit == "中" && helped.snapshot().preedit.empty(),
                "shuangpin helpcode fuzzy selection");
        options.scheme = SchemeType::Quanpin;
        Session helpedFull(options);
        type(helpedFull, "zongAB");
        require(helpedFull.select(index(helpedFull, "中")).commit == "中" && helpedFull.snapshot().preedit.empty(),
                "quanpin helpcode fuzzy selection");
        options.helpcode = false;
        options.learning = true;
        Session learned(options);
        type(learned, "zongguo");
        require(learned.select(index(learned, "中")).commit == "中", "learn prefix");
        require(learned.select(index(learned, "国")).commit == "国", "learn suffix");
        require(dictionary.find_candidate("zhong'guo", "中国").has_value(), "canonical phrase lost");
        require(!dictionary.find_candidate("zong'guo", "中国").has_value(), "learned mistyped pronunciation");
        options.scheme = SchemeType::Shuangpin;
        options.fuzzy_pinyin.rules = 0;
        Session exact(options);
        type(exact, "zsgo");
        require(!contains(exact.snapshot().candidates, "中国"), "session configuration leaked");
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < 200; ++i)
            dictionary.query("zongguo", "zong'guo", false, {0x7ff});
        const auto elapsed =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
        require(elapsed < 5000, "warm fuzzy queries exceeded 25 ms per query");
        std::cout << "200 warm fuzzy queries: " << elapsed << " ms\n";
        if (!run_reseg_cases())
            return 1;
        std::cout << "Fuzzy pinyin rules, cache isolation and session selection passed\n";
    }
    catch (const std::exception &error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
    catch (...)
    {
        std::cerr << "An exception escaped the test body.\n";
        return 1;
    }
}
