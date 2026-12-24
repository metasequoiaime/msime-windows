#include "settings/dictionary_manager.h"
#include "settings/dictionary_validation.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"

#include <windows.h>
#include <sqlite3.h>
#include <stdlib.h>

#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

TEST_CASE(DictionaryFullPinyinValidationRejectsAbbreviatedSyllables)
{
    quanpin::Segments segments;
    std::string normalized;

    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin("nihao", segments, normalized));
    REQUIRE_EQ(normalized, std::string("ni'hao"));
    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin("ni hao", segments, normalized));
    REQUIRE_EQ(normalized, std::string("ni'hao"));
    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin("xi'an", segments, normalized));
    REQUIRE_EQ(normalized, std::string("xi'an"));
    // ü 别名按词库的写法入库，否则查询归一后永远查不到这一行。
    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin("xvan'lue", segments, normalized));
    REQUIRE_EQ(normalized, std::string("xuan'lve"));
    REQUIRE(!SettingsDictionary::Validation::NormalizeFullPinyin("nh", segments, normalized));
    REQUIRE(!SettingsDictionary::Validation::NormalizeFullPinyin("ni'h", segments, normalized));
    REQUIRE(!SettingsDictionary::Validation::NormalizeFullPinyin("ni'", segments, normalized));
}

TEST_CASE(DictionaryFullPinyinPicksSegmentationMatchingSyllableCount)
{
    quanpin::Segments segments;
    std::string normalized;

    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin("xian", segments, normalized));
    REQUIRE_EQ(normalized, std::string("xian"));
    REQUIRE_EQ(segments.size(), static_cast<size_t>(1));

    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin("xian", segments, normalized, 2));
    REQUIRE_EQ(normalized, std::string("xi'an"));
    REQUIRE_EQ(segments.size(), static_cast<size_t>(2));

    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin("a'a'a'a'a'a'a'a", segments, normalized, 8));
    REQUIRE_EQ(normalized, std::string("a'a'a'a'a'a'a'a"));
    REQUIRE_EQ(segments.size(), static_cast<size_t>(8));

    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin("abalatiyayunhai", segments, normalized, 7));
    REQUIRE_EQ(normalized, std::string("a'ba'la'ti'ya'yun'hai"));
    REQUIRE_EQ(segments.size(), static_cast<size_t>(7));
}

TEST_CASE(DictionaryFullPinyinPreservesExplicitSyllableBoundaries)
{
    struct Example
    {
        const char *input;
        const char *normalized;
    };
    const Example examples[] = {
        {"gong an", "gong'an"},
        {"gong an ji guan", "gong'an'ji'guan"},
        {"gong gong an quan", "gong'gong'an'quan"},
        {"xi an", "xi'an"},
        {" \tGONG  an \r\n", "gong'an"},
        {"gong ' an ji\tguan", "gong'an'ji'guan"},
        {"gong an'ji guan", "gong'an'ji'guan"},
    };
    for (const auto &example : examples)
    {
        const auto expected = quanpin::split_segments(example.normalized);
        for (size_t syllables : {size_t{0}, expected.size()})
        {
            quanpin::Segments segments;
            std::string normalized;
            REQUIRE(
                SettingsDictionary::Validation::NormalizeFullPinyin(example.input, segments, normalized, syllables));
            REQUIRE_EQ(normalized, std::string(example.normalized));
            REQUIRE_EQ(segments, expected);
        }
    }
}

TEST_CASE(DictionaryFullPinyinSegmentsWithoutCorrectingSpelling)
{
    quanpin::Segments segments;
    std::string normalized;
    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin("gongan", segments, normalized));
    REQUIRE_EQ(normalized, std::string("gong'an"));

    for (const char *input : {"g an", "gong ann", "gong a1", "'gong an", "gong an'", "gong''an", "shangh"})
        REQUIRE(!SettingsDictionary::Validation::NormalizeFullPinyin(input, segments, normalized));
}

TEST_CASE(QuickPhraseValidationMatchesNamedPipeWcharCapacity)
{
    REQUIRE(SettingsDictionary::Validation::QuickPhraseFitsNamedPipe(std::string(199, 'a')));
    REQUIRE(!SettingsDictionary::Validation::QuickPhraseFitsNamedPipe(std::string(200, 'a')));

    const std::string emoji = "\xF0\x9F\x98\x80";
    REQUIRE(SettingsDictionary::Validation::QuickPhraseFitsNamedPipe(std::string(197, 'a') + emoji));
    REQUIRE(!SettingsDictionary::Validation::QuickPhraseFitsNamedPipe(std::string(198, 'a') + emoji));
}

TEST_CASE(QuickPhraseLimitCountsUtf16UnitsUpTo4096)
{
    using SettingsDictionary::Validation::QuickPhraseWithinLimit;
    REQUIRE(QuickPhraseWithinLimit(std::string(200, 'a')));
    REQUIRE(QuickPhraseWithinLimit(std::string(4096, 'a')));
    REQUIRE(!QuickPhraseWithinLimit(std::string(4097, 'a')));

    // 换行和代理对都按 UTF-16 码元计：emoji 占两个，换行占一个。
    const std::string emoji = "\xF0\x9F\x98\x80";
    REQUIRE(QuickPhraseWithinLimit(std::string(4094, 'a') + emoji));
    REQUIRE(!QuickPhraseWithinLimit(std::string(4095, 'a') + emoji));
    REQUIRE(QuickPhraseWithinLimit(std::string(4094, 'a') + "\n\n"));
    REQUIRE(!QuickPhraseWithinLimit(std::string(4095, 'a') + "\n\n"));
    // 汉字在 UTF-8 里占三个字节，但只算一个码元。
    std::string han;
    for (int i = 0; i < 4096; ++i)
        han += "\xE4\xBD\xA0";
    REQUIRE(QuickPhraseWithinLimit(han));
    REQUIRE(!QuickPhraseWithinLimit(han + "a"));
}

TEST_CASE(QuickPhraseNormalizesEveryNewlineFlavorToLf)
{
    using SettingsDictionary::Validation::NormalizeQuickPhraseText;
    REQUIRE_EQ(NormalizeQuickPhraseText("> [!tip]"), std::string("> [!tip]"));
    REQUIRE_EQ(NormalizeQuickPhraseText("a\r\nb"), std::string("a\nb"));
    REQUIRE_EQ(NormalizeQuickPhraseText("a\rb"), std::string("a\nb"));
    REQUIRE_EQ(NormalizeQuickPhraseText("a\nb"), std::string("a\nb"));
    // 结尾空行是模板类短语的正常写法，不能被折掉。
    REQUIRE_EQ(NormalizeQuickPhraseText("a\r\n\r\n"), std::string("a\n\n"));
}

TEST_CASE(QuickPhraseImportExportEscapesRoundTrip)
{
    using SettingsDictionary::Validation::EscapeQuickPhraseField;
    using SettingsDictionary::Validation::UnescapeQuickPhraseField;

    const std::string phrase = "> [!tip]\n\nC:\\path\tcol";
    const std::string escaped = EscapeQuickPhraseField(phrase);
    REQUIRE_EQ(escaped, std::string("> [!tip]\\n\\nC:\\\\path\\tcol"));
    REQUIRE(escaped.find('\n') == std::string::npos);
    REQUIRE(escaped.find('\t') == std::string::npos);
    REQUIRE_EQ(UnescapeQuickPhraseField(escaped), phrase);

    // 手写文件里的正则和路径不能被当成转义吃掉。
    REQUIRE_EQ(UnescapeQuickPhraseField("\\d+\\w"), std::string("\\d+\\w"));
    REQUIRE_EQ(UnescapeQuickPhraseField("trailing\\"), std::string("trailing\\"));
}

TEST_CASE(QuickPhraseCapacityCountsNewlineCharacters)
{
    // 换行也走命名管道，每个占一个 wchar。
    REQUIRE(SettingsDictionary::Validation::QuickPhraseFitsNamedPipe(std::string(197, 'a') + "\n\n"));
    REQUIRE(!SettingsDictionary::Validation::QuickPhraseFitsNamedPipe(std::string(198, 'a') + "\n\n"));
}

TEST_CASE(CodedDictionaryImportRequiresTabsAndPreservesSpacesInWords)
{
    std::string word;
    std::string code;
    std::string message;
    int weight = -1;

    REQUIRE(SettingsDictionary::Validation::ParseCodedImportLine("包含 空格的词\tbao'han'kong'ge'de'ci\t123", word,
                                                                 code, weight, message));
    REQUIRE_EQ(word, std::string("包含 空格的词"));
    REQUIRE_EQ(code, std::string("bao'han'kong'ge'de'ci"));
    REQUIRE_EQ(weight, 123);

    REQUIRE(!SettingsDictionary::Validation::ParseCodedImportLine("普通词 putongci 10", word, code, weight, message));
    REQUIRE(!SettingsDictionary::Validation::ParseCodedImportLine("普通词\tputongci\t10\textra", word, code, weight,
                                                                  message));
}

TEST_CASE(CodedDictionaryImportAcceptsOptionalWeightAndRimeUserdb)
{
    std::string word;
    std::string code;
    std::string message;
    int weight = -1;

    REQUIRE(SettingsDictionary::Validation::ParseCodedImportLine("普通词\tputongci", word, code, weight, message));
    REQUIRE_EQ(word, std::string("普通词"));
    REQUIRE_EQ(code, std::string("putongci"));
    REQUIRE_EQ(weight, SettingsDictionary::Validation::kDefaultPinyinImportWeight);

    REQUIRE(SettingsDictionary::Validation::ParseCodedImportLine("你好\tni hao\tc=3 d=0.12 t=12345", word, code, weight,
                                                                 message));
    REQUIRE_EQ(word, std::string("你好"));
    REQUIRE_EQ(code, std::string("ni hao"));
    REQUIRE_EQ(weight, SettingsDictionary::Validation::kDefaultPinyinImportWeight);

    REQUIRE(SettingsDictionary::Validation::ParseCodedImportLine("西安\txi an\tc=1", word, code, weight, message));
    REQUIRE_EQ(word, std::string("西安"));
    REQUIRE_EQ(code, std::string("xi an"));
    REQUIRE_EQ(weight, SettingsDictionary::Validation::kDefaultPinyinImportWeight);

    REQUIRE(
        !SettingsDictionary::Validation::ParseCodedImportLine("普通词\tputongci\tabc", word, code, weight, message));
}

TEST_CASE(ImportLineSkipWalksYamlFrontMatterAndComments)
{
    bool in_yaml_header = false;
    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("", in_yaml_header));
    REQUIRE(!in_yaml_header);
    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("   ", in_yaml_header));
    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("# Rime user dictionary", in_yaml_header));
    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("#@/db_name\tluna_pinyin", in_yaml_header));
    REQUIRE(!SettingsDictionary::Validation::ShouldSkipImportLine("你好\tni hao\t1", in_yaml_header));

    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("---", in_yaml_header));
    REQUIRE(in_yaml_header);
    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("name: luna_pinyin", in_yaml_header));
    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("sort: by_weight", in_yaml_header));
    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("  ---", in_yaml_header));
    REQUIRE(in_yaml_header);
    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("...", in_yaml_header));
    REQUIRE(!in_yaml_header);
    REQUIRE(!SettingsDictionary::Validation::ShouldSkipImportLine("你好\tni hao", in_yaml_header));
    REQUIRE(SettingsDictionary::Validation::ShouldSkipImportLine("  # comment after body", in_yaml_header));
}

TEST_CASE(CodedQuanpinImportAcceptsExportedApostropheTsv)
{
    std::string word;
    std::string code;
    std::string message;
    int weight = -1;
    quanpin::Segments segments;
    std::string normalized;

    REQUIRE(SettingsDictionary::Validation::ParseCodedImportLine("啊啊啊啊啊啊啊啊\ta'a'a'a'a'a'a'a\t41", word, code,
                                                                 weight, message));
    REQUIRE_EQ(word, std::string("啊啊啊啊啊啊啊啊"));
    REQUIRE_EQ(code, std::string("a'a'a'a'a'a'a'a"));
    REQUIRE_EQ(weight, 41);
    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin(code, segments, normalized, 8));
    REQUIRE_EQ(segments.size(), static_cast<size_t>(8));

    REQUIRE(SettingsDictionary::Validation::ParseCodedImportLine("阿巴拉提亚云海\ta'ba'la'ti'ya'yun'hai\t13", word,
                                                                 code, weight, message));
    REQUIRE_EQ(word, std::string("阿巴拉提亚云海"));
    REQUIRE_EQ(code, std::string("a'ba'la'ti'ya'yun'hai"));
    REQUIRE_EQ(weight, 13);
    REQUIRE(SettingsDictionary::Validation::NormalizeFullPinyin(code, segments, normalized, 7));
    REQUIRE_EQ(normalized, std::string("a'ba'la'ti'ya'yun'hai"));
    REQUIRE_EQ(segments.size(), static_cast<size_t>(7));
}

namespace
{
// 单字码取自出厂 wubi86 词库（wubi86 WHERE length(value)=1，取 4 级全码，无 4 级时取最长码）。
// 环境/计算机/诸葛亮/中华人民共和国 在词库里有词条，下面写的期望值就是它们真实的 key；
// 张三/五笔输入法 词库里没有，期望值由规则推出。一并用它们当回归锚点。
SettingsDictionary::Validation::WubiCharCodes RealWubiCharCodes()
{
    using WubiCharCodes = SettingsDictionary::Validation::WubiCharCodes;
    return WubiCharCodes{
        {"环", "ggiy"}, {"境", "fujq"}, // 环境 -> ggfu
        {"五", "gghg"}, {"笔", "ttfn"}, {"输", "lwgj"}, {"入", "tyi"},
        {"法", "ifcy"}, {"计", "yfh"},  {"算", "thaj"}, {"机", "smn"}, // 计算机 -> ytsm
        {"中", "khk"},  {"华", "wxfj"}, {"人", "wwww"}, {"民", "nav"},
        {"共", "awu"},  {"和", "tkg"},  {"国", "lgyi"}, // 中华人民共和国 -> kwwl
        {"张", "xtay"}, {"三", "dggg"},                 // 张三 -> xtdg
        {"诸", "yftj"}, {"葛", "ajqn"}, {"亮", "ypmb"}, // 诸葛亮 -> yayp
        {"节", "abj"},  {"式", "aa"},
    };
}

std::string Compose(const std::string &word)
{
    return SettingsDictionary::Validation::ComposeWubiPhraseCode(word, RealWubiCharCodes());
}

// 指向一个空目录，让每条分支都在写库之前就返回。
//
// 必须同时写两处环境变量，否则会静默污染用户真实词库：
//   - server 的 get_ime_data_path() 走 GetEnvironmentVariableW，读 Win32 环境块；
//   - 引擎的 data_file_path()（default_user_db_path 用它）走 _wdupenv_s，读 CRT 副本。
// 只调 SetEnvironmentVariableW 的话前者生效、后者看不到，引擎侧仍指向真实数据目录，
// record_user_insert 就把测试数据写进了 %LOCALAPPDATA% 的真实词库。
// ime_paths 每次调用都重读、不缓存，所以改动不会漏给别的用例。
class ScopedDataDir
{
  public:
    explicit ScopedDataDir(const std::filesystem::path &path)
    {
        wchar_t buffer[32768];
        const DWORD length = GetEnvironmentVariableW(kName, buffer, 32768);
        had_previous_ = length != 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
        previous_.assign(buffer, length);

        const std::wstring value = path.wstring();
        SetEnvironmentVariableW(kName, value.c_str());
        _wputenv_s(kName, value.c_str());
    }
    ~ScopedDataDir()
    {
        SetEnvironmentVariableW(kName, had_previous_ ? previous_.c_str() : nullptr);
        _wputenv_s(kName, had_previous_ ? previous_.c_str() : L"");
    }

    ScopedDataDir(const ScopedDataDir &) = delete;
    ScopedDataDir &operator=(const ScopedDataDir &) = delete;

  private:
    static constexpr const wchar_t *kName = L"METASEQUOIA_IME_DATA_DIR";
    std::wstring previous_;
    bool had_previous_ = false;
};

// 临时数据目录，析构时整棵删掉。PID 后缀不是洁癖：目录开场会 remove_all，固定名在
// 并行 ctest 或多个工作树同时跑时会互相删掉——同样的理由见 test_caret_prefix_input_session.cpp:27。
class ScopedTempDir
{
  public:
    explicit ScopedTempDir(const wchar_t *name)
        : path_(test::TempRoot() / (std::wstring(name) + L"-" + std::to_wstring(GetCurrentProcessId())))
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
        std::filesystem::create_directories(path_, error);
    }
    ~ScopedTempDir()
    {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }
    ScopedTempDir(const ScopedTempDir &) = delete;
    ScopedTempDir &operator=(const ScopedTempDir &) = delete;

    const std::filesystem::path &path() const
    {
        return path_;
    }

  private:
    std::filesystem::path path_;
};

// 设置页的用户词库导出只读用户词，写法记录不进导出的文本。
TEST_CASE(DictionaryExportLeavesOutTraditionalVariantChoices)
{
    const ScopedTempDir dir(L"msime-variant-choice-settings-export");
    const ScopedDataDir scoped(dir.path());
    const std::string user = test::Utf8(dir.path() / L"msime_user.db");
    REQUIRE(user_dictionary::record_upsert(user, user_dictionary::DictionaryKind::Pinyin, "tai'wan", "台湾", 500));
    REQUIRE(user_dictionary::remember_traditional_variant(user, "tai'wan", "台湾", "台灣"));

    const auto exported = SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "export"}});
    user_dictionary::close_default_user_database();
    REQUIRE(exported.at("ok").as_bool());
    REQUIRE_EQ(std::string(exported.at("content").as_string()), std::string("台湾\ttai'wan\t500\n"));
}

// 端到端导入用的数据目录：一个只含 wubi86 表的 msime.db，种子单字码与上面
// RealWubiCharCodes 一致。
class ScopedWubiDataDir
{
  public:
    ScopedWubiDataDir() : dir_(L"msime-hans-wubi-import-test-中文目录")
    {
        sqlite3 *db = nullptr;
        REQUIRE_EQ(sqlite3_open(test::Utf8(dir_.path() / L"msime.db").c_str(), &db), SQLITE_OK);
        REQUIRE_EQ(sqlite3_exec(db,
                                "CREATE TABLE wubi86(key TEXT NOT NULL, value TEXT NOT NULL,"
                                "weight INTEGER NOT NULL DEFAULT 0, UNIQUE(key,value))",
                                nullptr, nullptr, nullptr),
                   SQLITE_OK);
        for (const auto &entry : RealWubiCharCodes())
        {
            sqlite3_stmt *stmt = nullptr;
            REQUIRE_EQ(
                sqlite3_prepare_v2(db, "INSERT INTO wubi86(key,value,weight) VALUES(?1,?2,10)", -1, &stmt, nullptr),
                SQLITE_OK);
            REQUIRE_EQ(sqlite3_bind_text(stmt, 1, entry.second.c_str(), -1, SQLITE_TRANSIENT), SQLITE_OK);
            REQUIRE_EQ(sqlite3_bind_text(stmt, 2, entry.first.c_str(), -1, SQLITE_TRANSIENT), SQLITE_OK);
            REQUIRE_EQ(sqlite3_step(stmt), SQLITE_DONE);
            sqlite3_finalize(stmt);
        }
        sqlite3_close(db);
    }
    ScopedWubiDataDir(const ScopedWubiDataDir &) = delete;
    ScopedWubiDataDir &operator=(const ScopedWubiDataDir &) = delete;

    const std::filesystem::path &path() const
    {
        return dir_.path();
    }

  private:
    ScopedTempDir dir_;
};
} // namespace

TEST_CASE(QuanpinImportAndQueryKeepExplicitSyllableBoundaries)
{
    const ScopedTempDir dir(L"msime-quanpin-syllable-boundaries-中文目录");
    const ScopedDataDir scoped(dir.path());
    sqlite3 *raw = nullptr;
    const int opened = sqlite3_open(test::Utf8(dir.path() / L"msime.db").c_str(), &raw);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    REQUIRE_EQ(opened, SQLITE_OK);

    struct Entry
    {
        const char *code;
        const char *key;
        const char *word;
    };
    const Entry entries[] = {
        {"gong an", "gong'an", "公安"},
        {"gong an ji guan", "gong'an'ji'guan", "公安机关"},
        {"gong gong an quan", "gong'gong'an'quan", "公共安全"},
        {"xi an", "xi'an", "西安"},
    };
    std::string content;
    for (const auto &entry : entries)
    {
        const std::string table = quanpin::build_table_name(quanpin::split_segments(entry.key));
        const std::string sql = "CREATE TABLE IF NOT EXISTS \"" + table +
                                "\"(key TEXT NOT NULL,jp TEXT NOT NULL,value TEXT NOT NULL,"
                                "weight INTEGER NOT NULL,UNIQUE(key,value))";
        REQUIRE_EQ(sqlite3_exec(db.get(), sql.c_str(), nullptr, nullptr, nullptr), SQLITE_OK);
        content += std::string(entry.word) + '\t' + entry.code + "\t42\n";
    }

    const auto imported =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "import"}, {"content", content}});
    user_dictionary::close_default_user_database();
    REQUIRE(imported.at("ok").as_bool());
    REQUIRE_EQ(std::string(imported.at("message").as_string()), std::string("成功导入 4 条"));

    for (const auto &entry : entries)
    {
        for (const char *code : {entry.code, entry.key})
        {
            const auto response =
                SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "query"}, {"code", code}});
            REQUIRE(response.at("ok").as_bool());
            const auto &rows = response.at("rows").as_array();
            REQUIRE_EQ(rows.size(), size_t{1});
            const auto &row = rows.front().as_object();
            REQUIRE_EQ(std::string(row.at("code").as_string()), std::string(entry.key));
            REQUIRE_EQ(std::string(row.at("word").as_string()), std::string(entry.word));
            // 整份文件只有一种权重（42），分不出高低，按导入规则记最低档。
            REQUIRE_EQ(row.at("weight").as_int64(), SettingsDictionary::Validation::kMinImportWeight);
        }
    }

    const auto listed =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "query"}, {"scope", "user"}});
    REQUIRE(listed.at("ok").as_bool());
    REQUIRE_EQ(listed.at("rows").as_array().size(), std::size(entries));

    const auto exported = SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "export"}});
    user_dictionary::close_default_user_database();
    REQUIRE(exported.at("ok").as_bool());
    std::string expected;
    for (const auto &entry : entries)
        expected += std::string(entry.word) + '\t' + entry.key + '\t' +
                    std::to_string(SettingsDictionary::Validation::kMinImportWeight) + '\n';
    REQUIRE_EQ(std::string(exported.at("content").as_string()), expected);
}

// 词库页的默认视图：只列用户新增或亲手改过权重的条目，最近修改在前，删掉的不再出现。
TEST_CASE(UserDictionaryViewListsOnlyTheUsersOwnEntries)
{
    const ScopedTempDir dir(L"msime-user-dictionary-view");
    const ScopedDataDir scoped(dir.path());
    const std::string journal = user_dictionary::default_user_db_path();

    // 还没有用户词库：查询成功，列表为空。
    const auto before =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "query"}, {"scope", "user"}});
    REQUIRE(before.at("ok").as_bool());
    REQUIRE(before.at("rows").as_array().empty());

    REQUIRE(user_dictionary::record_user_insert(journal, user_dictionary::DictionaryKind::Pinyin, "ce'shi'ci", "测试词",
                                                10, ""));
    // 同一秒写入的两行只会按 key 排序，把第一行挪到过去，排序才有确定答案。
    {
        sqlite3 *raw = nullptr;
        REQUIRE_EQ(sqlite3_open(journal.c_str(), &raw), SQLITE_OK);
        const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
        REQUIRE_EQ(
            sqlite3_exec(db.get(), "UPDATE user_dictionary_operations SET updated_at=100", nullptr, nullptr, nullptr),
            SQLITE_OK);
    }
    REQUIRE(user_dictionary::record_weight_edit(journal, user_dictionary::DictionaryKind::Pinyin, "ni'hao", "你好", 20,
                                                ""));
    // 自动调频写进来的行两个标记都是 0，那不是用户编辑。
    REQUIRE(
        user_dictionary::record_upsert(journal, user_dictionary::DictionaryKind::Pinyin, "shi'jie", "世界", 30, ""));
    user_dictionary::close_default_user_database();

    const auto listed =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "query"}, {"scope", "user"}});
    REQUIRE(listed.at("ok").as_bool());
    const auto &rows = listed.at("rows").as_array();
    REQUIRE_EQ(rows.size(), size_t{2});
    REQUIRE_EQ(std::string(rows[0].as_object().at("code").as_string()), std::string("ni'hao"));
    REQUIRE_EQ(std::string(rows[1].as_object().at("word").as_string()), std::string("测试词"));

    REQUIRE(user_dictionary::record_delete(journal, user_dictionary::DictionaryKind::Pinyin, "ce'shi'ci", "测试词"));
    user_dictionary::close_default_user_database();
    const auto after =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "query"}, {"scope", "user"}});
    REQUIRE_EQ(after.at("rows").as_array().size(), size_t{1});
}

namespace
{
int CountRows(sqlite3 *db, const std::string &sql)
{
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
    {
        sqlite3_finalize(stmt);
        return -1;
    }
    const int count = sqlite3_step(stmt) == SQLITE_ROW ? sqlite3_column_int(stmt, 0) : -1;
    sqlite3_finalize(stmt);
    return count;
}

std::string Message(const boost::json::object &response)
{
    return std::string(response.at("message").as_string());
}

std::vector<std::string> LatinRows(const char *code)
{
    const auto response =
        SettingsDictionary::HandleRequest({{"dictionary", "latin"}, {"action", "query"}, {"code", code}});
    REQUIRE(response.at("ok").as_bool());
    std::vector<std::string> rows;
    for (const auto &row : response.at("rows").as_array())
        rows.push_back(std::string(row.as_object().at("word").as_string()) + "|" +
                       std::string(row.as_object().at("code").as_string()));
    return rows;
}
} // namespace

// 字母词（T恤、卡拉OK）：拼音页导入时含英文字母的词分流成字母词，不再硬塞进拼音表；字母词页能增删改查、
// 导出；内置的只读；词库是还没有 latin_words 的旧版本时照样能加（设置页补建表）。
TEST_CASE(LatinWordsAreImportedRoutedAndManagedInSettings)
{
    const ScopedTempDir dir(L"msime-latin-words-settings");
    const ScopedDataDir scoped(dir.path());
    sqlite3 *raw = nullptr;
    const int opened = sqlite3_open(test::Utf8(dir.path() / L"msime.db").c_str(), &raw);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    REQUIRE_EQ(opened, SQLITE_OK);
    REQUIRE_EQ(sqlite3_exec(db.get(),
                            "CREATE TABLE tbl_2_t(key TEXT NOT NULL,jp TEXT NOT NULL,value TEXT NOT NULL,"
                            "weight INTEGER NOT NULL,UNIQUE(key,value))",
                            nullptr, nullptr, nullptr),
               SQLITE_OK);

    // 第 4 行是以前硬塞进拼音表的写法，现在要被拒：T 对不上 te。
    const std::string content = "特许\tte xu\t5\n"
                                "T恤\tT xu\t9\n"
                                "卡拉OK\tkǎ'lā'OK\n"
                                "T恤\tte'xu\n";
    const auto imported =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "import"}, {"content", content}});
    user_dictionary::close_default_user_database();
    REQUIRE(imported.at("ok").as_bool());
    REQUIRE(Message(imported).rfind("成功导入 3 条，失败 1 条。第 4 行：", 0) == 0);
    REQUIRE_EQ(CountRows(db.get(), "SELECT count(*) FROM tbl_2_t WHERE value='特许'"), 1);
    REQUIRE_EQ(CountRows(db.get(), "SELECT count(*) FROM tbl_2_t WHERE value='T恤'"), 0);
    REQUIRE_EQ(LatinRows("txu"), std::vector<std::string>{"T恤|t'xu"});
    REQUIRE_EQ(LatinRows("kala"), std::vector<std::string>{"卡拉OK|ka'la'o'k"});

    // 字母词页新增；拼音页新增含字母的词也按字母词加。
    const auto create = [](const char *dictionary, const char *word, const char *code) {
        return SettingsDictionary::HandleRequest(
            {{"dictionary", dictionary}, {"action", "create"}, {"word", word}, {"code", code}, {"weight", 20}});
    };
    REQUIRE(create("latin", "X光", "x guang").at("ok").as_bool());
    REQUIRE_EQ(Message(create("latin", "X光", "X'guang")), std::string("词条已经存在"));
    REQUIRE(create("quanpin", "B超", "b chao").at("ok").as_bool());
    REQUIRE_EQ(LatinRows("bchao"), std::vector<std::string>{"B超|b'chao"});
    REQUIRE_EQ(CountRows(db.get(), "SELECT count(*) FROM sqlite_master WHERE name LIKE 'tbl_2_b'"), 0);
    REQUIRE(!create("latin", "X光3", "x guang 3").at("ok").as_bool());

    // 改名、改权重；内置的（只在 latin_words、不在日志里）不能改删。
    const auto update = SettingsDictionary::HandleRequest({{"dictionary", "latin"},
                                                           {"action", "update"},
                                                           {"oldCode", "x'guang"},
                                                           {"oldWord", "X光"},
                                                           {"word", "X线"},
                                                           {"code", "x xian"},
                                                           {"weight", 30}});
    REQUIRE(update.at("ok").as_bool());
    REQUIRE(LatinRows("xguang").empty());
    REQUIRE_EQ(LatinRows("xxian"), std::vector<std::string>{"X线|x'xian"});
    REQUIRE_EQ(sqlite3_exec(db.get(),
                            "INSERT INTO latin_words(key,value,weight,exact_only) VALUES('a''a''zhi','AA制',7,0)",
                            nullptr, nullptr, nullptr),
               SQLITE_OK);
    const auto remove_builtin = SettingsDictionary::HandleRequest(
        {{"dictionary", "latin"}, {"action", "delete"}, {"oldCode", "a'a'zhi"}, {"oldWord", "AA制"}});
    REQUIRE(!remove_builtin.at("ok").as_bool());
    REQUIRE_EQ(LatinRows("aazhi"), std::vector<std::string>{"AA制|a'a'zhi"});

    const auto exported = SettingsDictionary::HandleRequest({{"dictionary", "latin"}, {"action", "export"}});
    REQUIRE(exported.at("ok").as_bool());
    const std::string text(exported.at("content").as_string());
    // 导入时的权重按文件内名次换算：那份文件的权重是 {5, 9}，T恤 的 9 最大记 1000；
    // 卡拉OK 没写权重记 10。之后手动新增、修改的照原值。
    REQUIRE(text.find("T恤\tt'xu\t1000\n") != std::string::npos);
    REQUIRE(text.find("卡拉OK\tka'la'o'k\t10\n") != std::string::npos);
    REQUIRE(text.find("B超\tb'chao\t20\n") != std::string::npos);
    REQUIRE(text.find("X线\tx'xian\t30\n") != std::string::npos);
    REQUIRE(text.find("AA制") == std::string::npos);

    const auto remove = SettingsDictionary::HandleRequest(
        {{"dictionary", "latin"}, {"action", "delete"}, {"oldCode", "x'xian"}, {"oldWord", "X线"}});
    REQUIRE(remove.at("ok").as_bool());
    REQUIRE(LatinRows("xxian").empty());
    REQUIRE_EQ(user_dictionary::user_latin_words(user_dictionary::default_user_db_path()).size(), size_t{3});

    // 字母词的默认视图：scope=user 不看编码，直接列用户加过的整张表。
    const auto user_view =
        SettingsDictionary::HandleRequest({{"dictionary", "latin"}, {"action", "query"}, {"scope", "user"}});
    REQUIRE(user_view.at("ok").as_bool());
    REQUIRE_EQ(user_view.at("rows").as_array().size(), size_t{3});

    // 导出的文件原样导回来：全都已存在。
    const auto again =
        SettingsDictionary::HandleRequest({{"dictionary", "latin"}, {"action", "import"}, {"content", text}});
    REQUIRE_EQ(Message(again), std::string("成功导入 1 条，跳过 3 条（已存在）"));
    user_dictionary::close_default_user_database();
}

TEST_CASE(WubiPhraseCodeTakesTwoLettersFromEachOfTwoCharWords)
{
    // 2 字词：首字前 2 位 + 次字前 2 位
    REQUIRE_EQ(Compose("环境"), std::string("ggfu"));
    REQUIRE_EQ(Compose("张三"), std::string("xtdg"));
}

TEST_CASE(WubiPhraseCodeTakesOneOneThenTwoForThreeCharWords)
{
    // 3 字词：首字 1 位 + 次字 1 位 + 末字前 2 位
    REQUIRE_EQ(Compose("计算机"), std::string("ytsm"));
    REQUIRE_EQ(Compose("诸葛亮"), std::string("yayp"));
}

TEST_CASE(WubiPhraseCodeTakesTheLastCharNotTheFourthForLongWords)
{
    // 4 字以上：首、次、三、末各 1 位。末字是「最后一个字」而非第 4 个字——
    // 中华人民共和国里 民/共/和 都不参与取码，用的是末尾的 国。
    REQUIRE_EQ(Compose("五笔输入法"), std::string("gtli"));
    REQUIRE_EQ(Compose("中华人民共和国"), std::string("kwwl"));
    // 实现若误取第 4 个字（民）会得到 kwwn，与 kwwl 不同，这条断言能区分。
}

TEST_CASE(WubiPhraseCodeKeepsSingleCharAtItsNaturalLength)
{
    // 单字保持自然码长且不补 z：wubi86 里「节」存的就是 abj，补成 abjz 会造出重复词条。
    REQUIRE_EQ(Compose("节"), std::string("abj"));
    REQUIRE_EQ(Compose("式"), std::string("aa"));
    REQUIRE_EQ(Compose("国"), std::string("lgyi"));
}

TEST_CASE(WubiPhraseCodeFailsWhenAnyCharacterHasNoCode)
{
    // 「观」在出厂 wubi86 里其实有码（cmqn），这里用它是因为本用例构造的码表里没放它——
    // 纯函数只认传进来的表，不查库。
    REQUIRE(!Compose("环").empty());
    REQUIRE(Compose("环观").empty());
    REQUIRE(Compose("观").empty());
    REQUIRE(Compose("").empty());
    REQUIRE(Compose("节观").empty()); // 首字有码也不放过
}

TEST_CASE(WubiPhraseCodeRejectsCharsWhoseCodeIsShorterThanTheRuleNeeds)
{
    // 取码规则要求每一位都取到指定字母数。某个字只有 1 位码时，硬拼会得到一个短一位的
    // key——它能查得到、能上屏，但永远凑不满 has_complete_code() 的 4 位，静默写进
    // wubi86 就是一条永远选不中的垃圾词条。所以这一步必须失败而不是凑合。
    SettingsDictionary::Validation::WubiCharCodes short_codes{{"甲", "g"}, {"乙", "aaaa"}};
    const auto compose = [&short_codes](const std::string &word) {
        return SettingsDictionary::Validation::ComposeWubiPhraseCode(word, short_codes);
    };

    REQUIRE(compose("甲乙").empty()); // 甲 只 1 位，取 2 位取不满
    REQUIRE(compose("甲甲").empty());
    REQUIRE_EQ(compose("乙乙"), std::string("aaaa")); // 两个都是 4 位码，取 2+2 正常
    // 4 字以上每位只取 1 位，所以 1 位码够用——这条守卫不该误伤长词。
    REQUIRE_EQ(compose("甲甲乙乙"), std::string("ggaa"));

    // 单字走 npos「全取」分支，不设长度下限：1 位码原样出码。
    REQUIRE_EQ(compose("甲"), std::string("g"));
}

TEST_CASE(WubiImportDefaultWeightSitsOnTheWubiScaleNotThePinyinScale)
{
    // 出厂词库实测：拼音 2 字词 p50=2805/max=9931703，五笔 2 字词 p50=10/max=110。
    // 同一个 10000 落在拼音 p50~p60 合理区间，搬到五笔就是全库 max 的 91 倍。
    REQUIRE_EQ(SettingsDictionary::Validation::kDefaultPinyinImportWeight, 10000);
    REQUIRE_EQ(SettingsDictionary::Validation::kDefaultWubiImportWeight, 30);

    std::string word;
    std::string code;
    std::string message;
    int weight = -1;
    // 不传 default_weight 时保持拼音缺省，拼音导入行为不变。
    REQUIRE(SettingsDictionary::Validation::ParseCodedImportLine("环境\tggfu", word, code, weight, message));
    REQUIRE_EQ(weight, 10000);
    // 五笔导入显式传自己的刻度。
    REQUIRE(SettingsDictionary::Validation::ParseCodedImportLine(
        "环境\tggfu", word, code, weight, message, SettingsDictionary::Validation::kDefaultWubiImportWeight));
    REQUIRE_EQ(weight, 30);
    // 文件里显式给了权重时不改写。
    REQUIRE(SettingsDictionary::Validation::ParseCodedImportLine(
        "环境\tggfu\t55", word, code, weight, message, SettingsDictionary::Validation::kDefaultWubiImportWeight));
    REQUIRE_EQ(weight, 55);
}

TEST_CASE(HansImportIsRoutedByTheTargetDictionary)
{
    const ScopedTempDir dir(L"msime-empty-hans-import");
    const ScopedDataDir scoped(dir.path());

    const auto response_for = [](const char *dictionary) {
        return SettingsDictionary::HandleRequest(
            {{"dictionary", dictionary}, {"action", "importHans"}, {"content", "环境"}});
    };
    const auto message_of = [](const boost::json::object &response) {
        return std::string(response.at("message").as_string());
    };

    // 英文与快捷短语词库收不了纯汉字。改动前这两种请求会一路落到拼音分支，
    // 把汉字写进拼音表；必须明确报错，不能静默成功。
    for (const char *dictionary : {"english", "quick"})
    {
        const auto response = response_for(dictionary);
        REQUIRE(!response.at("ok").as_bool());
        REQUIRE_EQ(message_of(response), std::string("该词库不支持纯汉字导入"));
    }

    // 五笔走 wubi86 单字码组合、拼音走注音引擎，两条分支的报错文案不同，
    // 正好能证明请求没有落到对方那条路径上。空数据目录下两条都开不了库。
    const auto wubi = response_for("wubi");
    REQUIRE(!wubi.at("ok").as_bool());
    REQUIRE_EQ(message_of(wubi).rfind("打开五笔词库失败", 0), static_cast<size_t>(0));

    const auto quanpin = response_for("quanpin");
    REQUIRE(!quanpin.at("ok").as_bool());
    REQUIRE(message_of(quanpin).rfind("打开五笔词库失败", 0) != 0);
    REQUIRE(message_of(quanpin) != "该词库不支持纯汉字导入");
}

TEST_CASE(HansImportIntoWubiWritesDerivedCodesAtTheWubiWeight)
{
    ScopedWubiDataDir data;
    const ScopedDataDir scoped(data.path());

    // 第 4 行不是纯汉字，第 5 行的「观园」在种子码表里没有编码。两者都应被计为
    // 失败并带行号，且不中断整批——前 3 行必须照常落库。
    const std::string content = "环境\n计算机\n诸葛亮\nabc\n观园\n";
    const auto response =
        SettingsDictionary::HandleRequest({{"dictionary", "wubi"}, {"action", "importHans"}, {"content", content}});
    REQUIRE(response.at("ok").as_bool());
    const std::string message = std::string(response.at("message").as_string());
    REQUIRE(message.find("成功导入 3 条") != std::string::npos);
    REQUIRE(message.find("失败 2 条") != std::string::npos);
    REQUIRE(message.find("第 4 行") != std::string::npos);
    REQUIRE(message.find("第 5 行") != std::string::npos);

    // 落库的码由规则推出，权重取五笔刻度的 30，而不是拼音的 10000。
    sqlite3 *db = nullptr;
    REQUIRE_EQ(sqlite3_open(test::Utf8(data.path() / L"msime.db").c_str(), &db), SQLITE_OK);
    struct Expect
    {
        const char *code;
        const char *word;
    };
    const Expect expected[] = {{"ggfu", "环境"}, {"ytsm", "计算机"}, {"yayp", "诸葛亮"}};
    for (const auto &row : expected)
    {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE_EQ(sqlite3_prepare_v2(db, "SELECT weight FROM wubi86 WHERE key=?1 AND value=?2", -1, &stmt, nullptr),
                   SQLITE_OK);
        REQUIRE_EQ(sqlite3_bind_text(stmt, 1, row.code, -1, SQLITE_TRANSIENT), SQLITE_OK);
        REQUIRE_EQ(sqlite3_bind_text(stmt, 2, row.word, -1, SQLITE_TRANSIENT), SQLITE_OK);
        REQUIRE_EQ(sqlite3_step(stmt), SQLITE_ROW);
        REQUIRE_EQ(sqlite3_column_int(stmt, 0), 30);
        sqlite3_finalize(stmt);
    }
    sqlite3_close(db);

    // record_user_insert 必须落到用户词库，「导出五笔用户词库」才收得回这些词条。
    sqlite3 *user_db = nullptr;
    REQUIRE_EQ(sqlite3_open(user_dictionary::default_user_db_path().c_str(), &user_db), SQLITE_OK);
    sqlite3_stmt *count = nullptr;
    REQUIRE_EQ(sqlite3_prepare_v2(user_db,
                                  "SELECT COUNT(*) FROM user_dictionary_operations "
                                  "WHERE dictionary='wubi' AND operation='upsert' AND user_inserted=1",
                                  -1, &count, nullptr),
               SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(count), SQLITE_ROW);
    REQUIRE_EQ(sqlite3_column_int(count, 0), 3);
    sqlite3_finalize(count);
    sqlite3_close(user_db);

    // 再导一次应全部判为已存在，不产生重复行。注意 ok 仍为 false：这批里 2 行失败，
    // 而 SummarizeImport 的 ok 定义是 inserted>0 || (failed==0 && skipped>0)，与改动前
    // 拼音路径完全一致——有失败就报失败，不因为「有跳过」而算成功。
    const auto again =
        SettingsDictionary::HandleRequest({{"dictionary", "wubi"}, {"action", "importHans"}, {"content", content}});
    REQUIRE_EQ(again.at("ok").as_bool(), false);
    const std::string again_message = std::string(again.at("message").as_string());
    REQUIRE(again_message.find("跳过 3 条（已存在）") != std::string::npos);
}

TEST_CASE(HansImportIntoWubiIgnoresUserCharCodesAndAcceptsExtensionHan)
{
    ScopedWubiDataDir data;
    const ScopedDataDir scoped(data.path());

    const auto create = [](const char *code, const char *word) {
        const auto response = SettingsDictionary::HandleRequest(
            {{"dictionary", "wubi"}, {"action", "create"}, {"code", code}, {"word", word}, {"weight", 10}});
        REQUIRE(response.at("ok").as_bool());
    };
    // 用户给「张」自造的 aaaa 字典序在出厂 xtay 前面。它不能参与取码，否则张三会变成 aadg。
    create("aaaa", "张");
    // 「䶮」(U+4DAE, 扩展 A) 出厂码表里没有，用户补的码是它唯一的来源，应当兜底用上。
    create("dxyb", "\xE4\xB6\xAE");

    const std::string content = "张三\n\xE4\xB6\xAE张\n";
    const auto response =
        SettingsDictionary::HandleRequest({{"dictionary", "wubi"}, {"action", "importHans"}, {"content", content}});
    REQUIRE(response.at("ok").as_bool());
    REQUIRE(std::string(response.at("message").as_string()).find("成功导入 2 条") != std::string::npos);

    sqlite3 *db = nullptr;
    REQUIRE_EQ(sqlite3_open(test::Utf8(data.path() / L"msime.db").c_str(), &db), SQLITE_OK);
    const auto code_of = [db](const char *word) {
        sqlite3_stmt *stmt = nullptr;
        REQUIRE_EQ(sqlite3_prepare_v2(db, "SELECT key FROM wubi86 WHERE value=?1", -1, &stmt, nullptr), SQLITE_OK);
        REQUIRE_EQ(sqlite3_bind_text(stmt, 1, word, -1, SQLITE_TRANSIENT), SQLITE_OK);
        REQUIRE_EQ(sqlite3_step(stmt), SQLITE_ROW);
        std::string code(reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0)));
        sqlite3_finalize(stmt);
        return code;
    };
    REQUIRE_EQ(code_of("张三"), std::string("xtdg"));
    REQUIRE_EQ(code_of("\xE4\xB6\xAE张"), std::string("dxxt"));
    sqlite3_close(db);
}

namespace
{
class ScopedQuickPhraseDataDir
{
  public:
    ScopedQuickPhraseDataDir() : dir_(L"msime-quick-phrase-test"), scoped_(dir_.path()), db_(nullptr, sqlite3_close)
    {
        sqlite3 *db = nullptr;
        const int result = sqlite3_open(test::Utf8(dir_.path() / L"msime.db").c_str(), &db);
        db_.reset(db);
        REQUIRE_EQ(result, SQLITE_OK);
        exec("CREATE TABLE quick_parases(key TEXT NOT NULL, value TEXT NOT NULL,"
             "weight INTEGER NOT NULL DEFAULT 0, UNIQUE(key,value));"
             "INSERT INTO quick_parases VALUES('abc','测试短语',10),('abc','另一短语',20)");
    }
    ~ScopedQuickPhraseDataDir()
    {
        user_dictionary::close_default_user_database();
    }

    void exec(const char *sql)
    {
        REQUIRE_EQ(sqlite3_exec(db_.get(), sql, nullptr, nullptr, nullptr), SQLITE_OK);
    }

    boost::json::value rows() const
    {
        const auto response = SettingsDictionary::HandleRequest({{"dictionary", "quick"}, {"action", "query"}});
        REQUIRE(response.at("ok").as_bool());
        return response.at("rows");
    }

  private:
    ScopedTempDir dir_;
    ScopedDataDir scoped_;
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db_;
};
} // namespace

TEST_CASE(QuickPhraseDuplicateCreateReportsExistingPhrase)
{
    ScopedQuickPhraseDataDir data;
    const auto before = data.rows();
    const auto response = SettingsDictionary::HandleRequest(
        {{"dictionary", "quick"}, {"action", "create"}, {"code", "ABC"}, {"word", "测试短语"}, {"weight", 99}});

    REQUIRE(!response.at("ok").as_bool());
    REQUIRE_EQ(std::string(response.at("message").as_string()), std::string("相同编码和内容的快捷短语已存在"));
    REQUIRE_EQ(data.rows(), before);
    REQUIRE(!std::filesystem::exists(std::filesystem::u8path(user_dictionary::default_user_db_path())));
}

TEST_CASE(QuickPhraseDuplicateUpdatePreservesBothPhrases)
{
    ScopedQuickPhraseDataDir data;
    const auto before = data.rows();
    const auto response = SettingsDictionary::HandleRequest({{"dictionary", "quick"},
                                                             {"action", "update"},
                                                             {"code", "abc"},
                                                             {"word", "测试短语"},
                                                             {"weight", 99},
                                                             {"oldCode", "abc"},
                                                             {"oldWord", "另一短语"}});

    REQUIRE(!response.at("ok").as_bool());
    REQUIRE_EQ(std::string(response.at("message").as_string()), std::string("相同编码和内容的快捷短语已存在"));
    REQUIRE_EQ(data.rows(), before);
    REQUIRE(!std::filesystem::exists(std::filesystem::u8path(user_dictionary::default_user_db_path())));
}

TEST_CASE(QuickPhraseAllowsSharedCodesAndWeightUpdates)
{
    ScopedQuickPhraseDataDir data;
    for (const auto &request : {
             boost::json::object{{"dictionary", "quick"}, {"action", "create"}, {"code", "abc"}, {"word", "新短语"}},
             boost::json::object{{"dictionary", "quick"}, {"action", "create"}, {"code", "def"}, {"word", "测试短语"}},
             boost::json::object{{"dictionary", "quick"},
                                 {"action", "update"},
                                 {"code", "abc"},
                                 {"word", "测试短语"},
                                 {"weight", 99},
                                 {"oldCode", "abc"},
                                 {"oldWord", "测试短语"}},
         })
    {
        REQUIRE(SettingsDictionary::HandleRequest(request).at("ok").as_bool());
    }
    const auto rows = data.rows().as_array();
    REQUIRE_EQ(rows.size(), static_cast<size_t>(4));
    REQUIRE_EQ(std::string(rows.front().as_object().at("word").as_string()), std::string("测试短语"));
    REQUIRE_EQ(rows.front().as_object().at("weight").as_int64(), 99);
}

// 设置页搜索框的「精确匹配」只列编码完全相同的短语；默认仍按前缀查，留空两种方式都列出全部。
TEST_CASE(QuickPhraseQueryMatchesExactCodeOrPrefix)
{
    ScopedQuickPhraseDataDir data;
    data.exec("INSERT INTO quick_parases VALUES('hw','红外',10),('hwbb','和我比比',10),('hwbf','毫无办法',10)");
    const auto query = [](boost::json::object request) {
        request["dictionary"] = "quick";
        request["action"] = "query";
        const auto response = SettingsDictionary::HandleRequest(request);
        REQUIRE(response.at("ok").as_bool());
        std::vector<std::string> codes;
        for (const auto &row : response.at("rows").as_array())
            codes.emplace_back(row.as_object().at("code").as_string());
        return codes;
    };

    REQUIRE_EQ(query({{"code", "hw"}}).size(), size_t{3});
    REQUIRE_EQ(query({{"code", "hw"}, {"match", "prefix"}}).size(), size_t{3});
    REQUIRE_EQ(query({{"code", "HW"}, {"match", "exact"}}), std::vector<std::string>{"hw"});
    REQUIRE(query({{"code", "h"}, {"match", "exact"}}).empty());
    REQUIRE_EQ(query({{"code", ""}, {"match", "exact"}}).size(), size_t{5});
}

TEST_CASE(QuickPhraseOtherConstraintsKeepTheirErrorDetails)
{
    ScopedQuickPhraseDataDir data;
    data.exec("CREATE TRIGGER reject_quick_phrase BEFORE INSERT ON quick_parases "
              "BEGIN SELECT RAISE(ABORT, 'test rejection'); END");
    const auto before = data.rows();
    const auto response = SettingsDictionary::HandleRequest(
        {{"dictionary", "quick"}, {"action", "create"}, {"code", "abc"}, {"word", "新短语"}});

    REQUIRE(!response.at("ok").as_bool());
    REQUIRE_EQ(std::string(response.at("message").as_string()), std::string("新增失败：test rejection"));
    REQUIRE_EQ(data.rows(), before);
}

// 批量删除没有「部分成功等于失败」这回事：删掉的条目要留下，删不掉的要说清楚是哪一条、
// 为什么没删掉，否则用户点完只看到一句「删除失败」，还得自己一条条找。
TEST_CASE(QuickPhraseBatchDeleteKeepsDeletionsAndReportsTheRest)
{
    ScopedQuickPhraseDataDir data;
    const auto response =
        SettingsDictionary::HandleRequest({{"dictionary", "quick"},
                                           {"action", "deleteMany"},
                                           {"entries", boost::json::array{{{"code", "abc"}, {"word", "测试短语"}},
                                                                          {{"code", "abc"}, {"word", "没有这条"}}}}});

    REQUIRE(response.at("ok").as_bool());
    // ok 只说「这一批处理完了」；有几条没删掉由 failed 单独回答，面板靠它决定提示的颜色。
    REQUIRE_EQ(response.at("failed").as_int64(), 1);
    REQUIRE_EQ(Message(response).rfind("已删除 1 条快捷短语，1 条未删除：", 0), size_t{0});
    const auto rows = data.rows().as_array();
    REQUIRE_EQ(rows.size(), size_t{1});
    REQUIRE_EQ(std::string(rows.front().as_object().at("word").as_string()), std::string("另一短语"));

    // 空列表和缺字段都不该走到删除路径上。
    const auto empty = SettingsDictionary::HandleRequest(
        {{"dictionary", "quick"}, {"action", "deleteMany"}, {"entries", boost::json::array()}});
    REQUIRE(!empty.at("ok").as_bool());
    REQUIRE_EQ(empty.at("failed").as_int64(), 0);
    REQUIRE_EQ(Message(empty), std::string("没有选中要删除的条目"));
    const auto missing = SettingsDictionary::HandleRequest({{"dictionary", "quick"}, {"action", "deleteMany"}});
    REQUIRE(!missing.at("ok").as_bool());
    REQUIRE_EQ(Message(missing), std::string("没有选中要删除的条目"));
    REQUIRE_EQ(data.rows().as_array().size(), size_t{1});
}

// 拼音用户词库页的批量删除：每条都按自己的键走一次普通删除，删完的从用户视图里消失。
TEST_CASE(PinyinBatchDeleteRemovesEverySelectedEntry)
{
    const ScopedTempDir dir(L"msime-batch-delete-quanpin");
    const ScopedDataDir scoped(dir.path());
    sqlite3 *raw = nullptr;
    REQUIRE_EQ(sqlite3_open(test::Utf8(dir.path() / L"msime.db").c_str(), &raw), SQLITE_OK);
    const std::unique_ptr<sqlite3, decltype(&sqlite3_close)> db(raw, sqlite3_close);
    REQUIRE_EQ(sqlite3_exec(db.get(),
                            "CREATE TABLE tbl_2_n(key TEXT NOT NULL,jp TEXT NOT NULL,value TEXT NOT NULL,"
                            "weight INTEGER NOT NULL,UNIQUE(key,value))",
                            nullptr, nullptr, nullptr),
               SQLITE_OK);

    struct Entry
    {
        const char *code;
        const char *key;
        const char *word;
    };
    const Entry entries[] = {{"ni hao", "ni'hao", "你好"}, {"ni men", "ni'men", "你们"}};
    for (const auto &entry : entries)
        REQUIRE(SettingsDictionary::HandleRequest({{"dictionary", "quanpin"},
                                                   {"action", "create"},
                                                   {"code", entry.code},
                                                   {"word", entry.word},
                                                   {"weight", 10}})
                    .at("ok")
                    .as_bool());
    user_dictionary::close_default_user_database();

    const auto listed =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "query"}, {"scope", "user"}});
    REQUIRE_EQ(listed.at("rows").as_array().size(), size_t{2});

    // 面板把用户视图里的 code 原样当删除键用，这里也从查询结果里取，而不是另写一份期望值：
    // 两边的形状一旦对不上（比如误把词面当编码），只有这条路径会红。
    boost::json::array selected;
    for (const auto &row : listed.at("rows").as_array())
    {
        const auto &item = row.as_object();
        selected.push_back({{"code", item.at("code")}, {"word", item.at("word")}});
    }
    const auto deleted =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "deleteMany"}, {"entries", selected}});
    REQUIRE(deleted.at("ok").as_bool());
    REQUIRE_EQ(deleted.at("failed").as_int64(), 0);
    REQUIRE_EQ(Message(deleted), std::string("已删除 2 条词条"));
    REQUIRE_EQ(CountRows(db.get(), "SELECT count(*) FROM tbl_2_n"), 0);

    user_dictionary::close_default_user_database();
    const auto after =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "query"}, {"scope", "user"}});
    REQUIRE(after.at("rows").as_array().empty());
}

// 一条都没删掉时不能报成功：设置页靠 ok 决定是刷新列表还是保留勾选，谎报成功会让用户
// 以为删掉了，勾选却指向已经不存在的行。
TEST_CASE(BatchDeleteFailsWhenNoEntryCouldBeRemoved)
{
    ScopedQuickPhraseDataDir data;
    const auto response =
        SettingsDictionary::HandleRequest({{"dictionary", "quick"},
                                           {"action", "deleteMany"},
                                           {"entries", boost::json::array{{{"code", "abc"}, {"word", "没有这条"}},
                                                                          {{"code", "abc"}, {"word", "也没有这条"}}}}});

    REQUIRE(!response.at("ok").as_bool());
    // 一条都没删掉时 failed 是全部条目数，ok=false 告诉面板别刷新、别清勾选。
    REQUIRE_EQ(response.at("failed").as_int64(), 2);
    // 消息带的是第一条失败原因，不是「已删除 0 条」这种看不出问题所在的说法。
    REQUIRE_EQ(Message(response).rfind("删除失败：", 0), size_t{0});
    REQUIRE_EQ(data.rows().as_array().size(), size_t{2});
}

// 快捷短语导入和其他词库一样要带 inserted/skipped/failed：设置页批量导入按这三个数汇总整批，
// 缺了就会把真的导进去的短语报成「共导入 0 条」，坏行也不算失败。
TEST_CASE(QuickPhraseImportReportsEntryCounts)
{
    ScopedQuickPhraseDataDir data;
    const auto response = SettingsDictionary::HandleRequest(
        {{"dictionary", "quick"}, {"action", "import"}, {"content", "xyz\t新短语甲\nuvw\t新短语乙\tbad\n"}});

    REQUIRE(response.at("ok").as_bool());
    REQUIRE_EQ(response.at("inserted").as_int64(), 1);
    REQUIRE_EQ(response.at("skipped").as_int64(), 0);
    REQUIRE_EQ(response.at("failed").as_int64(), 1);

    const auto empty =
        SettingsDictionary::HandleRequest({{"dictionary", "quick"}, {"action", "import"}, {"content", "\n\n"}});
    REQUIRE(!empty.at("ok").as_bool());
}

// 英文词库按「单词 + 显示内容」定位，批量删除的每一条都得带 display，否则后端一律拒绝。
TEST_CASE(EnglishBatchDeleteRemovesTheSelectedWords)
{
    const ScopedTempDir dir(L"msime-batch-delete-english");
    const ScopedDataDir scoped(dir.path());
    struct Row
    {
        const char *word;
        const char *display;
    };
    const Row rows[] = {{"hello", "哈喽"}, {"world", "世界"}};
    for (const auto &row : rows)
        REQUIRE(SettingsDictionary::HandleRequest({{"dictionary", "english"},
                                                   {"action", "create"},
                                                   {"word", row.word},
                                                   {"display", row.display},
                                                   {"weight", 10}})
                    .at("ok")
                    .as_bool());

    boost::json::array selected;
    for (const auto &row : rows)
        selected.push_back({{"word", row.word}, {"display", row.display}});
    const auto deleted =
        SettingsDictionary::HandleRequest({{"dictionary", "english"}, {"action", "deleteMany"}, {"entries", selected}});
    REQUIRE(deleted.at("ok").as_bool());
    REQUIRE_EQ(deleted.at("failed").as_int64(), 0);
    REQUIRE_EQ(Message(deleted), std::string("已删除 2 条词条"));

    for (const auto &row : rows)
    {
        const auto listed = SettingsDictionary::HandleRequest(
            {{"dictionary", "english"}, {"action", "query"}, {"word", std::string(row.word).substr(0, 1)}});
        REQUIRE(listed.at("ok").as_bool());
        REQUIRE(listed.at("rows").as_array().empty());
    }
}

namespace
{
using SqliteHandle = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;

SqliteHandle OpenSqlite(const std::filesystem::path &path)
{
    sqlite3 *raw = nullptr;
    const int result = sqlite3_open(test::Utf8(path).c_str(), &raw);
    SqliteHandle db(raw, sqlite3_close);
    REQUIRE_EQ(result, SQLITE_OK);
    sqlite3_busy_timeout(raw, 5000);
    return db;
}

void Exec(sqlite3 *db, const std::string &sql)
{
    REQUIRE_EQ(sqlite3_exec(db, sql.c_str(), nullptr, nullptr, nullptr), SQLITE_OK);
}

std::string Text(sqlite3 *db, const std::string &sql)
{
    sqlite3_stmt *stmt = nullptr;
    REQUIRE_EQ(sqlite3_prepare_v2(db, sql.c_str(), -1, &stmt, nullptr), SQLITE_OK);
    REQUIRE_EQ(sqlite3_step(stmt), SQLITE_ROW);
    const unsigned char *raw = sqlite3_column_text(stmt, 0);
    const std::string value = raw ? reinterpret_cast<const char *>(raw) : "";
    sqlite3_finalize(stmt);
    return value;
}

class HeldTransaction
{
  public:
    HeldTransaction(const std::filesystem::path &path, const std::string &begin) : db_(OpenSqlite(path))
    {
        Exec(db_.get(), begin);
    }
    ~HeldTransaction()
    {
        Release();
        if (releaser_.joinable())
            releaser_.join();
    }
    HeldTransaction(const HeldTransaction &) = delete;
    HeldTransaction &operator=(const HeldTransaction &) = delete;

    void Release()
    {
        if (sqlite3_get_autocommit(db_.get()) == 0)
            sqlite3_exec(db_.get(), "ROLLBACK", nullptr, nullptr, nullptr);
    }
    void ReleaseAfter(std::chrono::milliseconds delay)
    {
        releaser_ = std::thread([this, delay] {
            std::this_thread::sleep_for(delay);
            Release();
        });
    }

  private:
    SqliteHandle db_;
    std::thread releaser_;
};

constexpr const char *kWriteLock = "BEGIN IMMEDIATE";
// 回滚日志模式下只读事务让写方提交时拿不到排他锁，COMMIT 才失败。
constexpr const char *kReadLock = "BEGIN; SELECT count(*) FROM sqlite_master";

class ScopedDictionaries
{
  public:
    ScopedDictionaries() : dir_(L"msime-journal-consistency"), scoped_(dir_.path())
    {
        const auto main = OpenSqlite(dir_.path() / L"msime.db");
        Exec(main.get(), "CREATE TABLE tbl_2_n(key TEXT NOT NULL,jp TEXT NOT NULL,value TEXT NOT NULL,"
                         "weight INTEGER NOT NULL,UNIQUE(key,value));"
                         "CREATE TABLE wubi86(key TEXT NOT NULL,value TEXT NOT NULL,weight INTEGER NOT NULL DEFAULT 0,"
                         "UNIQUE(key,value));"
                         "INSERT INTO wubi86 VALUES('xtay','张',10),('dggg','三',10);"
                         "CREATE TABLE quick_parases(key TEXT NOT NULL,value TEXT NOT NULL,"
                         "weight INTEGER NOT NULL DEFAULT 0,UNIQUE(key,value))");
        const auto english = OpenSqlite(dir_.path() / L"english.db");
        Exec(english.get(), "CREATE TABLE english_words(word TEXT NOT NULL,display TEXT NOT NULL,"
                            "weight INTEGER NOT NULL DEFAULT 0,PRIMARY KEY(word,display))");
        REQUIRE(user_dictionary::ensure_user_database(user_dictionary::default_user_db_path()));
    }
    ~ScopedDictionaries()
    {
        user_dictionary::close_default_user_database();
    }

    std::filesystem::path file(const wchar_t *name) const
    {
        return dir_.path() / name;
    }
    std::filesystem::path journal() const
    {
        return std::filesystem::u8path(user_dictionary::default_user_db_path());
    }
    std::string query(const wchar_t *db, const std::string &sql) const
    {
        return Text(OpenSqlite(file(db)).get(), sql);
    }
    std::string journalQuery(const std::string &sql) const
    {
        return Text(OpenSqlite(journal()).get(), sql);
    }
    void journalExec(const std::string &sql) const
    {
        Exec(OpenSqlite(journal()).get(), sql);
    }
    std::string journalRows() const
    {
        return journalQuery("SELECT group_concat(dictionary||'|'||key||'|'||value||'|'||operation||'|'||weight||'|'||"
                            "display||'|'||user_inserted||'|'||weight_edited, ';') "
                            "FROM (SELECT * FROM user_dictionary_operations ORDER BY rowid)");
    }

  private:
    ScopedTempDir dir_;
    ScopedDataDir scoped_;
};

struct ImportPath
{
    const char *dictionary;
    const char *action;
    const char *content;
    const wchar_t *db;
    const char *mainCount;
    const char *firstRow;
    const char *secondRow;
    const char *secondValue;
};

const ImportPath kImportPaths[] = {
    {"quanpin", "import", "你好\tni hao\t100\n你们\tni men\t50\n", L"msime.db", "SELECT count(*) FROM tbl_2_n",
     "pinyin|ni'hao|你好|upsert|1000||1|0", "pinyin|ni'men|你们|upsert|10||1|0", "你们"},
    {"quanpin", "importHans", "你好\n你们\n", L"msime.db", "SELECT count(*) FROM tbl_2_n",
     "pinyin|ni'hao|你好|upsert|10||1|0", "pinyin|ni'men|你们|upsert|10||1|0", "你们"},
    {"wubi", "import", "甲甲\taaaa\t41\n乙乙\tbbbb\t42\n", L"msime.db", "SELECT count(*)-2 FROM wubi86",
     "wubi|aaaa|甲甲|upsert|41||1|0", "wubi|bbbb|乙乙|upsert|42||1|0", "乙乙"},
    {"wubi", "importHans", "张三\n三张\n", L"msime.db", "SELECT count(*)-2 FROM wubi86",
     "wubi|xtdg|张三|upsert|30||1|0", "wubi|dgxt|三张|upsert|30||1|0", "三张"},
    {"english", "import", "alpha\tAlpha\t7\nbeta\tBeta\t8\n", L"english.db", "SELECT count(*) FROM english_words",
     "english|alpha|Alpha|upsert|7|Alpha|1|0", "english|beta|Beta|upsert|8|Beta|1|0", "Beta"},
    {"quick", "import", "aa\t短语甲\t11\nbb\t短语乙\t12\n", L"msime.db", "SELECT count(*) FROM quick_parases",
     "quick|aa|短语甲|upsert|11||1|0", "quick|bb|短语乙|upsert|12||1|0", "短语乙"},
};

boost::json::object Import(const ImportPath &path)
{
    return SettingsDictionary::HandleRequest(
        {{"dictionary", path.dictionary}, {"action", path.action}, {"content", path.content}});
}

bool Contains(const boost::json::object &response, const char *text)
{
    return Message(response).find(text) != std::string::npos;
}

void RequireCounts(const boost::json::object &response, int inserted, int skipped, int failed)
{
    REQUIRE_EQ(response.at("inserted").as_int64(), inserted);
    REQUIRE_EQ(response.at("skipped").as_int64(), skipped);
    REQUIRE_EQ(response.at("failed").as_int64(), failed);
}

void RequireStored(const ScopedDictionaries &data, const ImportPath &path, int expected)
{
    REQUIRE_EQ(data.query(path.db, path.mainCount), std::to_string(expected));
    std::string rows = expected > 0 ? path.firstRow : "";
    if (expected > 1)
        rows += std::string(";") + path.secondRow;
    REQUIRE_EQ(data.journalRows(), rows);
}

void EnsureEnglishSchemaBeforeHoldingALock()
{
    REQUIRE(SettingsDictionary::HandleRequest({{"dictionary", "english"}, {"action", "query"}, {"word", "a"}})
                .at("ok")
                .as_bool());
}
} // namespace

TEST_CASE(ImportWaitsForABrieflyBusyJournal)
{
    const auto &path = kImportPaths[0];
    const ScopedDictionaries data;
    HeldTransaction writer(data.journal(), kWriteLock);
    writer.ReleaseAfter(std::chrono::milliseconds(1200));
    const auto response = Import(path);
    REQUIRE(response.at("ok").as_bool());
    RequireCounts(response, 2, 0, 0);
    RequireStored(data, path, 2);
}

TEST_CASE(ImportFailsAndLeavesNothingWhileTheJournalStaysBusy)
{
    const auto &path = kImportPaths[0];
    const ScopedDictionaries data;
    {
        HeldTransaction writer(data.journal(), kWriteLock);
        const auto response = Import(path);
        REQUIRE(!response.at("ok").as_bool());
        RequireCounts(response, 0, 0, 2);
        REQUIRE(Contains(response, "词库正被占用，请稍后重试"));
        writer.Release();
        RequireStored(data, path, 0);
    }
    const auto retried = Import(path);
    REQUIRE(retried.at("ok").as_bool());
    RequireCounts(retried, 2, 0, 0);
    RequireStored(data, path, 2);
}

TEST_CASE(ImportKeepsAnEntryOutOfTheDictionaryWhenTheJournalRejectsIt)
{
    for (const auto &path : kImportPaths)
    {
        const ScopedDictionaries data;
        data.journalExec(std::string("CREATE TRIGGER reject_entry BEFORE INSERT ON user_dictionary_operations "
                                     "WHEN NEW.value='") +
                         path.secondValue + "' BEGIN SELECT RAISE(ABORT,'journal rejection'); END");
        const auto response = Import(path);
        REQUIRE(response.at("ok").as_bool());
        RequireCounts(response, 1, 0, 1);
        REQUIRE(Contains(response, "journal rejection"));
        RequireStored(data, path, 1);
    }
}

TEST_CASE(ImportFailsAsAWholeWhenTheTransactionIsRolledBackMidway)
{
    for (const auto &path : kImportPaths)
    {
        const ScopedDictionaries data;
        data.journalExec(std::string("CREATE TRIGGER abort_batch BEFORE INSERT ON user_dictionary_operations "
                                     "WHEN NEW.value='") +
                         path.secondValue + "' BEGIN SELECT RAISE(ROLLBACK,'batch rollback'); END");
        const auto response = Import(path);
        REQUIRE(!response.at("ok").as_bool());
        RequireCounts(response, 0, 0, 2);
        REQUIRE(Contains(response, "batch rollback"));
        RequireStored(data, path, 0);
    }
}

TEST_CASE(ImportFailsAsAWholeWhenTheCommitFails)
{
    const auto &path = kImportPaths[4];
    const ScopedDictionaries data;
    EnsureEnglishSchemaBeforeHoldingALock();
    HeldTransaction reader(data.file(path.db), kReadLock);
    const auto response = Import(path);
    reader.Release();
    REQUIRE(!response.at("ok").as_bool());
    RequireCounts(response, 0, 0, 2);
    REQUIRE(Contains(response, "词库正被占用，请稍后重试"));
    RequireStored(data, path, 0);
}

TEST_CASE(ImportCountsExistingWordsAsSkippedWhenTheBatchFails)
{
    const ScopedDictionaries data;
    Exec(OpenSqlite(data.file(L"msime.db")).get(), "INSERT INTO tbl_2_n VALUES('ni''men','nm','你们',10)");
    data.journalExec("CREATE TRIGGER abort_batch BEFORE INSERT ON user_dictionary_operations "
                     "BEGIN SELECT RAISE(ROLLBACK,'batch rollback'); END");
    const auto response = Import(kImportPaths[0]);
    RequireCounts(response, 0, 1, 1);
    REQUIRE(!response.at("ok").as_bool());
    REQUIRE(Contains(response, "跳过 1 条（已存在），失败 1 条"));
}

namespace
{
struct SingleEntry
{
    const char *dictionary;
    const wchar_t *db;
    const char *seed;
    const char *snapshot;
    boost::json::object create;
    boost::json::object update;
    boost::json::object remove;
    const char *createdRow;
    const char *updatedRow;
    const char *removedRow;
};

std::vector<SingleEntry> SingleEntries()
{
    const auto coded = [](const char *dictionary, const char *action, const char *code, const char *word) {
        return boost::json::object{
            {"dictionary", dictionary}, {"action", action}, {"code", code}, {"word", word}, {"weight", 55},
            {"oldCode", code},          {"oldWord", word}};
    };
    const auto english = [](const char *action, const char *word, const char *display) {
        return boost::json::object{{"dictionary", "english"}, {"action", action}, {"word", word},
                                   {"display", display},      {"weight", 55},     {"oldWord", word},
                                   {"oldDisplay", display}};
    };
    return {
        {"quanpin", L"msime.db", "INSERT INTO tbl_2_n VALUES('ni''hao','nh','你好',10)",
         "SELECT group_concat(key||value||weight) FROM tbl_2_n", coded("quanpin", "create", "ni'men", "你们"),
         coded("quanpin", "update", "ni'hao", "你好"), coded("quanpin", "delete", "ni'hao", "你好"),
         "pinyin|ni'men|你们|upsert|55||1|0", "pinyin|ni'hao|你好|upsert|55||0|1", "pinyin|ni'hao|你好|delete|0||0|1"},
        {"wubi", L"msime.db", "SELECT 1", "SELECT group_concat(key||value||weight) FROM wubi86",
         coded("wubi", "create", "aaaa", "甲甲"), coded("wubi", "update", "xtay", "张"),
         coded("wubi", "delete", "xtay", "张"), "wubi|aaaa|甲甲|upsert|55||1|0", "wubi|xtay|张|upsert|55||0|1",
         "wubi|xtay|张|delete|0||0|1"},
        {"english", L"english.db", "INSERT INTO english_words VALUES('alpha','Alpha',10)",
         "SELECT group_concat(word||display||weight) FROM english_words", english("create", "beta", "Beta"),
         english("update", "alpha", "Alpha"), english("delete", "alpha", "Alpha"),
         "english|beta|Beta|upsert|55|Beta|1|0", "english|alpha|Alpha|upsert|55|Alpha|0|1",
         "english|alpha|Alpha|delete|0||0|1"},
        {"quick", L"msime.db", "INSERT INTO quick_parases VALUES('aa','短语甲',10)",
         "SELECT group_concat(key||value||weight) FROM quick_parases", coded("quick", "create", "bb", "短语乙"),
         coded("quick", "update", "aa", "短语甲"), coded("quick", "delete", "aa", "短语甲"),
         "quick|bb|短语乙|upsert|55||1|0", "quick|aa|短语甲|upsert|55||0|1", "quick|aa|短语甲|delete|0||0|1"},
    };
}
} // namespace

TEST_CASE(SingleEntryChangeIsUndoneWhenTheJournalRejectsIt)
{
    for (const auto &entry : SingleEntries())
    {
        const ScopedDictionaries data;
        Exec(OpenSqlite(data.file(entry.db)).get(), entry.seed);
        const std::string before = data.query(entry.db, entry.snapshot);
        data.journalExec("CREATE TRIGGER reject_entry BEFORE INSERT ON user_dictionary_operations "
                         "BEGIN SELECT RAISE(ABORT,'journal rejection'); END");
        const std::pair<const boost::json::object *, const char *> changes[] = {
            {&entry.create, "新增失败：journal rejection"},
            {&entry.update, "修改失败：journal rejection"},
            {&entry.remove, "删除失败：journal rejection"},
        };
        for (const auto &[request, message] : changes)
        {
            const auto response = SettingsDictionary::HandleRequest(*request);
            REQUIRE(!response.at("ok").as_bool());
            REQUIRE_EQ(Message(response), std::string(message));
            REQUIRE_EQ(data.query(entry.db, entry.snapshot), before);
        }
        data.journalExec("DROP TRIGGER reject_entry");
        REQUIRE(SettingsDictionary::HandleRequest(entry.create).at("ok").as_bool());
        REQUIRE_EQ(data.journalRows(), std::string(entry.createdRow));
        REQUIRE(SettingsDictionary::HandleRequest(entry.update).at("ok").as_bool());
        REQUIRE_EQ(data.journalRows(), std::string(entry.createdRow) + ";" + entry.updatedRow);
        REQUIRE(SettingsDictionary::HandleRequest(entry.remove).at("ok").as_bool());
        REQUIRE_EQ(data.journalRows(), std::string(entry.createdRow) + ";" + entry.removedRow);
    }
}

TEST_CASE(SingleEntryChangeReportsABusyJournal)
{
    const auto entry = SingleEntries()[1];
    const ScopedDictionaries data;
    const std::string before = data.query(entry.db, entry.snapshot);
    HeldTransaction writer(data.journal(), kWriteLock);
    const auto response = SettingsDictionary::HandleRequest(entry.create);
    REQUIRE(!response.at("ok").as_bool());
    REQUIRE_EQ(Message(response), std::string("新增失败：词库正被占用，请稍后重试"));
    REQUIRE_EQ(data.query(entry.db, entry.snapshot), before);
}

TEST_CASE(SingleEntryChangeIsNotReportedDoneWhenTheCommitFails)
{
    const auto entry = SingleEntries()[2];
    const ScopedDictionaries data;
    EnsureEnglishSchemaBeforeHoldingALock();
    Exec(OpenSqlite(data.file(entry.db)).get(), entry.seed);
    const std::string before = data.query(entry.db, entry.snapshot);
    HeldTransaction reader(data.file(entry.db), kReadLock);
    const auto response = SettingsDictionary::HandleRequest(entry.create);
    reader.Release();
    REQUIRE(!response.at("ok").as_bool());
    REQUIRE_EQ(Message(response), std::string("新增失败：词库正被占用，请稍后重试"));
    REQUIRE_EQ(data.query(entry.db, entry.snapshot), before);
    REQUIRE_EQ(data.journalRows(), std::string());
}

TEST_CASE(ChangingAnEntryThatIsGoneSaysSo)
{
    for (const auto &entry : SingleEntries())
    {
        if (std::string(entry.dictionary) == "quanpin")
            continue;
        const ScopedDictionaries data;
        Exec(OpenSqlite(data.file(L"msime.db")).get(), "DELETE FROM wubi86");
        const auto update = SettingsDictionary::HandleRequest(entry.update);
        REQUIRE(!update.at("ok").as_bool());
        REQUIRE_EQ(Message(update), std::string("修改失败：原词条不存在或已被删除"));
        const auto remove = SettingsDictionary::HandleRequest(entry.remove);
        REQUIRE(!remove.at("ok").as_bool());
        REQUIRE_EQ(Message(remove), std::string("删除失败：原词条不存在或已被删除"));
        REQUIRE_EQ(data.journalRows(), std::string());
    }
}

TEST_CASE(PinyinWordSavedWithZeroWeightStaysInTheUserList)
{
    const ScopedDictionaries data;
    const auto entry = SingleEntries()[0];
    Exec(OpenSqlite(data.file(entry.db)).get(), entry.seed);
    for (auto request : {entry.create, entry.update})
    {
        request["weight"] = 0;
        REQUIRE(SettingsDictionary::HandleRequest(request).at("ok").as_bool());
    }
    const auto listed =
        SettingsDictionary::HandleRequest({{"dictionary", "quanpin"}, {"action", "query"}, {"scope", "user"}});
    REQUIRE_EQ(listed.at("rows").as_array().size(), size_t{2});
    REQUIRE_EQ(data.journalRows(), std::string("pinyin|ni'men|你们|upsert|1||1|0;pinyin|ni'hao|你好|upsert|1||0|1"));
}

TEST_CASE(EditingAnEntryKeepsItsOriginInTheJournal)
{
    const ScopedDictionaries data;
    Exec(OpenSqlite(data.file(L"msime.db")).get(), "INSERT INTO wubi86 VALUES('aaaa','内置',10)");
    const auto change = [](const char *action, const char *code, const char *word, const char *oldCode,
                           const char *oldWord) {
        REQUIRE(SettingsDictionary::HandleRequest({{"dictionary", "wubi"},
                                                   {"action", action},
                                                   {"code", code},
                                                   {"word", word},
                                                   {"weight", 77},
                                                   {"oldCode", oldCode},
                                                   {"oldWord", oldWord}})
                    .at("ok")
                    .as_bool());
    };
    const auto row = [&data](const char *word) {
        return data.journalQuery(std::string("SELECT key||' '||operation||' '||user_inserted||' '||weight_edited "
                                             "FROM user_dictionary_operations WHERE value='") +
                                 word + "'");
    };
    change("update", "aaaa", "内置", "aaaa", "内置");
    REQUIRE_EQ(row("内置"), std::string("aaaa upsert 0 1"));
    change("create", "bbbb", "自加", "", "");
    change("update", "cccc", "改名", "bbbb", "自加");
    REQUIRE_EQ(row("改名"), std::string("cccc upsert 1 0"));
    REQUIRE_EQ(row("自加").substr(0, 11), std::string("bbbb delete"));
}

TEST_CASE(LatinWordIsNotReportedAsAddedWhileTheJournalIsBusy)
{
    const ScopedDictionaries data;
    HeldTransaction writer(data.journal(), kWriteLock);
    const auto response = SettingsDictionary::HandleRequest(
        {{"dictionary", "latin"}, {"action", "create"}, {"word", "T恤"}, {"code", "t'xu"}});
    REQUIRE(!response.at("ok").as_bool());
}
