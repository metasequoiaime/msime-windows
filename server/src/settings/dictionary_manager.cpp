#include "settings/dictionary_manager.h"
#include "msime_i18n/i18n.h"
#include "settings/dictionary_page.h"
#include <set>

#include "config/ime_config.h"
#include "defines/defines.h"
#include "settings/dictionary_validation.h"
#include "settings/foreign_dictionary.h"
#include "utils/common_utils.h"
#include "utils/hanzi_pinyin.h"
#include "engine/common/helpcode_utils.h"
#include "engine/quanpin/latin_words.h"
#include "engine/quanpin/quanpin_query.h"
#include "engine/quanpin/quanpin_utils.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include "engine/english/english_dictionary.h"

#include <cpp-pinyin/G2pglobal.h>
#include <cpp-pinyin/Pinyin.h>

#include <windows.h>
#include <sqlite3.h>
#include <utf8.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <vector>

namespace SettingsDictionary
{
namespace json = boost::json;
namespace
{
struct DbCloser
{
    void operator()(sqlite3 *db) const
    {
        if (db)
            sqlite3_close(db);
    }
};
using Db = std::unique_ptr<sqlite3, DbCloser>;
struct StmtCloser
{
    void operator()(sqlite3_stmt *stmt) const
    {
        if (stmt)
            sqlite3_finalize(stmt);
    }
};
using Stmt = std::unique_ptr<sqlite3_stmt, StmtCloser>;

json::object Result(bool ok, std::string message)
{
    return {{"ok", ok}, {"message", std::move(message)}, {"rows", json::array{}}};
}

// 批量删除专用：`ok` 只说「这一批处理完了」，`failed` 单独回答「有几条没删掉」。
// 合成一个 ok=false 会让面板分不清「一条都没删」和「删了一部分」：前者值得重试，
// 后者重试只会拿到「原词条不存在或已被删除」。不走批量路径的响应不带这个字段。
json::object BatchResult(bool ok, std::string message, size_t failed)
{
    json::object result = Result(ok, std::move(message));
    result["failed"] = static_cast<std::int64_t>(failed);
    return result;
}

// 快捷短语允许首尾空行（模板类短语常以空行结尾），但整条不能只有空白。
bool IsBlankQuickPhrase(const std::string &phrase)
{
    return phrase.find_first_not_of(" \t\r\n") == std::string::npos;
}

void PostDictCacheReset()
{
    if (const HWND hwnd = FindWindowW(L"metasequoiaime_windows", L"metaseuqoiaimecandwnd"))
        PostMessageW(hwnd, WM_CLS_DICT_CACHE, 0, 0);
    else if (const HWND anyClassHwnd = FindWindowW(L"metasequoiaime_windows", nullptr))
        PostMessageW(anyClassHwnd, WM_CLS_DICT_CACHE, 0, 0);
}

// 批量操作里逐条通知会把 ResetInputSessionCache 任务推 N 遍，攒到结尾发一次。
int g_cacheNotifyDepth = 0;
bool g_cacheNotifyPending = false;

void NotifyImeServerClearDictCache()
{
    if (g_cacheNotifyDepth > 0)
    {
        g_cacheNotifyPending = true;
        return;
    }
    PostDictCacheReset();
}

struct DictCacheNotifyBatch
{
    DictCacheNotifyBatch()
    {
        ++g_cacheNotifyDepth;
    }
    ~DictCacheNotifyBatch()
    {
        if (--g_cacheNotifyDepth == 0 && g_cacheNotifyPending)
        {
            g_cacheNotifyPending = false;
            PostDictCacheReset();
        }
    }
    DictCacheNotifyBatch(const DictCacheNotifyBatch &) = delete;
    DictCacheNotifyBatch &operator=(const DictCacheNotifyBatch &) = delete;
};

std::string NormalizeAnnotatedSyllable(std::string syllable)
{
    // cpp-pinyin may emit ü; IME quanpin keys use v.
    const std::string ue = "\xC3\xBC"; // ü
    const std::string UE = "\xC3\x9C"; // Ü
    for (std::string::size_type pos = 0; (pos = syllable.find(ue, pos)) != std::string::npos;)
        syllable.replace(pos, ue.size(), "v");
    for (std::string::size_type pos = 0; (pos = syllable.find(UE, pos)) != std::string::npos;)
        syllable.replace(pos, UE.size(), "v");
    std::transform(syllable.begin(), syllable.end(), syllable.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    syllable.erase(
        std::remove_if(syllable.begin(), syllable.end(), [](unsigned char ch) { return ch < 'a' || ch > 'z'; }),
        syllable.end());
    return syllable;
}

// cpp-pinyin only supports CJK Unified Ideographs in [0x4E00, 0x9FFF].
bool IsPinyinAnnotatableHan(uint32_t codepoint)
{
    return codepoint >= 0x4E00 && codepoint <= 0x9FFF;
}

// 五笔按字查 wubi86，不受 cpp-pinyin 的范围限制：扩展 A、兼容表意字，以及 2/3 平面上的
// 扩展 B 及以后各区都放行，查不到码的字交给取码那一步去报「缺少编码」。
bool IsWubiComposableHan(uint32_t codepoint)
{
    return (codepoint >= 0x3400 && codepoint <= 0x4DBF) || IsPinyinAnnotatableHan(codepoint) ||
           (codepoint >= 0xF900 && codepoint <= 0xFAFF) || (codepoint >= 0x20000 && codepoint <= 0x3FFFF);
}

bool IsPureHanPhrase(const std::string &word, bool (*is_han)(uint32_t) = IsPinyinAnnotatableHan)
{
    if (word.empty())
        return false;
    try
    {
        auto it = word.begin();
        size_t count = 0;
        while (it != word.end())
        {
            const uint32_t codepoint = utf8::next(it, word.end());
            if (!is_han(codepoint))
                return false;
            ++count;
        }
        return count > 0;
    }
    catch (...)
    {
        return false;
    }
}

bool AnnotateHansToPinyin(const std::string &word, std::string &code, std::string &message)
{
    if (word.empty())
    {
        message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_310631b1);
        return false;
    }
    if (!IsPureHanPhrase(word))
    {
        message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_1b02df62);
        return false;
    }

    Pinyin::Pinyin *annotator = HanziPinyin::Engine();
    if (annotator == nullptr)
    {
        message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_a5a85871);
        return false;
    }
    const auto results =
        annotator->hanziToPinyin(word, Pinyin::ManTone::Style::NORMAL, Pinyin::Error::Default, false, false, false);
    if (results.empty())
    {
        message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_9d241a44);
        return false;
    }

    std::string joined;
    for (const auto &item : results)
    {
        if (item.error)
        {
            message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_5b200c1c);
            return false;
        }
        const std::string syllable = NormalizeAnnotatedSyllable(item.pinyin);
        if (syllable.empty())
        {
            message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_0c2d1287);
            return false;
        }
        if (!joined.empty())
            joined.push_back('\'');
        joined += syllable;
    }
    code = std::move(joined);
    return true;
}

std::string StringValue(const json::object &obj, const char *key)
{
    const auto *value = obj.if_contains(key);
    return value && value->is_string() ? std::string(value->as_string()) : std::string{};
}

int IntValue(const json::object &obj, const char *key, int fallback)
{
    const auto *value = obj.if_contains(key);
    return value && value->is_int64() ? static_cast<int>(value->as_int64()) : fallback;
}

bool IsAsciiWord(const std::string &value)
{
    return !value.empty() && std::all_of(value.begin(), value.end(), [](unsigned char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '-' || ch == '\'';
    });
}

Db OpenDatabase(const std::string &name, std::string &error)
{
    sqlite3 *raw = nullptr;
    const std::string path = CommonUtils::get_ime_data_path() + "\\" + name;
    if (sqlite3_open_v2(path.c_str(), &raw, SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
    {
        error = raw ? sqlite3_errmsg(raw) : msime::i18n::tr(msime::i18n::StringId::backend_dict_s_13bdc9c8);
        if (raw)
            sqlite3_close(raw);
        return {};
    }
    sqlite3_busy_timeout(raw, 3000);
    return Db(raw);
}

Stmt Prepare(sqlite3 *db, const std::string &sql, std::string &error)
{
    sqlite3_stmt *raw = nullptr;
    if (sqlite3_prepare_v2(db, sql.c_str(), -1, &raw, nullptr) != SQLITE_OK)
    {
        error = sqlite3_errmsg(db);
        return {};
    }
    return Stmt(raw);
}

bool BindText(sqlite3_stmt *stmt, int index, const std::string &value)
{
    return sqlite3_bind_text(stmt, index, value.c_str(), -1, SQLITE_TRANSIENT) == SQLITE_OK;
}

int64_t CountRows(sqlite3 *db, const std::string &from_where, const std::vector<std::string> &bindings,
                  std::string &error)
{
    Stmt stmt = Prepare(db, "SELECT COUNT(*) " + from_where, error);
    if (!stmt)
        return -1;
    for (size_t index = 0; index < bindings.size(); ++index)
    {
        if (!BindText(stmt.get(), static_cast<int>(index + 1), bindings[index]))
        {
            error = sqlite3_errmsg(db);
            return -1;
        }
    }
    if (sqlite3_step(stmt.get()) != SQLITE_ROW)
    {
        error = sqlite3_errmsg(db);
        return -1;
    }
    return sqlite3_column_int64(stmt.get(), 0);
}

// 数据查询保持 ORDER BY … LIMIT，总数用相同 FROM/WHERE 单独 COUNT；
// 且只在新搜索的第一页统计，后续翻页由设置页缓存第一页的 total。
// 之前的 COUNT(*) OVER() 会让 SQLite 每次翻页都先取出并排好全部匹配行。
std::optional<int64_t> PageTotal(sqlite3 *db, const std::string &from_where, const std::vector<std::string> &bindings,
                                 const json::object &request, std::string &error, bool &ok)
{
    ok = true;
    if (!Paging::WantsTotal(request))
        return std::nullopt;
    const int64_t total = CountRows(db, from_where, bindings, error);
    if (total < 0)
    {
        ok = false;
        return std::nullopt;
    }
    return total;
}

std::string SanitizeExportField(std::string value)
{
    std::replace(value.begin(), value.end(), '\t', ' ');
    std::replace(value.begin(), value.end(), '\r', ' ');
    std::replace(value.begin(), value.end(), '\n', ' ');
    return value;
}

// 三版五笔码表。设置页的词库 id、msime.db 里的表、日志种类各一一对应；86 沿用原来的 id「wubi」
// 和导出文件名，旧版本导出的文件、已有的日志行照旧可用。
struct WubiTable
{
    const char *dictionary;
    const char *table;
    user_dictionary::DictionaryKind kind;
    const char *label;
    const char *export_filename;
};

const WubiTable kWubiTables[] = {
    {"wubi", "wubi86", user_dictionary::DictionaryKind::Wubi, "86 五笔", "水杉IME-五笔用户词库.txt"},
    {"wubi98", "wubi98", user_dictionary::DictionaryKind::Wubi98, "98 五笔", "水杉IME-98五笔用户词库.txt"},
    {"wubixsj", "wubixsj", user_dictionary::DictionaryKind::WubiXsj,
     msime::i18n::tr(msime::i18n::StringId::settings_input_s_fdbd6bf0),
     msime::i18n::tr(msime::i18n::StringId::backend_dict_s_451d23d4)},
};

const WubiTable *FindWubiTable(const std::string &dictionary)
{
    for (const auto &table : kWubiTables)
    {
        if (dictionary == table.dictionary)
            return &table;
    }
    return nullptr;
}

// 日志里 `dictionary` 列的取值。未知词库返回 nullptr。
const char *JournalKind(const std::string &dictionary)
{
    if (dictionary == "quanpin")
        return "pinyin";
    if (const auto *wubi = FindWubiTable(dictionary))
        return user_dictionary::dictionary_kind_name(wubi->kind);
    if (dictionary == "english")
        return "english";
    if (dictionary == "quick")
        return "quick";
    return nullptr;
}

// 用户词库的只读连接；调用方先确认文件存在，schema 升级由 ensure_user_database 负责。
Db OpenUserDatabaseReadOnly(const std::string &path, std::string &error)
{
    sqlite3 *raw = nullptr;
    if (sqlite3_open_v2(path.c_str(), &raw, SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX, nullptr) != SQLITE_OK)
    {
        error = raw ? sqlite3_errmsg(raw) : msime::i18n::tr(msime::i18n::StringId::backend_dict_s_eede9e64);
        if (raw)
            sqlite3_close(raw);
        return nullptr;
    }
    Db db(raw);
    sqlite3_busy_timeout(db.get(), 3000);
    return db;
}

json::object ExportUserDictionary(const std::string &dictionary)
{
    const char *journal_kind = JournalKind(dictionary);
    if (journal_kind == nullptr)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d5103a58));
    const auto *wubi = FindWubiTable(dictionary);
    const std::string filename =
        dictionary == "quanpin"   ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_aee7cff5)
        : wubi != nullptr         ? wubi->export_filename
        : dictionary == "english" ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_dcd26d2f)
                                  : msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e705dd47);

    const std::string path = user_dictionary::default_user_db_path();
    if (!std::filesystem::exists(path))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d1e36357));
    if (!user_dictionary::ensure_user_database(path))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e9328beb));

    std::string error;
    Db db = OpenUserDatabaseReadOnly(path, error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fb5986bf)) + error);

    const std::string export_filter = dictionary == "quanpin"
                                          ? "WHERE dictionary=?1 AND operation='upsert' "
                                          : "WHERE dictionary=?1 AND operation='upsert' AND user_inserted=1 ";
    Stmt stmt = Prepare(db.get(),
                        "SELECT key,value,weight,display FROM user_dictionary_operations " + export_filter +
                            "ORDER BY key,value",
                        error);
    if (!stmt || !BindText(stmt.get(), 1, journal_kind))
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2402522a)) + error);

    std::ostringstream content;
    int count = 0;
    while (sqlite3_step(stmt.get()) == SQLITE_ROW)
    {
        const auto text = [&](int column) {
            const unsigned char *value = sqlite3_column_text(stmt.get(), column);
            const std::string raw = value ? reinterpret_cast<const char *>(value) : "";
            // 快捷短语的换行和 Tab 交给 EscapeQuickPhraseField 转义，先压成空格就再也救不回来了。
            return dictionary == "quick" ? raw : SanitizeExportField(raw);
        };
        const std::string key = text(0);
        const std::string value = text(1);
        const auto weight = sqlite3_column_int64(stmt.get(), 2);
        const std::string display = text(3);

        if (dictionary == "quanpin" && HelpcodeUtils::count_utf8_chars(value) <= 1)
            continue;
        if (dictionary == "quanpin" || wubi != nullptr)
            content << value << '\t' << key << '\t' << weight << '\n';
        else if (dictionary == "quick")
            content << key << '\t' << Validation::EscapeQuickPhraseField(value) << '\t' << weight << '\n';
        else
            content << key << '\t' << display << '\t' << weight << '\n';
        ++count;
    }
    if (count == 0)
        return Result(false, dictionary == "quanpin" ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_f79b7a69)
                                                     : msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d1e36357));

    json::object result = Result(
        true, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_0d1ea2df)) + std::to_string(count) +
                  std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_326d8e78)));
    result["content"] = content.str();
    result["filename"] = std::move(filename);
    result["entryCount"] = count;
    return result;
}

// 词库页的默认视图：只列用户新增或亲手改过权重的条目，最近修改在前。
// 自动调频的行 user_inserted 和 weight_edited 都是 0，那不是用户编辑，不进列表。
json::object QueryUserEntries(const std::string &dictionary, const json::object &request)
{
    const bool latin = dictionary == "latin";
    const char *journal_kind = latin ? nullptr : JournalKind(dictionary);
    if (!latin && journal_kind == nullptr)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d5103a58));

    const std::string path = user_dictionary::default_user_db_path();
    if (!std::filesystem::exists(path))
    {
        json::object empty = Result(true, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_ad3b5612));
        empty["hasMore"] = false;
        empty["offset"] = Paging::Integer(request, "offset", 0, 2147483647);
        empty["total"] = 0;
        return empty;
    }
    if (!user_dictionary::ensure_user_database(path))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e9328beb));

    std::string error;
    Db db = OpenUserDatabaseReadOnly(path, error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fb5986bf)) + error);

    Stmt stmt;
    const std::string from_where =
        latin ? "FROM user_latin_words"
              : "FROM user_dictionary_operations WHERE dictionary=?1 AND operation='upsert' AND "
                "(user_inserted=1 OR weight_edited=1)";
    const std::vector<std::string> bindings =
        latin ? std::vector<std::string>{} : std::vector<std::string>{journal_kind};
    bool total_ok = true;
    const std::optional<int64_t> total = PageTotal(db.get(), from_where, bindings, request, error, total_ok);
    if (!total_ok)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_ef6d8ce9)) + error);
    stmt = Prepare(
        db.get(),
        "SELECT key,value,weight " + from_where + " ORDER BY updated_at DESC,key,value" + Paging::Sql(request), error);
    if (!stmt || (!latin && !BindText(stmt.get(), 1, journal_kind)))
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_ef6d8ce9)) + error);
    return Paging::Read(stmt.get(), request, dictionary == "english", total);
}

bool NormalizePinyin(const std::string &mode, const std::string &input, quanpin::Segments &segments,
                     std::string &normalized, std::string &message)
{
    (void)mode;
    if (!Validation::NormalizeFullPinyin(input, segments, normalized))
    {
        message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8a52979a);
        return false;
    }
    return true;
}

bool ValidateChineseEntry(const std::string &mode, const std::string &code, const std::string &word,
                          quanpin::Segments &segments, std::string &normalized, std::string &message)
{
    (void)mode;
    if (word.empty())
    {
        message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_310631b1);
        return false;
    }
    const size_t han_count = HelpcodeUtils::count_han_chars(word);
    if (!Validation::NormalizeFullPinyin(code, segments, normalized, han_count))
    {
        message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8a52979a);
        return false;
    }
    if (han_count != segments.size())
    {
        message = std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d99a12a4)) +
                  std::to_string(han_count) +
                  std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_4cd2908b)) +
                  std::to_string(segments.size()) +
                  std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_eac2e169));
        return false;
    }
    return true;
}

bool EnsureEnglishSchema()
{
    // Installed dictionaries keep their schema for the lifetime of Settings.
    // Do not open a write transaction for every read-only search.
    static std::mutex mutex;
    static std::set<std::string> initialized;
    std::lock_guard<std::mutex> lock(mutex);
    const auto path = CommonUtils::get_ime_data_path() + "\\english.db";
    if (initialized.count(path))
        return true;
    if (!EnglishDictionary::ensure_schema(path))
        return false;
    initialized.insert(path);
    return true;
}

json::object QueryChinese(const std::string &mode, const std::string &search, const json::object &request)
{
    std::string error;
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e5517bb3)) + error);
    quanpin::Segments segments;
    std::string normalized;
    if (!search.empty() && !NormalizePinyin(mode, search, segments, normalized, error))
        return Result(false, error);

    json::array rows;
    if (!normalized.empty())
    {
        const std::string table = quanpin::build_table_name(segments);
        const std::string from_where = "FROM \"" + table + "\" WHERE key=?1";
        bool total_ok = true;
        const std::optional<int64_t> total = PageTotal(db.get(), from_where, {normalized}, request, error, total_ok);
        if (!total_ok)
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
        Stmt stmt = Prepare(
            db.get(), "SELECT key,value,weight " + from_where + " ORDER BY weight DESC,value" + Paging::Sql(request),
            error);
        if (!stmt || !BindText(stmt.get(), 1, normalized))
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
        return Paging::Read(stmt.get(), request, false, total);
    }
    json::object result = Result(true, rows.empty() ? msime::i18n::tr(msime::i18n::StringId::settings_dict_s_ad3b5612)
                                                    : msime::i18n::tr(msime::i18n::StringId::backend_dict_s_eabbc2c9));
    result["rows"] = std::move(rows);
    return result;
}

bool ChineseExists(sqlite3 *db, const quanpin::Segments &segments, const std::string &key, const std::string &word)
{
    std::string error;
    Stmt stmt = Prepare(
        db, "SELECT 1 FROM \"" + quanpin::build_table_name(segments) + "\" WHERE key=?1 AND value=?2 LIMIT 1", error);
    if (!stmt || !BindText(stmt.get(), 1, key) || !BindText(stmt.get(), 2, word))
        return false;
    return sqlite3_step(stmt.get()) == SQLITE_ROW;
}

bool InsertChineseWord(sqlite3 *db, const quanpin::Segments &segments, const std::string &key, const std::string &word,
                       int weight, std::string &error)
{
    const std::string table = quanpin::build_table_name(segments);
    Stmt stmt = Prepare(db, "INSERT INTO \"" + table + "\"(key,jp,value,weight) VALUES(?1,?2,?3,?4)", error);
    if (!stmt || !BindText(stmt.get(), 1, key) || !BindText(stmt.get(), 2, quanpin::segments_to_jianpin(segments)) ||
        !BindText(stmt.get(), 3, word) || sqlite3_bind_int(stmt.get(), 4, weight) != SQLITE_OK ||
        sqlite3_step(stmt.get()) != SQLITE_DONE)
    {
        error = sqlite3_errmsg(db);
        return false;
    }
    (void)user_dictionary::record_user_insert(user_dictionary::default_user_db_path(),
                                              user_dictionary::DictionaryKind::Pinyin, key, word, weight);
    return true;
}

// 拼音带码、纯汉字、英文、五笔四条导入路径此前各存一份逐字相同的 40 行汇总块。
// 收口到这里，避免加「纯汉字导入五笔」时变成第四份副本。
// ImportQuickPhrase 刻意留在外面：它那份副本不调 NotifyImeServerClearDictCache，
// 收编进来会凭空给快捷短语导入加上清缓存通知。改它要先确认这个差异是有意还是漏的。
json::object SummarizeImport(int inserted, int skipped, int failed, const std::vector<std::string> &error_details)
{
    if (inserted == 0 && skipped == 0 && failed == 0)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_1c51bab4));

    std::string message;
    if (inserted > 0)
        message += std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_aeadf111)) +
                   std::to_string(inserted) +
                   std::string(msime::i18n::tr(msime::i18n::StringId::settings_dict_s_eb8c2d5a));
    if (skipped > 0)
    {
        if (!message.empty())
            message += "，";
        message += std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_eeff9c39)) +
                   std::to_string(skipped) +
                   std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_35d3d8b2));
    }
    if (failed > 0)
    {
        if (!message.empty())
            message += "，";
        message += std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e0056e58)) +
                   std::to_string(failed) +
                   std::string(msime::i18n::tr(msime::i18n::StringId::settings_dict_s_eb8c2d5a));
        if (!error_details.empty())
        {
            message += "。";
            for (size_t i = 0; i < error_details.size(); ++i)
            {
                if (i)
                    message += "；";
                message += error_details[i];
            }
            if (static_cast<int>(error_details.size()) < failed)
                message += msime::i18n::tr(msime::i18n::StringId::backend_dict_s_3d3e17a1);
        }
    }
    if (inserted > 0)
        NotifyImeServerClearDictCache();
    return Result(inserted > 0 || (failed == 0 && skipped > 0), message);
}

// 一次性把 wubi86 的单字行读进内存。wubi86 只有 UNIQUE(key,value) 与
// idx(key,weight)，两个索引的首列都不是 value，所以「按字查码」是全表扫描——
// EXPLAIN QUERY PLAN 走 SCAN wubi86 USING COVERING INDEX，实测 3.38ms/字，
// 2000 字的人名文件要 6.8 秒。整表读一次约 25ms，之后全内存查。
// 用户在设置页自造的单字码（日志里 user_inserted=1 的 wubi 单字行）。它们和出厂码同住
// wubi86，只看 wubi86 分不出来；不排除的话，给「张」自造的 aaaa 会按字典序压过出厂的
// xtay，此后每个含「张」的词都取错码，导入还照样报成功。读不到日志时返回空集，退回
// 只看 wubi86 的行为。
std::set<std::pair<std::string, std::string>> LoadUserInsertedWubiChars(const WubiTable &wubi)
{
    std::set<std::pair<std::string, std::string>> entries;
    const std::string path = user_dictionary::default_user_db_path();
    std::error_code exists_error;
    if (!std::filesystem::exists(path, exists_error))
        return entries;

    std::string open_error;
    Db db = OpenUserDatabaseReadOnly(path, open_error);
    if (!db)
        return entries;

    std::string error;
    Stmt stmt = Prepare(db.get(),
                        "SELECT key,value FROM user_dictionary_operations "
                        "WHERE dictionary=?1 AND operation='upsert' AND user_inserted=1 AND length(value)=1",
                        error);
    if (!stmt || !BindText(stmt.get(), 1, user_dictionary::dictionary_kind_name(wubi.kind)))
        return entries;
    while (sqlite3_step(stmt.get()) == SQLITE_ROW)
    {
        const unsigned char *key = sqlite3_column_text(stmt.get(), 0);
        const unsigned char *value = sqlite3_column_text(stmt.get(), 1);
        if (key && value)
            entries.emplace(reinterpret_cast<const char *>(key), reinterpret_cast<const char *>(value));
    }
    return entries;
}

// 三版五笔的词组取码规则相同，只是单字码从各自的表里取。
bool LoadWubiCharCodes(sqlite3 *db, const WubiTable &wubi, Validation::WubiCharCodes &codes, std::string &error)
{
    // 排序是为了让「多个 4 级全码时取第一个」确定：同值内按 key 升序，先遇到的就是
    // 字典序最小的那个，不依赖 SQLite 的扫描顺序。
    Stmt stmt = Prepare(
        db, std::string("SELECT key, value FROM \"") + wubi.table + "\" WHERE length(value)=1 ORDER BY value, key",
        error);
    if (!stmt)
        return false;
    const auto text = [](sqlite3_stmt *s, int column) {
        const unsigned char *raw = sqlite3_column_text(s, column);
        return raw ? std::string(reinterpret_cast<const char *>(raw)) : std::string{};
    };
    const auto consider = [](Validation::WubiCharCodes &target, const std::string &value, const std::string &key) {
        const auto existing = target.find(value);
        if (existing == target.end())
        {
            target.emplace(value, key);
            return;
        }
        // 全码(4 位)优先；都不是全码时取更长的那个。已有全码就不再被替换，
        // 这同时实现了「多个全码取字典序第一个」。
        if (existing->second.size() == 4)
            return;
        if (key.size() == 4 || key.size() > existing->second.size())
            existing->second = key;
    };

    const auto user_inserted = LoadUserInsertedWubiChars(wubi);
    Validation::WubiCharCodes user_codes;
    while (sqlite3_step(stmt.get()) == SQLITE_ROW)
    {
        const std::string key = text(stmt.get(), 0);
        const std::string value = text(stmt.get(), 1);
        if (key.empty() || value.empty())
            continue;
        consider(user_inserted.count({key, value}) ? user_codes : codes, value, key);
    }
    // 自造码只给出厂码表里没有的字兜底（比如用户自己补的扩展区字），不和出厂码竞争。
    for (auto &entry : user_codes)
        codes.emplace(entry.first, std::move(entry.second));
    return true;
}

// 还没带 98、新世纪表的旧词库里没有这一版的表：直接报出来，不把「no such table」原样丢给用户。
bool WubiTableExists(sqlite3 *db, const WubiTable &wubi)
{
    std::string error;
    Stmt stmt = Prepare(db, "SELECT 1 FROM sqlite_master WHERE type='table' AND name=?1", error);
    return stmt && BindText(stmt.get(), 1, wubi.table) && sqlite3_step(stmt.get()) == SQLITE_ROW;
}

std::string MissingWubiTableMessage(const WubiTable &wubi)
{
    return std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_a9501d40)) + wubi.label +
           std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_31080a42));
}

bool BoolValue(const json::object &obj, const char *key)
{
    const auto *value = obj.if_contains(key);
    return value && value->is_bool() && value->as_bool();
}

// ---- 字母词（T恤、卡拉OK，dictionary == "latin"）----
// 生效的行写在 msime.db 的 latin_words，另记进用户日志的 user_latin_words，换词库时回放写回；
// 两边一个事务，见 user_dictionary::add_user_latin_words。出厂字母词只能查，不能改删。

std::string MainDictionaryPath()
{
    return CommonUtils::get_ime_data_path() + "\\msime.db";
}

// 词里的汉字自动注音（按连续汉字分段注，字母不参与，免得打断上下文），字母照抄。
std::optional<quanpin::LatinEntry> AnnotateLatinEntry(const std::string &word, std::string &message)
{
    message = quanpin::latin_word_problem(word);
    if (!message.empty())
        return std::nullopt;
    std::vector<std::string> syllables;
    for (const auto &run : quanpin::latin_word_han_runs(word))
    {
        if (!IsPureHanPhrase(run))
        {
            message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_18669d1f);
            return std::nullopt;
        }
        std::string code;
        if (!AnnotateHansToPinyin(run, code, message))
            return std::nullopt;
        for (const auto &syllable : quanpin::split_segments(code))
            syllables.push_back(syllable);
    }
    return quanpin::make_latin_entry(word, syllables, message);
}

// 读音留空时自动注音。
std::optional<quanpin::LatinEntry> ResolveLatinEntry(const std::string &word, const std::string &reading,
                                                     std::string &message)
{
    if (reading.find_first_not_of(" \t") == std::string::npos)
        return AnnotateLatinEntry(word, message);
    return quanpin::parse_latin_entry(word, reading, message);
}

struct LatinImportLine
{
    int line_no = 0;
    std::string word;
    std::string reading; // 空：自动注音
    // 文件里写的权重或词频；没写为空。写库前由 AssignImportWeights 换算成 weight。
    std::optional<double> frequency;
    int weight = Validation::kMinImportWeight;
};

// 全拼批量导入的一行：词语<Tab>全拼[<Tab>权重]。
struct PinyinImportLine
{
    int line_no = 0;
    std::string word;
    std::string code;
    std::optional<double> frequency;
    int weight = Validation::kMinImportWeight;
};

// 带码导入行的第三列：写了就是词频，没写（或是 Rime 的 key=value 列）为空。
// ParseCodedImportLine 没写权重时回填 default_weight，传 -1 才分得出「没写」。
bool ParseImportLineFrequency(const std::string &line, std::string &word, std::string &code,
                              std::optional<double> &frequency, std::string &message)
{
    int weight = -1;
    if (!Validation::ParseCodedImportLine(line, word, code, weight, message, -1))
        return false;
    frequency = weight >= 0 ? std::optional<double>(weight) : std::nullopt;
    return true;
}

// 一行：词语[<Tab>读音[<Tab>权重]]。只有一列时自动注音。
bool ParseLatinImportLine(const std::string &line, LatinImportLine &parsed, std::string &message)
{
    if (line.find('\t') == std::string::npos)
    {
        const auto begin = line.find_first_not_of(' ');
        const auto end = line.find_last_not_of(' ');
        parsed.word = begin == std::string::npos ? std::string{} : line.substr(begin, end - begin + 1);
        parsed.reading.clear();
        parsed.frequency.reset();
        if (parsed.word.empty())
        {
            message = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2baa0035);
            return false;
        }
        return true;
    }
    return ParseImportLineFrequency(line, parsed.word, parsed.reading, parsed.frequency, message);
}

// 设置页拼音类导入的权重：同一份文件里的词频一起排名次换算（见 MapImportFrequencies），
// 拼音词条和分流出去的字母词共用一套名次。keep_weights 是备份恢复：导出的权重原样写回。
template <typename... Lists> void AssignImportWeights(bool keep_weights, Lists &...lists)
{
    std::vector<std::optional<double>> frequencies;
    (
        [&frequencies](auto &list) {
            for (const auto &line : list)
                frequencies.push_back(line.frequency);
        }(lists),
        ...);
    const std::vector<int> mapped = Validation::MapImportFrequencies(frequencies);
    size_t index = 0;
    (
        [&](auto &list) {
            for (auto &line : list)
            {
                line.weight = keep_weights
                                  ? static_cast<int>(line.frequency.value_or(Validation::kDefaultPinyinImportWeight))
                                  : mapped[index];
                ++index;
            }
        }(lists),
        ...);
}

// 规范、校验后整批写进词库和日志（一个事务）。结果计进三个计数。
void ImportLatinLines(const std::vector<LatinImportLine> &lines, int &inserted, int &skipped,
                      const std::function<void(int, const std::string &)> &append_error)
{
    std::vector<user_dictionary::UserLatinWord> words;
    std::vector<int> line_numbers;
    for (const auto &line : lines)
    {
        std::string message;
        const auto entry = ResolveLatinEntry(line.word, line.reading, message);
        if (!entry)
        {
            append_error(line.line_no, message);
            continue;
        }
        words.push_back({entry->key, entry->value, (std::max)(0, line.weight), entry->exact_only});
        line_numbers.push_back(line.line_no);
    }
    if (words.empty())
        return;
    const auto results =
        user_dictionary::add_user_latin_words(MainDictionaryPath(), user_dictionary::default_user_db_path(), words);
    for (std::size_t i = 0; i < results.size(); ++i)
    {
        switch (results[i])
        {
        case user_dictionary::LatinWordWrite::Written:
            ++inserted;
            break;
        case user_dictionary::LatinWordWrite::Exists:
            ++skipped;
            break;
        default:
            append_error(line_numbers[i], msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e92dc225));
            break;
        }
    }
}

json::object ImportLatin(const json::object &request)
{
    std::string content = StringValue(request, "content");
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB && static_cast<unsigned char>(content[2]) == 0xBF)
        content.erase(0, 3);
    if (content.find_first_not_of(" \t\r\n") == std::string::npos)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_fc15ad62));

    int inserted = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> error_details;
    const auto append_error = [&](int line_no, const std::string &detail) {
        ++failed;
        if (error_details.size() < 5)
            error_details.push_back(
                std::string(msime::i18n::tr(msime::i18n::StringId::candidate_s_f495347d)) + std::to_string(line_no) +
                std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7f9c94e0)) + detail);
    };

    std::vector<LatinImportLine> lines;
    std::istringstream stream(content);
    std::string line;
    int line_no = 0;
    bool in_yaml_header = false;
    while (std::getline(stream, line))
    {
        ++line_no;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (Validation::ShouldSkipImportLine(line, in_yaml_header))
            continue;
        LatinImportLine parsed;
        parsed.line_no = line_no;
        std::string message;
        if (!ParseLatinImportLine(line, parsed, message))
        {
            append_error(line_no, message);
            continue;
        }
        lines.push_back(std::move(parsed));
    }
    AssignImportWeights(false, lines);
    ImportLatinLines(lines, inserted, skipped, append_error);
    return SummarizeImport(inserted, skipped, failed, error_details);
}

json::object QueryLatin(const json::object &request)
{
    std::string code;
    for (const unsigned char ch : StringValue(request, "code"))
    {
        if (ch == '\'' || ch == ' ')
            continue;
        if (!std::isalpha(ch))
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8d217546));
        code.push_back(static_cast<char>(std::tolower(ch)));
    }
    if (code.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8d217546));

    std::string error;
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e5517bb3)) + error);
    // 还没有这张表的旧词库：没有字母词，不是错误。
    Stmt exists = Prepare(db.get(), "SELECT 1 FROM sqlite_master WHERE type='table' AND name='latin_words'", error);
    if (!exists)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
    if (sqlite3_step(exists.get()) != SQLITE_ROW)
    {
        json::object result = Result(true, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_ad3b5612));
        result["hasMore"] = false;
        result["offset"] = 0;
        result["total"] = 0;
        return result;
    }
    exists.reset();
    std::string upper = code;
    ++upper.back(); // 只有 a-z，加一就是前缀的上界
    const std::string from_where = "FROM latin_words WHERE replace(\"key\",'''','')>=?1 AND "
                                   "replace(\"key\",'''','')<?2";
    bool total_ok = true;
    const std::optional<int64_t> total = PageTotal(db.get(), from_where, {code, upper}, request, error, total_ok);
    if (!total_ok)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
    Stmt stmt = Prepare(db.get(),
                        "SELECT \"key\",\"value\",\"weight\" " + from_where +
                            " ORDER BY CASE WHEN replace(\"key\",'''','')=?1 THEN 0 ELSE 1 END,\"weight\" DESC,\"key\","
                            "\"value\"" +
                            Paging::Sql(request),
                        error);
    if (!stmt || !BindText(stmt.get(), 1, code) || !BindText(stmt.get(), 2, upper))
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
    return Paging::Read(stmt.get(), request, false, total);
}

json::object MutateLatin(const json::object &request)
{
    const std::string action = StringValue(request, "action");
    const std::string journal = user_dictionary::default_user_db_path();
    const auto old_key = [&]() {
        // 表格里显示的就是规范好的键；仍按词重新规范一遍，旧版导出、手改过的写法也认。
        const std::string old_code = StringValue(request, "oldCode");
        std::string message;
        const auto entry = quanpin::parse_latin_entry(StringValue(request, "oldWord"), old_code, message);
        return entry ? entry->key : old_code;
    };
    if (action == "delete")
    {
        switch (user_dictionary::delete_user_latin_word(MainDictionaryPath(), journal, old_key(),
                                                        StringValue(request, "oldWord")))
        {
        case user_dictionary::LatinWordWrite::Written:
            NotifyImeServerClearDictCache();
            return Result(true, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_ab3eab15));
        case user_dictionary::LatinWordWrite::Missing:
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e11e71c0));
        default:
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_72250c59));
        }
    }
    if (action != "create" && action != "update")
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fedca630));

    std::string message;
    const auto entry = ResolveLatinEntry(StringValue(request, "word"), StringValue(request, "code"), message);
    if (!entry)
        return Result(false, message);
    const user_dictionary::UserLatinWord word{entry->key, entry->value, (std::max)(0, IntValue(request, "weight", 10)),
                                              entry->exact_only};
    if (action == "create")
    {
        switch (user_dictionary::add_user_latin_words(MainDictionaryPath(), journal, {word}).front())
        {
        case user_dictionary::LatinWordWrite::Written:
            NotifyImeServerClearDictCache();
            return Result(true, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2f8d2145));
        case user_dictionary::LatinWordWrite::Exists:
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_6b221c3d));
        default:
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_ca0f83a0));
        }
    }
    switch (user_dictionary::update_user_latin_word(MainDictionaryPath(), journal, old_key(),
                                                    StringValue(request, "oldWord"), word))
    {
    case user_dictionary::LatinWordWrite::Written:
        NotifyImeServerClearDictCache();
        return Result(true, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_654b6a1f));
    case user_dictionary::LatinWordWrite::Exists:
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_38016a0f));
    case user_dictionary::LatinWordWrite::Missing:
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_041490d5));
    default:
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_9abb4650));
    }
}

json::object ExportLatin()
{
    const auto words = user_dictionary::user_latin_words(user_dictionary::default_user_db_path());
    if (words.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_65fea63d));
    std::ostringstream content;
    for (const auto &word : words)
        content << SanitizeExportField(word.value) << '\t' << SanitizeExportField(word.key) << '\t' << word.weight
                << '\n';
    json::object result =
        Result(true, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_0d1ea2df)) +
                         std::to_string(words.size()) +
                         std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_591014c8)));
    result["content"] = content.str();
    result["filename"] = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_060dd56b);
    result["entryCount"] = words.size();
    return result;
}

json::object HandleLatin(const json::object &request)
{
    const std::string action = StringValue(request, "action");
    if (action == "query")
        return QueryLatin(request);
    // 字母词页的「批量导入」与下方「按词导入（自动注音）」走同一条路：一列的行自动注音。
    if (action == "import" || action == "importHans")
        return ImportLatin(request);
    if (action == "export")
        return ExportLatin();
    return MutateLatin(request);
}

json::object ImportChinese(const json::object &request)
{
    std::string content = StringValue(request, "content");
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB && static_cast<unsigned char>(content[2]) == 0xBF)
        content.erase(0, 3);

    if (content.find_first_not_of(" \t\r\n") == std::string::npos)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_fc15ad62));

    std::string error;
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e5517bb3)) + error);

    int inserted = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> error_details;
    const auto append_error = [&](int line_no, const std::string &detail) {
        ++failed;
        if (error_details.size() < 5)
            error_details.push_back(
                std::string(msime::i18n::tr(msime::i18n::StringId::candidate_s_f495347d)) + std::to_string(line_no) +
                std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7f9c94e0)) + detail);
    };

    // 含英文字母的词（Rime 词库里混着的 T恤、卡拉OK）按字母词导入：它们不是拼音表的词，拼音表也
    // 存不下（T 不是音节；写成 te'xu 硬塞进去，txu 反而打不出来）。拼音这批提交之后再写：字母词另开
    // 连接和事务，不能等在这批的写锁后面。
    // 权重要看整份文件的词频名次才定得下来，所以先读完全部行，再写库。
    std::vector<PinyinImportLine> pinyin_lines;
    std::vector<LatinImportLine> latin_lines;
    std::istringstream stream(content);
    std::string line;
    int line_no = 0;
    bool in_yaml_header = false;
    while (std::getline(stream, line))
    {
        ++line_no;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (Validation::ShouldSkipImportLine(line, in_yaml_header))
            continue;

        std::string word, code;
        std::optional<double> frequency;
        std::string message;
        if (!ParseImportLineFrequency(line, word, code, frequency, message))
        {
            append_error(line_no, message);
            continue;
        }
        if (quanpin::contains_latin_letter(word))
            latin_lines.push_back({line_no, std::move(word), std::move(code), frequency});
        else
            pinyin_lines.push_back({line_no, std::move(word), std::move(code), frequency});
    }
    AssignImportWeights(BoolValue(request, "keepWeights"), pinyin_lines, latin_lines);

    sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
    for (const auto &entry : pinyin_lines)
    {
        quanpin::Segments segments;
        std::string key;
        std::string message;
        if (!ValidateChineseEntry("quanpin", entry.code, entry.word, segments, key, message))
        {
            append_error(entry.line_no, message);
            continue;
        }
        if (ChineseExists(db.get(), segments, key, entry.word))
        {
            ++skipped;
            continue;
        }
        if (!InsertChineseWord(db.get(), segments, key, entry.word, entry.weight, message))
        {
            append_error(entry.line_no,
                         std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8b046d23)) + message);
            continue;
        }
        ++inserted;
    }
    sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr);
    ImportLatinLines(latin_lines, inserted, skipped, append_error);

    return SummarizeImport(inserted, skipped, failed, error_details);
}

json::object ImportHans(const json::object &request)
{
    std::string content = StringValue(request, "content");
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB && static_cast<unsigned char>(content[2]) == 0xBF)
        content.erase(0, 3);

    if (content.find_first_not_of(" \t\r\n") == std::string::npos)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_fc15ad62));

    Pinyin::Pinyin *annotator = HanziPinyin::Engine();
    if (annotator == nullptr)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_a5a85871));
    if (!annotator->initialized())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e0bfbd5d));

    std::string error;
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e5517bb3)) + error);

    // 纯汉字名单只有位置没有词频：一律最低档。
    constexpr int kDefaultWeight = Validation::kMinImportWeight;
    int inserted = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> error_details;
    const auto append_error = [&](int line_no, const std::string &detail) {
        ++failed;
        if (error_details.size() < 5)
            error_details.push_back(
                std::string(msime::i18n::tr(msime::i18n::StringId::candidate_s_f495347d)) + std::to_string(line_no) +
                std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7f9c94e0)) + detail);
    };

    sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
    std::istringstream stream(content);
    std::string line;
    int line_no = 0;
    while (std::getline(stream, line))
    {
        ++line_no;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const auto begin = line.find_first_not_of(" \t");
        if (begin == std::string::npos)
            continue;
        const auto end = line.find_last_not_of(" \t");
        const std::string word = line.substr(begin, end - begin + 1);

        std::string code;
        std::string message;
        if (!AnnotateHansToPinyin(word, code, message))
        {
            append_error(line_no, message);
            continue;
        }

        quanpin::Segments segments;
        std::string key;
        if (!ValidateChineseEntry("quanpin", code, word, segments, key, message))
        {
            append_error(line_no, message);
            continue;
        }
        if (ChineseExists(db.get(), segments, key, word))
        {
            ++skipped;
            continue;
        }
        if (!InsertChineseWord(db.get(), segments, key, word, kDefaultWeight, message))
        {
            append_error(line_no,
                         std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8b046d23)) + message);
            continue;
        }
        ++inserted;
    }
    sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr);

    return SummarizeImport(inserted, skipped, failed, error_details);
}

// ---- 种子词库 ----
// 词条记在用户日志的 seed_entries，与个人日志分开；查询用的主库拼音表和 latin_words 由
// user_dictionary::reconcile_seed_dictionaries 对齐。写操作都在一个事务里：日志附加为 seed_journal，
// 改完来源或词条后对账，再提交。

constexpr const char *kSeedJournal = "seed_journal";

// 种子词条列表只列用户没删掉的词（别名 e，表在用户日志的默认 schema 下）。删掉的拼音词在个人日志留墓碑：
// 同步时远端的旧副本会按并集把 seed_entries 的行带回来，靠墓碑把它挡在列表和计数之外，也挡在主库之外。
constexpr const char *kSeedEntryVisibleSql =
    "NOT (e.dictionary='pinyin' AND EXISTS(SELECT 1 FROM user_dictionary_operations o WHERE o.dictionary='pinyin' "
    "AND o.key=e.key AND o.value=e.value AND o.operation='delete'))";

std::string NewDictionarySourceId()
{
    GUID guid{};
    if (FAILED(CoCreateGuid(&guid)))
        return {};
    char text[37]{};
    std::snprintf(text, sizeof(text), "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                  static_cast<unsigned long>(guid.Data1), guid.Data2, guid.Data3, guid.Data4[0], guid.Data4[1],
                  guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
    return text;
}

// 打开主库、附加日志、开写事务。失败时 error 带原因，连接已回滚。
Db BeginSeedTransaction(std::string &error)
{
    const std::string journal_path = user_dictionary::default_user_db_path();
    if (!user_dictionary::ensure_user_database(journal_path))
    {
        error = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e9328beb);
        return {};
    }
    Db db = OpenDatabase("msime.db", error);
    if (!db)
    {
        error = std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e5517bb3)) + error;
        return {};
    }
    Stmt attach = Prepare(db.get(), std::string("ATTACH DATABASE ?1 AS ") + kSeedJournal, error);
    if (!attach || !BindText(attach.get(), 1, journal_path) || sqlite3_step(attach.get()) != SQLITE_DONE)
    {
        error = std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fb5986bf)) +
                std::string(sqlite3_errmsg(db.get()));
        return {};
    }
    attach.reset();
    if (sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK ||
        sqlite3_exec(db.get(), user_dictionary::kSeedMaterializedTableSql, nullptr, nullptr, nullptr) != SQLITE_OK)
    {
        error = sqlite3_errmsg(db.get());
        (void)sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        return {};
    }
    return db;
}

// 对账并提交。失败时回滚，error 带原因。
bool CommitSeedTransaction(sqlite3 *db, std::string &error)
{
    if (!user_dictionary::reconcile_seed_dictionaries(db, kSeedJournal, error) ||
        sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK)
    {
        if (error.empty())
            error = sqlite3_errmsg(db);
        (void)sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
        return false;
    }
    return true;
}

// 导入时逐条判断一个词进不进这个来源，语句只准备一次（一个来源动辄几十万条）。
class SeedEntryWriter
{
  public:
    SeedEntryWriter(sqlite3 *db, std::string source_id) : db_(db), source_id_(std::move(source_id))
    {
        std::string error;
        personal_pinyin_ = Prepare(db,
                                   "SELECT 1 FROM seed_journal.user_dictionary_operations "
                                   "WHERE dictionary='pinyin' AND key=?1 AND value=?2 LIMIT 1",
                                   error);
        personal_latin_ =
            Prepare(db, "SELECT 1 FROM seed_journal.user_latin_words WHERE key=?1 AND value=?2 LIMIT 1", error);
        marked_ =
            Prepare(db, "SELECT 1 FROM main.seed_materialized WHERE dictionary=?1 AND key=?2 AND value=?3", error);
        insert_ = Prepare(db,
                          "INSERT OR IGNORE INTO seed_journal.seed_entries"
                          "(source_id,dictionary,key,value,weight,exact_only) VALUES(?1,?2,?3,?4,?5,?6)",
                          error);
    }

    bool Ready() const
    {
        return personal_pinyin_ && personal_latin_ && marked_ && insert_;
    }

    enum class Outcome
    {
        Added,
        Skipped,
        Failed,
    };

    // 用户日志里已有这个词（个人词条，或用户删掉留下的墓碑）就不收：既不复活删掉的词，也不抢个人词条。
    // 主库里已有、又不是种子层插的（出厂词条）也不收；是别的来源插的就一并记进这个来源。
    Outcome Add(const char *dictionary, const std::string &key, const std::string &value, int weight, bool exact_only,
                bool exists_in_main)
    {
        const bool latin = std::string(dictionary) == "latin";
        sqlite3_stmt *personal = latin ? personal_latin_.get() : personal_pinyin_.get();
        if (Exists(personal, {key, value}))
            return Outcome::Skipped;
        if (exists_in_main && !Exists(marked_.get(), {dictionary, key, value}))
            return Outcome::Skipped;
        sqlite3_stmt *insert = insert_.get();
        const bool ok =
            BindText(insert, 1, source_id_) && BindText(insert, 2, dictionary) && BindText(insert, 3, key) &&
            BindText(insert, 4, value) && sqlite3_bind_int(insert, 5, (std::max)(0, weight)) == SQLITE_OK &&
            sqlite3_bind_int(insert, 6, exact_only ? 1 : 0) == SQLITE_OK && sqlite3_step(insert) == SQLITE_DONE;
        sqlite3_reset(insert);
        if (!ok)
            return Outcome::Failed;
        // 同一个文件里重复的词条只记一次。
        return sqlite3_changes(db_) > 0 ? Outcome::Added : Outcome::Skipped;
    }

  private:
    bool Exists(sqlite3_stmt *stmt, std::initializer_list<std::string> values)
    {
        int index = 1;
        bool bound = true;
        for (const auto &value : values)
            bound = bound && BindText(stmt, index++, value);
        const bool found = bound && sqlite3_step(stmt) == SQLITE_ROW;
        sqlite3_reset(stmt);
        return found;
    }

    sqlite3 *db_;
    std::string source_id_;
    Stmt personal_pinyin_;
    Stmt personal_latin_;
    Stmt marked_;
    Stmt insert_;
};

bool LatinWordExists(sqlite3 *db, const std::string &key, const std::string &value)
{
    std::string error;
    Stmt exists_table =
        Prepare(db, "SELECT 1 FROM main.sqlite_master WHERE type='table' AND name='latin_words'", error);
    if (!exists_table || sqlite3_step(exists_table.get()) != SQLITE_ROW)
        return false;
    Stmt stmt = Prepare(db, "SELECT 1 FROM main.latin_words WHERE key=?1 AND value=?2 LIMIT 1", error);
    return stmt && BindText(stmt.get(), 1, key) && BindText(stmt.get(), 2, value) &&
           sqlite3_step(stmt.get()) == SQLITE_ROW;
}

json::object ListDictionarySources()
{
    const std::string path = user_dictionary::default_user_db_path();
    json::object result = Result(true, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_eabbc2c9));
    result["sources"] = json::array{};
    if (!std::filesystem::exists(string_to_wstring(path)))
        return result;
    if (!user_dictionary::ensure_user_database(path))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e9328beb));
    std::string error;
    Db db = OpenUserDatabaseReadOnly(path, error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fb5986bf)) + error);
    Stmt stmt = Prepare(db.get(),
                        std::string("SELECT id,name,format,enabled,"
                                    "(SELECT COUNT(*) FROM seed_entries e WHERE e.source_id=s.id AND ") +
                            kSeedEntryVisibleSql +
                            ") "
                            "FROM dictionary_sources s WHERE deleted=0 ORDER BY created_at DESC,name,id",
                        error);
    if (!stmt)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_10cf6b7c)) + error);
    auto &sources = result["sources"].as_array();
    int status = SQLITE_ROW;
    while ((status = sqlite3_step(stmt.get())) == SQLITE_ROW)
    {
        const auto text = [&](int column) {
            const unsigned char *value = sqlite3_column_text(stmt.get(), column);
            return value ? std::string(reinterpret_cast<const char *>(value)) : std::string{};
        };
        sources.push_back({{"id", text(0)},
                           {"name", text(1)},
                           {"format", text(2)},
                           {"enabled", sqlite3_column_int(stmt.get(), 3) != 0},
                           {"entryCount", sqlite3_column_int64(stmt.get(), 4)}});
    }
    if (status != SQLITE_DONE)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_10cf6b7c)) +
                                 std::string(sqlite3_errmsg(db.get())));
    return result;
}

json::object QueryDictionarySourceEntries(const json::object &request)
{
    const std::string source_id = StringValue(request, "sourceId");
    if (source_id.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7975a65f));
    const std::string path = user_dictionary::default_user_db_path();
    if (!std::filesystem::exists(string_to_wstring(path)) || !user_dictionary::ensure_user_database(path))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_1e9ebe6b));
    std::string error;
    Db db = OpenUserDatabaseReadOnly(path, error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fb5986bf)) + error);
    // 用户在设置页改过权重的词显示改后的权重（个人日志里那条才是生效的值）。
    Stmt stmt = Prepare(db.get(),
                        std::string("SELECT e.key,e.value,COALESCE((SELECT o.weight FROM user_dictionary_operations o "
                                    "WHERE e.dictionary='pinyin' AND o.dictionary='pinyin' AND o.key=e.key AND "
                                    "o.value=e.value AND o.operation='upsert' AND "
                                    "(o.user_inserted<>0 OR o.weight_edited<>0)),e.weight) "
                                    "FROM seed_entries e WHERE e.source_id=?1 AND ") +
                            kSeedEntryVisibleSql + " ORDER BY e.dictionary DESC,e.key,e.value" + Paging::Sql(request),
                        error);
    if (!stmt || !BindText(stmt.get(), 1, source_id))
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_10cf6b7c)) + error);
    std::optional<int64_t> total;
    if (Paging::WantsTotal(request))
    {
        Stmt count = Prepare(
            db.get(),
            std::string("SELECT COUNT(*) FROM seed_entries e WHERE e.source_id=?1 AND ") + kSeedEntryVisibleSql, error);
        if (!count || !BindText(count.get(), 1, source_id) || sqlite3_step(count.get()) != SQLITE_ROW)
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_10cf6b7c)) +
                                     std::string(sqlite3_errmsg(db.get())));
        total = sqlite3_column_int64(count.get(), 0);
    }
    return Paging::Read(stmt.get(), request, false, total);
}

// 启用、停用、删除来源：只改日志里的来源和词条，主库交给对账。
json::object SetDictionarySourceState(const json::object &request, bool remove)
{
    const std::string source_id = StringValue(request, "sourceId");
    if (source_id.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7975a65f));
    const bool enable = !remove && BoolValue(request, "enabled");
    std::string error;
    Db db = BeginSeedTransaction(error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7c206ddd)) + error);
    const auto fail = [&](const std::string &message) {
        (void)sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        return Result(false, message);
    };
    const auto run = [&](const char *sql) {
        Stmt stmt = Prepare(db.get(), sql, error);
        return stmt && BindText(stmt.get(), 1, source_id) && sqlite3_step(stmt.get()) == SQLITE_DONE;
    };

    Stmt source = Prepare(db.get(), "SELECT 1 FROM seed_journal.dictionary_sources WHERE id=?1 AND deleted=0", error);
    if (!source || !BindText(source.get(), 1, source_id) || sqlite3_step(source.get()) != SQLITE_ROW)
        return fail(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d467f2ff));
    source.reset();

    if (remove)
    {
        // 只属于这个来源的词，自动调频留下的行一并清掉：来源删了，词就不该再被调频记录带回来。
        // 用户亲手加过、改过权重的行是个人词条，保留。
        if (!run("DELETE FROM seed_journal.user_dictionary_operations WHERE dictionary='pinyin' AND "
                 "operation='upsert' AND user_inserted=0 AND weight_edited=0 AND "
                 "EXISTS(SELECT 1 FROM seed_journal.seed_entries e WHERE e.source_id=?1 AND e.dictionary='pinyin' "
                 "AND e.key=user_dictionary_operations.key AND e.value=user_dictionary_operations.value) AND "
                 "NOT EXISTS(SELECT 1 FROM seed_journal.seed_entries e WHERE e.source_id<>?1 AND "
                 "e.dictionary='pinyin' AND e.key=user_dictionary_operations.key AND "
                 "e.value=user_dictionary_operations.value)") ||
            !run("DELETE FROM seed_journal.seed_entries WHERE source_id=?1") ||
            !run("UPDATE seed_journal.dictionary_sources SET enabled=0,deleted=1,updated_at=unixepoch() "
                 "WHERE id=?1"))
            return fail(std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_1288ef78)) +
                        std::string(sqlite3_errmsg(db.get())));
    }
    else
    {
        Stmt update =
            Prepare(db.get(),
                    "UPDATE seed_journal.dictionary_sources SET enabled=?2,updated_at=unixepoch() WHERE id=?1", error);
        if (!update || !BindText(update.get(), 1, source_id) ||
            sqlite3_bind_int(update.get(), 2, enable ? 1 : 0) != SQLITE_OK || sqlite3_step(update.get()) != SQLITE_DONE)
            return fail(std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7c206ddd)) +
                        std::string(sqlite3_errmsg(db.get())));
    }
    if (!CommitSeedTransaction(db.get(), error))
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7c206ddd)) + error);
    NotifyImeServerClearDictCache();
    return Result(true, remove   ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_b5ff41f7)
                        : enable ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_563a402f)
                                 : msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd0c2d79));
}

// 导入其他输入法的词库（Rime、LibIME）为独立的种子词库。
// 文件由设置窗口选好后把路径交过来，在这里读：整套词库动辄几十万条，不经消息通道搬内容。
// 解析见 foreign_dictionary.cpp；读音校验和自动注音与「批量导入」相同，但词条记进种子词库，不进个人日志。
// 外来词频与本词库不在一个量级，只取它在文件里的名次换算成权重（MapImportFrequencies）；
// 没写词频的词条一律最低档。
json::object ImportForeign(const json::object &request)
{
    const std::string format = StringValue(request, "format");
    if (!ForeignDictionary::FindFormat(format))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_1ab8ec6e));
    const std::string path = StringValue(request, "path");
    if (path.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_84b0ffb2));
    std::string name = StringValue(request, "name");
    if (name.empty())
    {
        const auto stem = std::filesystem::path(string_to_wstring(path)).stem().u8string();
        name.assign(reinterpret_cast<const char *>(stem.data()), stem.size());
    }
    if (name.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8dde4dd9));
    if (HelpcodeUtils::count_utf8_chars(name) > 80)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_37eace5f));

    std::string bytes;
    {
        std::error_code size_error;
        const std::filesystem::path file(string_to_wstring(path));
        const auto size = std::filesystem::file_size(file, size_error);
        // 已知最大的外部词库也只有几十 MB；再大只会是选错了文件。
        constexpr std::uintmax_t kMaxFileSize = 512ull * 1024 * 1024;
        if (size_error)
            return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_901273eb));
        if (size > kMaxFileSize)
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2a7fcca3));
        std::ifstream stream(file, std::ios::binary);
        if (!stream)
            return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_901273eb));
        bytes.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
    }
    if (bytes.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_fc15ad62));

    std::vector<ForeignDictionary::Entry> entries;
    std::string parse_error;
    if (!ForeignDictionary::Parse(format, bytes, entries, parse_error))
        return Result(false, parse_error);
    bytes.clear();
    bytes.shrink_to_fit();
    if (entries.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_936367f6));

    const std::string source_id = NewDictionarySourceId();
    if (source_id.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_446464cf));
    std::string error;
    Db db = BeginSeedTransaction(error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d83bc76a)) + error);
    const auto fail = [&](const std::string &message) {
        (void)sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        return Result(false, message);
    };
    {
        Stmt create =
            Prepare(db.get(), "INSERT INTO seed_journal.dictionary_sources(id,name,format) VALUES(?1,?2,?3)", error);
        if (!create || !BindText(create.get(), 1, source_id) || !BindText(create.get(), 2, name) ||
            !BindText(create.get(), 3, format) || sqlite3_step(create.get()) != SQLITE_DONE)
            return fail(std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_48000924)) +
                        std::string(sqlite3_errmsg(db.get())));
    }
    SeedEntryWriter writer(db.get(), source_id);
    if (!writer.Ready())
        return fail(std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d83bc76a)) +
                    std::string(sqlite3_errmsg(db.get())));

    std::vector<std::optional<double>> frequencies;
    frequencies.reserve(entries.size());
    for (const auto &entry : entries)
        frequencies.push_back(entry.frequency);
    const std::vector<int> weights = Validation::MapImportFrequencies(frequencies);

    int inserted = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> error_details;
    const auto append_error = [&](int index, const std::string &detail) {
        ++failed;
        if (error_details.size() < 5)
            error_details.push_back(
                std::string(msime::i18n::tr(msime::i18n::StringId::candidate_s_f495347d)) + std::to_string(index) +
                std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8f7cbe6b)) + detail);
    };

    // 含英文字母的词（T恤、卡拉OK）按字母词导入并自动注音，理由同 ImportChinese。
    std::vector<LatinImportLine> latin_lines;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        const int index = static_cast<int>(i + 1);
        const ForeignDictionary::Entry &entry = entries[i];
        if (quanpin::contains_latin_letter(entry.word))
        {
            latin_lines.push_back({index, entry.word, std::string(), entry.frequency, weights[i]});
            continue;
        }

        // 文件里的读音不可用（没给、是简拼、音节数对不上）时，纯汉字词改用自动注音。
        quanpin::Segments segments;
        std::string key;
        std::string message;
        bool valid =
            !entry.pinyin.empty() && ValidateChineseEntry("quanpin", entry.pinyin, entry.word, segments, key, message);
        if (!valid && IsPureHanPhrase(entry.word))
        {
            std::string annotated;
            std::string annotate_message;
            if (AnnotateHansToPinyin(entry.word, annotated, annotate_message))
                valid = ValidateChineseEntry("quanpin", annotated, entry.word, segments, key, message);
            else if (message.empty())
                message = annotate_message;
        }
        if (!valid)
        {
            append_error(index, entry.word + "：" +
                                    (message.empty()
                                         ? std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fa71fb37))
                                         : message));
            continue;
        }
        switch (writer.Add("pinyin", key, entry.word, weights[i], false,
                           ChineseExists(db.get(), segments, key, entry.word)))
        {
        case SeedEntryWriter::Outcome::Added:
            ++inserted;
            break;
        case SeedEntryWriter::Outcome::Skipped:
            ++skipped;
            break;
        case SeedEntryWriter::Outcome::Failed:
            return fail(std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_4290d40c)) +
                        std::string(sqlite3_errmsg(db.get())));
        }
    }
    for (const auto &line : latin_lines)
    {
        std::string message;
        const auto entry = ResolveLatinEntry(line.word, line.reading, message);
        if (!entry)
        {
            append_error(line.line_no, message);
            continue;
        }
        switch (writer.Add("latin", entry->key, entry->value, line.weight, entry->exact_only,
                           LatinWordExists(db.get(), entry->key, entry->value)))
        {
        case SeedEntryWriter::Outcome::Added:
            ++inserted;
            break;
        case SeedEntryWriter::Outcome::Skipped:
            ++skipped;
            break;
        case SeedEntryWriter::Outcome::Failed:
            return fail(std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_4290d40c)) +
                        std::string(sqlite3_errmsg(db.get())));
        }
    }
    // 一条都没收进来就不留下空来源。
    if (inserted == 0)
    {
        (void)sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        return SummarizeImport(inserted, skipped, failed, error_details);
    }
    if (!CommitSeedTransaction(db.get(), error))
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_4290d40c)) + error);

    json::object result = SummarizeImport(inserted, skipped, failed, error_details);
    result["sourceId"] = source_id;
    result["sourceName"] = name;
    return result;
}

// 纯汉字词组 -> 五笔码的导入。与 ImportHans 同构，差别只在码从哪来：
// 拼音走 cpp-pinyin 注音，五笔走所选那一版码表的单字码，按（三版共用的）词组取码规则组合。
json::object ImportHansWubi(const json::object &request, const WubiTable &wubi)
{
    std::string content = StringValue(request, "content");
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB && static_cast<unsigned char>(content[2]) == 0xBF)
        content.erase(0, 3);
    if (content.find_first_not_of(" \t\r\n") == std::string::npos)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_fc15ad62));

    std::string error;
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_0d1ce48f)) + error);

    if (!WubiTableExists(db.get(), wubi))
        return Result(false, MissingWubiTableMessage(wubi));
    Validation::WubiCharCodes char_codes;
    if (!LoadWubiCharCodes(db.get(), wubi, char_codes, error))
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_0840d143)) + error);
    if (char_codes.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8cc12346));

    const std::string table = std::string("\"") + wubi.table + "\"";
    Stmt insert =
        Prepare(db.get(),
                "INSERT INTO " + table + "(key,value,weight) SELECT ?1,?2,?3 WHERE NOT EXISTS (SELECT 1 FROM " + table +
                    " WHERE key=?1 AND value=?2)",
                error);
    if (!insert)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_24b12b3a)) + error);

    constexpr int kWeight = Validation::kDefaultWubiImportWeight;
    int inserted = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> error_details;
    const auto append_error = [&](int line_no, const std::string &detail) {
        ++failed;
        if (error_details.size() < 5)
            error_details.push_back(
                std::string(msime::i18n::tr(msime::i18n::StringId::candidate_s_f495347d)) + std::to_string(line_no) +
                std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7f9c94e0)) + detail);
    };

    sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
    std::istringstream stream(content);
    std::string line;
    int line_no = 0;
    while (std::getline(stream, line))
    {
        ++line_no;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        const auto begin = line.find_first_not_of(" \t");
        if (begin == std::string::npos)
            continue;
        const auto end = line.find_last_not_of(" \t");
        const std::string word = line.substr(begin, end - begin + 1);

        if (!IsPureHanPhrase(word, IsWubiComposableHan))
        {
            append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_1b02df62));
            continue;
        }
        const std::string code = Validation::ComposeWubiPhraseCode(word, char_codes);
        if (code.empty())
        {
            append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_09e9bb8d));
            continue;
        }

        sqlite3_reset(insert.get());
        sqlite3_clear_bindings(insert.get());
        const bool ok = BindText(insert.get(), 1, code) && BindText(insert.get(), 2, word) &&
                        sqlite3_bind_int(insert.get(), 3, kWeight) == SQLITE_OK &&
                        sqlite3_step(insert.get()) == SQLITE_DONE;
        if (!ok)
        {
            append_error(line_no, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8b046d23)) +
                                      std::string(sqlite3_errmsg(db.get())));
            continue;
        }
        if (sqlite3_changes(db.get()) == 0)
        {
            ++skipped;
            continue;
        }
        (void)user_dictionary::record_user_insert(user_dictionary::default_user_db_path(), wubi.kind, code, word,
                                                  kWeight);
        ++inserted;
    }
    sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr);

    return SummarizeImport(inserted, skipped, failed, error_details);
}

json::object MutateChinese(const json::object &request)
{
    const std::string mode = StringValue(request, "dictionary");
    const std::string action = StringValue(request, "action");
    const std::string code = StringValue(request, "code");
    const std::string word = StringValue(request, "word");
    const int weight = (std::max)(0, IntValue(request, "weight", 10));
    // 在拼音页新增含英文字母的词，按字母词加（见 ImportChinese）。改、删仍走拼音表：以前这样硬塞进
    // 拼音表的旧词条还得能删掉。
    if (action == "create" && quanpin::contains_latin_letter(word))
        return MutateLatin(request);
    quanpin::Segments segments;
    std::string key, error;
    if (!ValidateChineseEntry(mode, code, word, segments, key, error))
        return Result(false, error);
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e5517bb3)) + error);

    if (action == "create")
    {
        if (ChineseExists(db.get(), segments, key, word))
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_6b221c3d));
        if (!InsertChineseWord(db.get(), segments, key, word, weight, error))
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_1bd8bc7c)) + error);
        NotifyImeServerClearDictCache();
        return Result(true, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2f8d2145));
    }

    const std::string old_code = StringValue(request, "oldCode");
    const std::string old_word = StringValue(request, "oldWord");
    quanpin::Segments old_segments;
    std::string old_key;
    if (!ValidateChineseEntry(mode, old_code, old_word, old_segments, old_key, error))
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7faf4068)) + error);
    const std::string old_table = quanpin::build_table_name(old_segments);
    if (!ChineseExists(db.get(), old_segments, old_key, old_word))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_353c8555));

    if (action == "delete")
    {
        Stmt stmt = Prepare(db.get(), "DELETE FROM \"" + old_table + "\" WHERE key=?1 AND value=?2", error);
        if (!stmt || !BindText(stmt.get(), 1, old_key) || !BindText(stmt.get(), 2, old_word) ||
            sqlite3_step(stmt.get()) != SQLITE_DONE)
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2b5829a3)) +
                                     std::string(sqlite3_errmsg(db.get())));
        (void)user_dictionary::record_delete(user_dictionary::default_user_db_path(),
                                             user_dictionary::DictionaryKind::Pinyin, old_key, old_word);
        NotifyImeServerClearDictCache();
        return Result(true, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_ab3eab15));
    }

    if (action != "update")
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fedca630));
    if ((old_key != key || old_word != word) && ChineseExists(db.get(), segments, key, word))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_38016a0f));
    const std::string table = quanpin::build_table_name(segments);
    sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
    Stmt remove = Prepare(db.get(), "DELETE FROM \"" + old_table + "\" WHERE key=?1 AND value=?2", error);
    Stmt insert = Prepare(db.get(), "INSERT INTO \"" + table + "\"(key,jp,value,weight) VALUES(?1,?2,?3,?4)", error);
    const bool ok = remove && insert && BindText(remove.get(), 1, old_key) && BindText(remove.get(), 2, old_word) &&
                    sqlite3_step(remove.get()) == SQLITE_DONE && BindText(insert.get(), 1, key) &&
                    BindText(insert.get(), 2, quanpin::segments_to_jianpin(segments)) &&
                    BindText(insert.get(), 3, word) && sqlite3_bind_int(insert.get(), 4, weight) == SQLITE_OK &&
                    sqlite3_step(insert.get()) == SQLITE_DONE;
    sqlite3_exec(db.get(), ok ? "COMMIT" : "ROLLBACK", nullptr, nullptr, nullptr);
    if (ok)
    {
        const bool user_inserted = user_dictionary::is_user_inserted(
            user_dictionary::default_user_db_path(), user_dictionary::DictionaryKind::Pinyin, old_key, old_word);
        if (old_key != key || old_word != word)
            (void)user_dictionary::record_delete(user_dictionary::default_user_db_path(),
                                                 user_dictionary::DictionaryKind::Pinyin, old_key, old_word);
        if (user_inserted)
            (void)user_dictionary::record_user_insert(user_dictionary::default_user_db_path(),
                                                      user_dictionary::DictionaryKind::Pinyin, key, word, weight);
        else
            (void)user_dictionary::record_weight_edit(user_dictionary::default_user_db_path(),
                                                      user_dictionary::DictionaryKind::Pinyin, key, word, weight);
        NotifyImeServerClearDictCache();
    }
    return Result(ok, ok ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_654b6a1f)
                         : std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_9353e0ea)) +
                               std::string(sqlite3_errmsg(db.get())));
}

// ---- 种子词条的修改与删除 ----
// 种子词条本身只按来源整体启停，单条的删改落在用户日志里，与内置词库的删改同一套语义：
// 删除拼音词记墓碑（对账把它从主库撤下，重新导入、同步带回的副本也不会复活），修改即用户接管
// （MutateChinese 改主库并记权重）。来源里的那一行也跟着删掉或换成改后的词，列表才对得上。

struct SeedEntryRef
{
    std::string key;
    std::string value;
};

// 这一来源里这个词属于哪张表（'pinyin' / 'latin'），以及来源是否启用。schema 为空时查默认库。
struct SeedEntryInfo
{
    std::string dictionary;
    bool enabled = false;
};

std::optional<SeedEntryInfo> FindSeedEntry(sqlite3 *db, const std::string &schema, const std::string &source_id,
                                           const SeedEntryRef &entry)
{
    const std::string prefix = schema.empty() ? std::string() : schema + ".";
    std::string error;
    Stmt stmt = Prepare(db,
                        "SELECT e.dictionary,s.enabled FROM " + prefix + "seed_entries e JOIN " + prefix +
                            "dictionary_sources s ON s.id=e.source_id AND s.deleted=0 "
                            "WHERE e.source_id=?1 AND e.key=?2 AND e.value=?3 ORDER BY e.dictionary DESC LIMIT 1",
                        error);
    if (!stmt || !BindText(stmt.get(), 1, source_id) || !BindText(stmt.get(), 2, entry.key) ||
        !BindText(stmt.get(), 3, entry.value) || sqlite3_step(stmt.get()) != SQLITE_ROW)
        return std::nullopt;
    const unsigned char *dictionary = sqlite3_column_text(stmt.get(), 0);
    return SeedEntryInfo{dictionary ? reinterpret_cast<const char *>(dictionary) : "",
                         sqlite3_column_int(stmt.get(), 1) != 0};
}

json::object DeleteSeedEntries(const json::object &request, const std::vector<SeedEntryRef> &entries)
{
    const std::string source_id = StringValue(request, "sourceId");
    if (source_id.empty())
        return BatchResult(false, "没有选择种子词库", 0);
    if (entries.empty())
        return BatchResult(false, "没有选中要删除的条目", 0);
    const std::string journal = user_dictionary::default_user_db_path();

    // 先认出每条属于哪张表。字母词没有墓碑，用户加进个人字母词的那份要先删：
    // delete_user_latin_word 自己开连接写日志，必须在下面的写事务之前。
    std::vector<std::optional<SeedEntryInfo>> infos;
    {
        std::string error;
        if (!std::filesystem::exists(string_to_wstring(journal)) || !user_dictionary::ensure_user_database(journal))
            return BatchResult(false, "打开用户词库失败", entries.size());
        Db db = OpenUserDatabaseReadOnly(journal, error);
        if (!db)
            return BatchResult(false, "打开用户词库失败：" + error, entries.size());
        for (const auto &entry : entries)
            infos.push_back(FindSeedEntry(db.get(), {}, source_id, entry));
    }
    for (size_t i = 0; i < entries.size(); ++i)
    {
        if (infos[i] && infos[i]->dictionary == "latin")
            (void)user_dictionary::delete_user_latin_word(MainDictionaryPath(), journal, entries[i].key,
                                                          entries[i].value);
    }

    std::string error;
    Db db = BeginSeedTransaction(error);
    if (!db)
        return BatchResult(false, "删除失败：" + error, entries.size());
    const auto fail = [&](const std::string &message) {
        (void)sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        return BatchResult(false, message, entries.size());
    };
    Stmt remove = Prepare(db.get(),
                          "DELETE FROM seed_journal.seed_entries WHERE source_id=?1 AND dictionary=?2 AND key=?3 "
                          "AND value=?4",
                          error);
    // 与 user_dictionary::record_delete 写的墓碑相同；在同一个事务里写，对账才看得见。
    Stmt tombstone =
        Prepare(db.get(),
                "INSERT INTO seed_journal.user_dictionary_operations(dictionary,key,value,operation) "
                "VALUES('pinyin',?1,?2,'delete') ON CONFLICT(dictionary,key,value) DO UPDATE SET operation='delete',"
                "weight=0,display='',learning_count=0,last_learned_at=0,updated_at=unixepoch()",
                error);
    if (!remove || !tombstone)
        return fail("删除失败：" + error);

    size_t deleted = 0;
    size_t failed = 0;
    std::string first_error;
    for (size_t i = 0; i < entries.size(); ++i)
    {
        const SeedEntryRef &entry = entries[i];
        if (!infos[i])
        {
            ++failed;
            if (first_error.empty())
                first_error = "词条不存在或已被删除";
            continue;
        }
        const std::string &dictionary = infos[i]->dictionary;
        bool ok = BindText(remove.get(), 1, source_id) && BindText(remove.get(), 2, dictionary) &&
                  BindText(remove.get(), 3, entry.key) && BindText(remove.get(), 4, entry.value) &&
                  sqlite3_step(remove.get()) == SQLITE_DONE;
        sqlite3_reset(remove.get());
        if (ok && dictionary == "pinyin")
        {
            ok = BindText(tombstone.get(), 1, entry.key) && BindText(tombstone.get(), 2, entry.value) &&
                 sqlite3_step(tombstone.get()) == SQLITE_DONE;
            sqlite3_reset(tombstone.get());
            // 用户接管过（改过权重）的词已经不带种子标记，对账不会去撤它，这里直接从主库删。
            quanpin::Segments segments;
            std::string key;
            std::string message;
            if (ok && ValidateChineseEntry("quanpin", entry.key, entry.value, segments, key, message))
            {
                Stmt row = Prepare(db.get(),
                                   "DELETE FROM main.\"" + quanpin::build_table_name(segments) +
                                       "\" WHERE key=?1 AND value=?2",
                                   error);
                ok = !row || (BindText(row.get(), 1, entry.key) && BindText(row.get(), 2, entry.value) &&
                              sqlite3_step(row.get()) == SQLITE_DONE);
            }
        }
        if (!ok)
            return fail("删除失败，已回滚：" + std::string(sqlite3_errmsg(db.get())));
        ++deleted;
    }
    if (deleted > 0 && !CommitSeedTransaction(db.get(), error))
        return BatchResult(false, "删除失败，已回滚：" + error, entries.size());
    if (deleted == 0)
    {
        (void)sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
        return BatchResult(false, first_error, failed);
    }
    NotifyImeServerClearDictCache();
    if (failed == 0)
        return BatchResult(true, entries.size() == 1 ? "词条删除成功" : "已删除 " + std::to_string(deleted) + " 条词条",
                           0);
    return BatchResult(
        true, "已删除 " + std::to_string(deleted) + " 条词条，" + std::to_string(failed) + " 条未删除：" + first_error,
        failed);
}

json::object DeleteSeedEntries(const json::object &request)
{
    std::vector<SeedEntryRef> entries;
    if (StringValue(request, "action") == "delete")
    {
        entries.push_back({StringValue(request, "oldCode"), StringValue(request, "oldWord")});
    }
    else if (const auto *items = request.if_contains("entries"); items != nullptr && items->is_array())
    {
        for (const auto &item : items->as_array())
        {
            if (item.is_object())
                entries.push_back({StringValue(item.as_object(), "code"), StringValue(item.as_object(), "word")});
        }
    }
    return DeleteSeedEntries(request, entries);
}

json::object UpdateSeedEntry(const json::object &request)
{
    const std::string source_id = StringValue(request, "sourceId");
    if (source_id.empty())
        return Result(false, "没有选择种子词库");
    const SeedEntryRef old_entry{StringValue(request, "oldCode"), StringValue(request, "oldWord")};
    const std::string journal = user_dictionary::default_user_db_path();
    std::optional<SeedEntryInfo> info;
    {
        std::string error;
        if (std::filesystem::exists(string_to_wstring(journal)) && user_dictionary::ensure_user_database(journal))
        {
            Db db = OpenUserDatabaseReadOnly(journal, error);
            if (db)
                info = FindSeedEntry(db.get(), {}, source_id, old_entry);
        }
    }
    if (!info)
        return Result(false, "原词条不存在或已被删除");
    // 字母词没有墓碑，改了读音也挡不住旧词被对账或同步带回来。
    if (info->dictionary != "pinyin")
        return Result(false, "种子词库里的字母词不能修改，可以删除后到「字母词」页重新添加");
    // 停用的来源词条不在主库里，改了也无处生效。
    if (!info->enabled)
        return Result(false, "这个词库已停用，启用后才能修改词条");

    json::object single = request;
    single["dictionary"] = "quanpin";
    json::object result = MutateChinese(single);
    if (!result.at("ok").as_bool())
        return result;

    // 主库与个人日志已经改好；来源里的那一行换成改后的词，列表跟着变。这一步失败不影响词条生效。
    const std::string word = StringValue(request, "word");
    const int weight = (std::max)(0, IntValue(request, "weight", 10));
    quanpin::Segments segments;
    std::string key;
    std::string error;
    if (!ValidateChineseEntry("quanpin", StringValue(request, "code"), word, segments, key, error))
        return result;
    Db db = BeginSeedTransaction(error);
    if (!db)
        return result;
    Stmt remove = Prepare(db.get(),
                          "DELETE FROM seed_journal.seed_entries WHERE source_id=?1 AND dictionary='pinyin' AND "
                          "key=?2 AND value=?3",
                          error);
    Stmt insert = Prepare(db.get(),
                          "INSERT OR REPLACE INTO seed_journal.seed_entries"
                          "(source_id,dictionary,key,value,weight,exact_only) VALUES(?1,'pinyin',?2,?3,?4,0)",
                          error);
    const bool ok = remove && insert && BindText(remove.get(), 1, source_id) &&
                    BindText(remove.get(), 2, old_entry.key) && BindText(remove.get(), 3, old_entry.value) &&
                    sqlite3_step(remove.get()) == SQLITE_DONE && BindText(insert.get(), 1, source_id) &&
                    BindText(insert.get(), 2, key) && BindText(insert.get(), 3, word) &&
                    sqlite3_bind_int(insert.get(), 4, weight) == SQLITE_OK && sqlite3_step(insert.get()) == SQLITE_DONE;
    if (!ok)
        (void)sqlite3_exec(db.get(), "ROLLBACK", nullptr, nullptr, nullptr);
    else
        (void)CommitSeedTransaction(db.get(), error);
    return result;
}

json::object ImportEnglish(const json::object &request)
{
    std::string content = StringValue(request, "content");
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB && static_cast<unsigned char>(content[2]) == 0xBF)
        content.erase(0, 3);
    if (content.find_first_not_of(" \t\r\n") == std::string::npos)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_fc15ad62));

    std::string error;
    if (!EnsureEnglishSchema())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_11f42888));
    Db db = OpenDatabase("english.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_80335878)) + error);
    Stmt insert = Prepare(db.get(), "INSERT OR IGNORE INTO english_words(word,display,weight) VALUES(?1,?2,?3)", error);
    if (!insert)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_24b12b3a)) + error);

    const auto trim = [](std::string value) {
        const auto begin = value.find_first_not_of(" \t");
        if (begin == std::string::npos)
            return std::string{};
        const auto end = value.find_last_not_of(" \t");
        return value.substr(begin, end - begin + 1);
    };
    int inserted = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> error_details;
    const auto append_error = [&](int line_no, const std::string &detail) {
        ++failed;
        if (error_details.size() < 5)
            error_details.push_back(
                std::string(msime::i18n::tr(msime::i18n::StringId::candidate_s_f495347d)) + std::to_string(line_no) +
                std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7f9c94e0)) + detail);
    };

    sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
    std::istringstream stream(content);
    std::string line;
    int line_no = 0;
    while (std::getline(stream, line))
    {
        ++line_no;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (trim(line).empty())
            continue;

        std::vector<std::string> fields;
        std::string::size_type start = 0;
        for (;;)
        {
            const auto separator = line.find('\t', start);
            fields.push_back(trim(line.substr(start, separator == std::string::npos ? separator : separator - start)));
            if (separator == std::string::npos)
                break;
            start = separator + 1;
        }
        if (fields.size() != 2 && fields.size() != 3)
        {
            append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fb6c3e7a));
            continue;
        }

        std::string word = fields[0];
        const std::string display = fields[1];
        std::transform(word.begin(), word.end(), word.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (!IsAsciiWord(word) || display.empty())
        {
            append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_5f5fd31e));
            continue;
        }
        int weight = 0;
        if (fields.size() == 3)
        {
            const std::string &weight_text = fields[2];
            if (weight_text.empty() ||
                !std::all_of(weight_text.begin(), weight_text.end(), [](unsigned char ch) { return std::isdigit(ch); }))
            {
                append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_a8c274f8));
                continue;
            }
            try
            {
                weight = std::stoi(weight_text);
            }
            catch (...)
            {
                append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d8d250d5));
                continue;
            }
        }

        sqlite3_reset(insert.get());
        sqlite3_clear_bindings(insert.get());
        const bool ok = BindText(insert.get(), 1, word) && BindText(insert.get(), 2, display) &&
                        sqlite3_bind_int(insert.get(), 3, weight) == SQLITE_OK &&
                        sqlite3_step(insert.get()) == SQLITE_DONE;
        if (!ok)
        {
            append_error(line_no, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8b046d23)) +
                                      std::string(sqlite3_errmsg(db.get())));
            continue;
        }
        if (sqlite3_changes(db.get()) == 0)
        {
            ++skipped;
            continue;
        }
        (void)user_dictionary::record_user_insert(user_dictionary::default_user_db_path(),
                                                  user_dictionary::DictionaryKind::English, word, display, weight,
                                                  display);
        ++inserted;
    }
    sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr);

    return SummarizeImport(inserted, skipped, failed, error_details);
}

json::object HandleEnglish(const json::object &request)
{
    const std::string action = StringValue(request, "action");
    if (action == "import")
        return ImportEnglish(request);
    std::string word = StringValue(request, "word");
    const std::string display = StringValue(request, "display");
    const int weight = (std::max)(0, IntValue(request, "weight", 10));
    std::transform(word.begin(), word.end(), word.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    std::string error;
    if (!EnsureEnglishSchema())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_11f42888));
    Db db = OpenDatabase("english.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_80335878)) + error);
    if (action == "query")
    {
        if (!IsAsciiWord(word))
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_27f3e38d));
        std::string upper = word;
        ++upper.back(); // ASCII prefix upper bound, compatible with the BINARY primary key.
        const std::string from_where = "FROM english_words WHERE word>=?1 AND word<?3";
        bool total_ok = true;
        const std::optional<int64_t> total =
            PageTotal(db.get(), from_where, {word, word, upper}, request, error, total_ok);
        if (!total_ok)
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
        Stmt stmt = Prepare(db.get(),
                            "SELECT word,display,weight " + from_where +
                                " ORDER BY CASE WHEN word=?2 THEN 0 ELSE 1 END,weight DESC,length(word),word,display" +
                                Paging::Sql(request),
                            error);
        if (!stmt || !BindText(stmt.get(), 1, word) || !BindText(stmt.get(), 2, word) ||
            !BindText(stmt.get(), 3, upper))
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
        return Paging::Read(stmt.get(), request, true, total);
    }

    if (!IsAsciiWord(word) || display.empty())
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_5f5fd31e));
    std::string old_word = StringValue(request, "oldWord");
    const std::string old_display = StringValue(request, "oldDisplay");
    std::transform(old_word.begin(), old_word.end(), old_word.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    std::string sql;
    if (action == "create")
        sql = "INSERT INTO english_words(word,display,weight) VALUES(?1,?2,?3)";
    else if (action == "update")
        sql = "UPDATE english_words SET word=?1,display=?2,weight=?3 WHERE word=?4 AND display=?5";
    else if (action == "delete")
        sql = "DELETE FROM english_words WHERE word=?1 AND display=?2";
    else
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fedca630));
    Stmt stmt = Prepare(db.get(), sql, error);
    bool ok = stmt != nullptr;
    if (ok && action == "delete")
        ok = BindText(stmt.get(), 1, old_word) && BindText(stmt.get(), 2, old_display);
    else if (ok)
    {
        ok = BindText(stmt.get(), 1, word) && BindText(stmt.get(), 2, display) &&
             sqlite3_bind_int(stmt.get(), 3, weight) == SQLITE_OK;
        if (ok && action == "update")
            ok = BindText(stmt.get(), 4, old_word) && BindText(stmt.get(), 5, old_display);
    }
    ok = ok && sqlite3_step(stmt.get()) == SQLITE_DONE && sqlite3_changes(db.get()) > 0;
    if (ok)
    {
        const bool user_inserted =
            action == "create" ||
            user_dictionary::is_user_inserted(user_dictionary::default_user_db_path(),
                                              user_dictionary::DictionaryKind::English, old_word, old_display);
        if (action == "delete")
            (void)user_dictionary::record_delete(user_dictionary::default_user_db_path(),
                                                 user_dictionary::DictionaryKind::English, old_word, old_display);
        else
        {
            if (action == "update" && (old_word != word || old_display != display))
                (void)user_dictionary::record_delete(user_dictionary::default_user_db_path(),
                                                     user_dictionary::DictionaryKind::English, old_word, old_display);
            if (user_inserted)
                (void)user_dictionary::record_user_insert(user_dictionary::default_user_db_path(),
                                                          user_dictionary::DictionaryKind::English, word, display,
                                                          weight, display);
            else
                (void)user_dictionary::record_weight_edit(user_dictionary::default_user_db_path(),
                                                          user_dictionary::DictionaryKind::English, word, display,
                                                          weight, display);
        }
    }
    const char *label = action == "create"   ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2cd9e6ce)
                        : action == "update" ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_c9c77517)
                                             : msime::i18n::tr(msime::i18n::StringId::common_delete);
    return Result(ok, ok ? std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e43b5462)) + label +
                               std::string(msime::i18n::tr(msime::i18n::StringId::settings_app_s_51991a5d))
                         : std::string(label) +
                               std::string(msime::i18n::tr(msime::i18n::StringId::settings_voice_s_8703d7ba)) +
                               sqlite3_errmsg(db.get()));
}

json::object ImportWubi(const json::object &request, const WubiTable &wubi)
{
    std::string content = StringValue(request, "content");
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB && static_cast<unsigned char>(content[2]) == 0xBF)
        content.erase(0, 3);
    if (content.find_first_not_of(" \t\r\n") == std::string::npos)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_fc15ad62));

    std::string error;
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_0d1ce48f)) + error);
    if (!WubiTableExists(db.get(), wubi))
        return Result(false, MissingWubiTableMessage(wubi));
    const std::string table = std::string("\"") + wubi.table + "\"";
    Stmt insert =
        Prepare(db.get(),
                "INSERT INTO " + table + "(key,value,weight) SELECT ?1,?2,?3 WHERE NOT EXISTS (SELECT 1 FROM " + table +
                    " WHERE key=?1 AND value=?2)",
                error);
    if (!insert)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_24b12b3a)) + error);

    const auto valid_code = [](const std::string &value) {
        return !value.empty() &&
               std::all_of(value.begin(), value.end(), [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; });
    };
    int inserted = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> error_details;
    const auto append_error = [&](int line_no, const std::string &detail) {
        ++failed;
        if (error_details.size() < 5)
            error_details.push_back(
                std::string(msime::i18n::tr(msime::i18n::StringId::candidate_s_f495347d)) + std::to_string(line_no) +
                std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7f9c94e0)) + detail);
    };

    sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
    std::istringstream stream(content);
    std::string line;
    int line_no = 0;
    bool in_yaml_header = false;
    while (std::getline(stream, line))
    {
        ++line_no;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (Validation::ShouldSkipImportLine(line, in_yaml_header))
            continue;

        std::string word;
        std::string code;
        std::string message;
        int weight = 0;
        if (!Validation::ParseCodedImportLine(line, word, code, weight, message, Validation::kDefaultWubiImportWeight))
        {
            append_error(line_no, message);
            continue;
        }
        std::transform(code.begin(), code.end(), code.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (!valid_code(code))
        {
            append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d95c5f20));
            continue;
        }

        sqlite3_reset(insert.get());
        sqlite3_clear_bindings(insert.get());
        const bool ok = BindText(insert.get(), 1, code) && BindText(insert.get(), 2, word) &&
                        sqlite3_bind_int(insert.get(), 3, weight) == SQLITE_OK &&
                        sqlite3_step(insert.get()) == SQLITE_DONE;
        if (!ok)
        {
            append_error(line_no, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8b046d23)) +
                                      std::string(sqlite3_errmsg(db.get())));
            continue;
        }
        if (sqlite3_changes(db.get()) == 0)
        {
            ++skipped;
            continue;
        }
        (void)user_dictionary::record_user_insert(user_dictionary::default_user_db_path(), wubi.kind, code, word,
                                                  weight);
        ++inserted;
    }
    sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr);

    return SummarizeImport(inserted, skipped, failed, error_details);
}

json::object HandleWubi(const json::object &request, const WubiTable &wubi)
{
    const std::string action = StringValue(request, "action");
    if (action == "import")
        return ImportWubi(request, wubi);
    std::string code = StringValue(request, "code");
    const std::string word = StringValue(request, "word");
    const int weight = (std::max)(0, IntValue(request, "weight", 10));
    std::transform(code.begin(), code.end(), code.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    std::string error;
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_0d1ce48f)) + error);
    if (!WubiTableExists(db.get(), wubi))
        return Result(false, MissingWubiTableMessage(wubi));
    const std::string table = std::string("\"") + wubi.table + "\"";
    if (action == "query")
    {
        if (code.empty() ||
            !std::all_of(code.begin(), code.end(), [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; }))
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_33987e83));
        const std::string from_where = "FROM " + table + " WHERE key LIKE ?1";
        bool total_ok = true;
        const std::optional<int64_t> total = PageTotal(db.get(), from_where, {code + "%"}, request, error, total_ok);
        if (!total_ok)
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
        Stmt stmt = Prepare(
            db.get(),
            "SELECT key,value,weight " + from_where + " ORDER BY weight DESC,key,value" + Paging::Sql(request), error);
        if (!stmt || !BindText(stmt.get(), 1, code + "%"))
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
        return Paging::Read(stmt.get(), request, false, total);
    }
    if (code.empty() || word.empty() ||
        !std::all_of(code.begin(), code.end(), [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; }))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2c1f1ab2));
    const std::string old_code = StringValue(request, "oldCode");
    const std::string old_word = StringValue(request, "oldWord");
    std::string sql;
    if (action == "create")
        sql = "INSERT INTO " + table + "(key,value,weight) VALUES(?1,?2,?3)";
    else if (action == "update")
        sql = "UPDATE " + table + " SET key=?1,value=?2,weight=?3 WHERE key=?4 AND value=?5";
    else if (action == "delete")
        sql = "DELETE FROM " + table + " WHERE key=?1 AND value=?2";
    else
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fedca630));
    Stmt stmt = Prepare(db.get(), sql, error);
    bool ok = stmt != nullptr;
    if (ok && action == "delete")
        ok = BindText(stmt.get(), 1, old_code) && BindText(stmt.get(), 2, old_word);
    else if (ok)
    {
        ok = BindText(stmt.get(), 1, code) && BindText(stmt.get(), 2, word) &&
             sqlite3_bind_int(stmt.get(), 3, weight) == SQLITE_OK;
        if (ok && action == "update")
            ok = BindText(stmt.get(), 4, old_code) && BindText(stmt.get(), 5, old_word);
    }
    ok = ok && sqlite3_step(stmt.get()) == SQLITE_DONE && sqlite3_changes(db.get()) > 0;
    if (ok)
    {
        const auto journal = user_dictionary::default_user_db_path();
        const bool user_inserted =
            action == "create" || user_dictionary::is_user_inserted(journal, wubi.kind, old_code, old_word);
        if (action == "delete")
            (void)user_dictionary::record_delete(journal, wubi.kind, old_code, old_word);
        else
        {
            if (action == "update" && (old_code != code || old_word != word))
                (void)user_dictionary::record_delete(journal, wubi.kind, old_code, old_word);
            if (user_inserted)
                (void)user_dictionary::record_user_insert(journal, wubi.kind, code, word, weight);
            else
                (void)user_dictionary::record_weight_edit(journal, wubi.kind, code, word, weight);
        }
    }
    const char *label = action == "create"   ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2cd9e6ce)
                        : action == "update" ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_c9c77517)
                                             : msime::i18n::tr(msime::i18n::StringId::common_delete);
    return Result(ok, ok ? std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_551f647a)) + label +
                               std::string(msime::i18n::tr(msime::i18n::StringId::settings_app_s_51991a5d))
                         : std::string(label) +
                               std::string(msime::i18n::tr(msime::i18n::StringId::settings_voice_s_8703d7ba)) +
                               sqlite3_errmsg(db.get()));
}

json::object ImportQuickPhrase(const json::object &request)
{
    std::string content = StringValue(request, "content");
    if (content.size() >= 3 && static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB && static_cast<unsigned char>(content[2]) == 0xBF)
        content.erase(0, 3);
    if (content.find_first_not_of(" \t\r\n") == std::string::npos)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_fc15ad62));

    std::string error;
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_f150ce2b)) + error);
    Stmt insert = Prepare(db.get(), "INSERT OR IGNORE INTO quick_parases(key,value,weight) VALUES(?1,?2,?3)", error);
    if (!insert)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_24b12b3a)) + error);

    const auto trim = [](std::string value) {
        const auto begin = value.find_first_not_of(" \t");
        if (begin == std::string::npos)
            return std::string{};
        const auto end = value.find_last_not_of(" \t");
        return value.substr(begin, end - begin + 1);
    };
    const auto valid_code = [](const std::string &value) {
        return !value.empty() &&
               std::all_of(value.begin(), value.end(), [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; });
    };
    int inserted = 0;
    int skipped = 0;
    int failed = 0;
    std::vector<std::string> error_details;
    const auto append_error = [&](int line_no, const std::string &detail) {
        ++failed;
        if (error_details.size() < 5)
            error_details.push_back(
                std::string(msime::i18n::tr(msime::i18n::StringId::candidate_s_f495347d)) + std::to_string(line_no) +
                std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_7f9c94e0)) + detail);
    };

    sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr);
    std::istringstream stream(content);
    std::string line;
    int line_no = 0;
    while (std::getline(stream, line))
    {
        ++line_no;
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (trim(line).empty())
            continue;

        std::vector<std::string> fields;
        std::string::size_type start = 0;
        for (;;)
        {
            const auto separator = line.find('\t', start);
            fields.push_back(trim(line.substr(start, separator == std::string::npos ? separator : separator - start)));
            if (separator == std::string::npos)
                break;
            start = separator + 1;
        }
        if (fields.size() != 2 && fields.size() != 3)
        {
            append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_b48e00e2));
            continue;
        }

        std::string code = fields[0];
        const std::string phrase =
            Validation::NormalizeQuickPhraseText(Validation::UnescapeQuickPhraseField(fields[1]));
        std::transform(code.begin(), code.end(), code.begin(),
                       [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        if (!valid_code(code) || IsBlankQuickPhrase(phrase))
        {
            append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_0e9b3b11));
            continue;
        }
        if (!Validation::QuickPhraseFitsNamedPipe(phrase))
        {
            append_error(line_no, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_60ad488f));
            continue;
        }
        int weight = 10;
        if (fields.size() == 3)
        {
            const std::string &weight_text = fields[2];
            if (weight_text.empty() ||
                !std::all_of(weight_text.begin(), weight_text.end(), [](unsigned char ch) { return std::isdigit(ch); }))
            {
                append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_a8c274f8));
                continue;
            }
            try
            {
                weight = std::stoi(weight_text);
            }
            catch (...)
            {
                append_error(line_no, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d8d250d5));
                continue;
            }
        }

        sqlite3_reset(insert.get());
        sqlite3_clear_bindings(insert.get());
        const bool ok = BindText(insert.get(), 1, code) && BindText(insert.get(), 2, phrase) &&
                        sqlite3_bind_int(insert.get(), 3, weight) == SQLITE_OK &&
                        sqlite3_step(insert.get()) == SQLITE_DONE;
        if (!ok)
        {
            append_error(line_no, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_8b046d23)) +
                                      std::string(sqlite3_errmsg(db.get())));
            continue;
        }
        if (sqlite3_changes(db.get()) == 0)
        {
            ++skipped;
            continue;
        }
        (void)user_dictionary::record_user_insert(user_dictionary::default_user_db_path(),
                                                  user_dictionary::DictionaryKind::QuickPhrase, code, phrase, weight);
        ++inserted;
    }
    sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr);

    if (inserted == 0 && skipped == 0 && failed == 0)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_1c51bab4));
    std::string message;
    if (inserted > 0)
        message += std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_aeadf111)) +
                   std::to_string(inserted) +
                   std::string(msime::i18n::tr(msime::i18n::StringId::settings_dict_s_eb8c2d5a));
    if (skipped > 0)
    {
        if (!message.empty())
            message += "，";
        message += std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_eeff9c39)) +
                   std::to_string(skipped) +
                   std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_35d3d8b2));
    }
    if (failed > 0)
    {
        if (!message.empty())
            message += "，";
        message += std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_e0056e58)) +
                   std::to_string(failed) +
                   std::string(msime::i18n::tr(msime::i18n::StringId::settings_dict_s_eb8c2d5a));
        if (!error_details.empty())
        {
            message += "。";
            for (size_t i = 0; i < error_details.size(); ++i)
            {
                if (i)
                    message += "；";
                message += error_details[i];
            }
            if (static_cast<int>(error_details.size()) < failed)
                message += msime::i18n::tr(msime::i18n::StringId::backend_dict_s_3d3e17a1);
        }
    }
    return Result(inserted > 0 || (failed == 0 && skipped > 0), message);
}

json::object HandleQuickPhrase(const json::object &request)
{
    const std::string action = StringValue(request, "action");
    if (action == "import")
        return ImportQuickPhrase(request);
    std::string code = StringValue(request, "code");
    std::string phrase = StringValue(request, "word");
    const int weight = (std::max)(0, IntValue(request, "weight", 10));
    std::transform(code.begin(), code.end(), code.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    const auto valid_code = [](const std::string &value) {
        return !value.empty() &&
               std::all_of(value.begin(), value.end(), [](unsigned char ch) { return ch >= 'a' && ch <= 'z'; });
    };
    std::string error;
    Db db = OpenDatabase("msime.db", error);
    if (!db)
        return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_f150ce2b)) + error);

    if (action == "query")
    {
        if (!code.empty() && !valid_code(code))
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_c97b2f28));
        // 默认按编码前缀查；精确匹配只认编码完全相同的行。编码留空时两种方式都列出全部。
        const bool exact = !code.empty() && StringValue(request, "match") == "exact";
        const std::string from_where = std::string("FROM quick_parases WHERE ") + (exact ? "key = ?1" : "key LIKE ?1");
        bool total_ok = true;
        const std::optional<int64_t> total =
            PageTotal(db.get(), from_where, {exact ? code : code + "%"}, request, error, total_ok);
        if (!total_ok)
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
        Stmt stmt = Prepare(
            db.get(),
            "SELECT key,value,weight " + from_where + " ORDER BY weight DESC,key,value" + Paging::Sql(request), error);
        if (!stmt || !BindText(stmt.get(), 1, exact ? code : code + "%"))
            return Result(false, std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_cd87622d)) + error);
        return Paging::Read(stmt.get(), request, false, total);
    }

    if (action == "create" || action == "update")
        phrase = Validation::NormalizeQuickPhraseText(phrase);
    if (!valid_code(code) || IsBlankQuickPhrase(phrase))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_0e9b3b11));
    if ((action == "create" || action == "update") && !Validation::QuickPhraseFitsNamedPipe(phrase))
        return Result(false, msime::i18n::tr(msime::i18n::StringId::settings_dict_s_60ad488f));
    const std::string old_code = StringValue(request, "oldCode");
    const std::string old_phrase = StringValue(request, "oldWord");
    std::string sql;
    if (action == "create")
        sql = "INSERT INTO quick_parases(key,value,weight) VALUES(?1,?2,?3)";
    else if (action == "update")
        sql = "UPDATE quick_parases SET key=?1,value=?2,weight=?3 WHERE key=?4 AND value=?5";
    else if (action == "delete")
        sql = "DELETE FROM quick_parases WHERE key=?1 AND value=?2";
    else
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_fedca630));

    Stmt stmt = Prepare(db.get(), sql, error);
    bool ok = stmt != nullptr;
    if (ok && action == "delete")
        ok = BindText(stmt.get(), 1, old_code) && BindText(stmt.get(), 2, old_phrase);
    else if (ok)
    {
        ok = BindText(stmt.get(), 1, code) && BindText(stmt.get(), 2, phrase) &&
             sqlite3_bind_int(stmt.get(), 3, weight) == SQLITE_OK;
        if (ok && action == "update")
            ok = BindText(stmt.get(), 4, old_code) && BindText(stmt.get(), 5, old_phrase);
    }
    ok = ok && sqlite3_step(stmt.get()) == SQLITE_DONE && sqlite3_changes(db.get()) > 0;
    if (!ok && sqlite3_extended_errcode(db.get()) == SQLITE_CONSTRAINT_UNIQUE)
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2f6226da));
    if (ok)
    {
        const bool user_inserted =
            action == "create" ||
            user_dictionary::is_user_inserted(user_dictionary::default_user_db_path(),
                                              user_dictionary::DictionaryKind::QuickPhrase, old_code, old_phrase);
        if (action == "delete")
            (void)user_dictionary::record_delete(user_dictionary::default_user_db_path(),
                                                 user_dictionary::DictionaryKind::QuickPhrase, old_code, old_phrase);
        else
        {
            if (action == "update" && (old_code != code || old_phrase != phrase))
                (void)user_dictionary::record_delete(user_dictionary::default_user_db_path(),
                                                     user_dictionary::DictionaryKind::QuickPhrase, old_code,
                                                     old_phrase);
            if (user_inserted)
                (void)user_dictionary::record_user_insert(user_dictionary::default_user_db_path(),
                                                          user_dictionary::DictionaryKind::QuickPhrase, code, phrase,
                                                          weight);
            else
                (void)user_dictionary::record_weight_edit(user_dictionary::default_user_db_path(),
                                                          user_dictionary::DictionaryKind::QuickPhrase, code, phrase,
                                                          weight);
        }
    }
    const char *label = action == "create"   ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2cd9e6ce)
                        : action == "update" ? msime::i18n::tr(msime::i18n::StringId::backend_dict_s_c9c77517)
                                             : msime::i18n::tr(msime::i18n::StringId::common_delete);
    return Result(ok, ok ? std::string(msime::i18n::tr(msime::i18n::StringId::settings_dict_s_a428a35c)) + label +
                               std::string(msime::i18n::tr(msime::i18n::StringId::settings_app_s_51991a5d))
                         : std::string(label) +
                               std::string(msime::i18n::tr(msime::i18n::StringId::settings_voice_s_8703d7ba)) +
                               sqlite3_errmsg(db.get()));
}
} // namespace

namespace
{
// 批量删除：每一条都走目标词库自己的删除路径（日志、内置词不能删之类的规则都在那里），
// 只把 action 换成 delete 再按原请求分发一遍。
json::object DeleteMany(const json::object &request)
{
    const auto *entries = request.if_contains("entries");
    if (entries == nullptr || !entries->is_array() || entries->as_array().empty())
        return BatchResult(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_142f17e3), 0);

    const json::string dictionary = StringValue(request, "dictionary");
    size_t deleted = 0;
    size_t failed = 0;
    std::string first_error;
    {
        DictCacheNotifyBatch batch;
        for (const auto &item : entries->as_array())
        {
            if (!item.is_object())
            {
                ++failed;
                if (first_error.empty())
                    first_error = msime::i18n::tr(msime::i18n::StringId::backend_dict_s_a68782c7);
                continue;
            }
            const auto &entry = item.as_object();
            const std::string word = StringValue(entry, "word");
            const std::string code = StringValue(entry, "code");
            const std::string display = StringValue(entry, "display");
            json::object single = request;
            single.erase("entries");
            single["action"] = "delete";
            single["code"] = code;
            single["word"] = word;
            single["oldCode"] = code;
            single["oldWord"] = word;
            if (!display.empty())
            {
                single["display"] = display;
                single["oldDisplay"] = display;
            }
            // 单条抛异常不能把整批拖下水：已经删掉的要算数，这条记进 failed 和首个原因里。
            try
            {
                const json::object response = HandleRequest(single);
                if (response.at("ok").as_bool())
                {
                    ++deleted;
                    continue;
                }
                if (first_error.empty())
                    first_error = std::string(response.at("message").as_string());
            }
            catch (const std::exception &error)
            {
                if (first_error.empty())
                    first_error =
                        std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_2b5829a3)) + error.what();
            }
            ++failed;
        }
    }

    const std::string what = dictionary == "quick" ? msime::i18n::tr(msime::i18n::StringId::settings_dict_s_a428a35c)
                                                   : msime::i18n::tr(msime::i18n::StringId::settings_dict_s_2357050e);
    if (failed == 0)
        return BatchResult(true,
                           std::string(msime::i18n::tr(msime::i18n::StringId::settings_stats_s_782de216)) +
                               std::to_string(deleted) +
                               std::string(msime::i18n::tr(msime::i18n::StringId::settings_dict_s_eb8c2d5a)) + what,
                           0);
    if (deleted == 0)
        return BatchResult(false, first_error, failed);
    // 删掉一部分也算成功，列表要刷新；没删掉的原因一并在提示里说出来。
    return BatchResult(true,
                       std::string(msime::i18n::tr(msime::i18n::StringId::settings_stats_s_782de216)) +
                           std::to_string(deleted) +
                           std::string(msime::i18n::tr(msime::i18n::StringId::settings_dict_s_eb8c2d5a)) + what + "，" +
                           std::to_string(failed) +
                           std::string(msime::i18n::tr(msime::i18n::StringId::backend_dict_s_74398e5a)) + first_error,
                       failed);
}
} // namespace

json::object HandleRequest(const json::object &request)
{
    const std::string dictionary = StringValue(request, "dictionary");
    const std::string action = StringValue(request, "action");
    if (dictionary == "seeds")
    {
        if (action == "listSources")
            return ListDictionarySources();
        if (action == "query")
            return QueryDictionarySourceEntries(request);
        if (action == "setSourceEnabled")
            return SetDictionarySourceState(request, false);
        if (action == "deleteSource")
            return SetDictionarySourceState(request, true);
        if (action == "update")
            return UpdateSeedEntry(request);
        if (action == "delete" || action == "deleteMany")
            return DeleteSeedEntries(request);
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_1110a892));
    }
    if (action == "deleteMany")
        return DeleteMany(request);
    if (action == "query" && StringValue(request, "scope") == "user")
        return QueryUserEntries(dictionary, request);
    // 其他输入法的词库都是拼音词库，只导入全拼用户词库。
    if (action == "importForeign")
        return dictionary == "quanpin" ? ImportForeign(request)
                                       : Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_59cd69a4));
    if (dictionary == "latin")
        return HandleLatin(request);
    if (action == "export")
        return ExportUserDictionary(dictionary);
    const auto *wubi = FindWubiTable(dictionary);
    // 纯汉字导入按目标词库分发出码方式：拼音走注音引擎，五笔走所选那一版码表的单字码组合。
    if (action == "importHans")
    {
        if (wubi != nullptr)
            return ImportHansWubi(request, *wubi);
        if (dictionary == "english" || dictionary == "quick")
            return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_42a74ba3));
        return ImportHans(request);
    }
    if (dictionary == "english")
        return HandleEnglish(request);
    if (wubi != nullptr)
        return HandleWubi(request, *wubi);
    if (dictionary == "quick")
        return HandleQuickPhrase(request);
    if (dictionary != "quanpin")
        return Result(false, msime::i18n::tr(msime::i18n::StringId::backend_dict_s_d5103a58));
    if (action == "query")
        return QueryChinese(dictionary, StringValue(request, "code"), request);
    if (action == "import")
        return ImportChinese(request);
    return MutateChinese(request);
}
} // namespace SettingsDictionary
