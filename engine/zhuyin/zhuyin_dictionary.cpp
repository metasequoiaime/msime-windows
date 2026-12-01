#include "zhuyin_dictionary.h"

#include <limits>
#include <utility>

namespace metasequoia::zhuyin
{
namespace
{
void SetError(std::string *error, const char *message)
{
    if (error)
        *error = message;
}
} // namespace

ZhuyinDictionary::~ZhuyinDictionary()
{
    close();
}

bool ZhuyinDictionary::open(const std::string &path, std::string *error)
{
    std::lock_guard lock(mutex_);
    close_locked();

    if (path.empty())
    {
        SetError(error, "Zhuyin dictionary path is empty.");
        return false;
    }

    int flags = SQLITE_OPEN_READONLY | SQLITE_OPEN_FULLMUTEX;
#ifdef SQLITE_OPEN_NOFOLLOW
    flags |= SQLITE_OPEN_NOFOLLOW;
#endif
    if (sqlite3_open_v2(path.c_str(), &db_, flags, nullptr) != SQLITE_OK || !db_)
    {
        SetError(error, "Zhuyin dictionary is unavailable.");
        close_locked();
        return false;
    }
    sqlite3_busy_timeout(db_, 0);

    if (sqlite3_prepare_v2(db_, "SELECT value FROM metadata WHERE name = ?1", -1, &metadata_stmt_, nullptr) !=
            SQLITE_OK ||
        sqlite3_prepare_v2(db_, "SELECT 1 FROM syllables WHERE syllable = ?1", -1, &has_syllable_stmt_, nullptr) !=
            SQLITE_OK ||
        sqlite3_prepare_v2(db_,
                           "SELECT text, weight FROM entries WHERE key = ?1 ORDER BY weight DESC, text ASC LIMIT ?2",
                           -1, &lookup_stmt_, nullptr) != SQLITE_OK ||
        sqlite3_prepare_v2(db_, "SELECT 1 FROM entries WHERE key = ?1 AND text = ?2 LIMIT 1", -1, &contains_stmt_,
                           nullptr) != SQLITE_OK)
    {
        SetError(error, "Zhuyin dictionary schema is invalid or unavailable.");
        close_locked();
        return false;
    }

    const auto version = metadata_locked(kMetadataFormatVersion);
    if (!version.has_value())
    {
        SetError(error, "Zhuyin dictionary metadata is missing format_version.");
        close_locked();
        return false;
    }
    if (*version != kFormatVersion)
    {
        SetError(error, "Zhuyin dictionary format_version is unsupported.");
        close_locked();
        return false;
    }

    path_ = path;
    return true;
}

void ZhuyinDictionary::close() noexcept
{
    std::lock_guard lock(mutex_);
    close_locked();
}

void ZhuyinDictionary::close_locked() noexcept
{
    auto finalize = [](sqlite3_stmt *&stmt) noexcept {
        if (stmt)
        {
            sqlite3_finalize(stmt);
            stmt = nullptr;
        }
    };
    finalize(metadata_stmt_);
    finalize(has_syllable_stmt_);
    finalize(lookup_stmt_);
    finalize(contains_stmt_);
    if (db_)
    {
        sqlite3_close(db_);
        db_ = nullptr;
    }
    path_.clear();
}

bool ZhuyinDictionary::is_open() const noexcept
{
    std::lock_guard lock(mutex_);
    return db_ != nullptr;
}

std::optional<std::string> ZhuyinDictionary::metadata_locked(std::string_view name) const
{
    if (!db_ || !metadata_stmt_)
        return std::nullopt;
    sqlite3_reset(metadata_stmt_);
    sqlite3_clear_bindings(metadata_stmt_);
    sqlite3_bind_text(metadata_stmt_, 1, name.data(), static_cast<int>(name.size()), SQLITE_TRANSIENT);
    std::optional<std::string> result;
    if (sqlite3_step(metadata_stmt_) == SQLITE_ROW)
    {
        const auto *text = reinterpret_cast<const char *>(sqlite3_column_text(metadata_stmt_, 0));
        const int bytes = sqlite3_column_bytes(metadata_stmt_, 0);
        if (text)
            result.emplace(text, static_cast<std::size_t>(bytes));
    }
    sqlite3_reset(metadata_stmt_);
    return result;
}

std::optional<std::string> ZhuyinDictionary::metadata(std::string_view name) const
{
    std::lock_guard lock(mutex_);
    return metadata_locked(name);
}

bool ZhuyinDictionary::has_syllable(std::string_view syllable) const
{
    std::lock_guard lock(mutex_);
    if (!db_ || !has_syllable_stmt_ || syllable.empty())
        return false;
    sqlite3_reset(has_syllable_stmt_);
    sqlite3_clear_bindings(has_syllable_stmt_);
    sqlite3_bind_text(has_syllable_stmt_, 1, syllable.data(), static_cast<int>(syllable.size()), SQLITE_TRANSIENT);
    const bool exists = sqlite3_step(has_syllable_stmt_) == SQLITE_ROW;
    sqlite3_reset(has_syllable_stmt_);
    return exists;
}

std::vector<std::string> ZhuyinDictionary::syllables() const
{
    std::lock_guard lock(mutex_);
    std::vector<std::string> result;
    if (!db_)
        return result;
    sqlite3_stmt *stmt = nullptr;
    if (sqlite3_prepare_v2(db_, "SELECT syllable FROM syllables ORDER BY syllable ASC", -1, &stmt, nullptr) !=
        SQLITE_OK)
    {
        return result;
    }
    while (sqlite3_step(stmt) == SQLITE_ROW)
    {
        const auto *text = reinterpret_cast<const char *>(sqlite3_column_text(stmt, 0));
        const int bytes = sqlite3_column_bytes(stmt, 0);
        if (text)
            result.emplace_back(text, static_cast<std::size_t>(bytes));
    }
    sqlite3_finalize(stmt);
    return result;
}

std::vector<ZhuyinEntry> ZhuyinDictionary::lookup(std::string_view key, std::size_t limit) const
{
    std::lock_guard lock(mutex_);
    std::vector<ZhuyinEntry> result;
    if (!db_ || !lookup_stmt_ || key.empty() || limit == 0)
        return result;

    const auto max_i64 = static_cast<std::size_t>((std::numeric_limits<sqlite3_int64>::max)());
    const sqlite3_int64 bounded_limit =
        limit > max_i64 ? (std::numeric_limits<sqlite3_int64>::max)() : static_cast<sqlite3_int64>(limit);

    sqlite3_reset(lookup_stmt_);
    sqlite3_clear_bindings(lookup_stmt_);
    sqlite3_bind_text(lookup_stmt_, 1, key.data(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    sqlite3_bind_int64(lookup_stmt_, 2, bounded_limit);

    while (sqlite3_step(lookup_stmt_) == SQLITE_ROW)
    {
        const auto *text = reinterpret_cast<const char *>(sqlite3_column_text(lookup_stmt_, 0));
        const int bytes = sqlite3_column_bytes(lookup_stmt_, 0);
        if (text)
        {
            result.push_back(
                ZhuyinEntry{std::string(text, static_cast<std::size_t>(bytes)), sqlite3_column_int64(lookup_stmt_, 1)});
        }
    }
    sqlite3_reset(lookup_stmt_);
    return result;
}

std::optional<ZhuyinEntry> ZhuyinDictionary::lookup_best(std::string_view key) const
{
    auto entries = lookup(key, 1);
    if (entries.empty())
        return std::nullopt;
    return std::move(entries.front());
}

bool ZhuyinDictionary::contains(std::string_view key, std::string_view text) const
{
    std::lock_guard lock(mutex_);
    if (!db_ || !contains_stmt_ || key.empty() || text.empty())
        return false;
    sqlite3_reset(contains_stmt_);
    sqlite3_clear_bindings(contains_stmt_);
    sqlite3_bind_text(contains_stmt_, 1, key.data(), static_cast<int>(key.size()), SQLITE_TRANSIENT);
    sqlite3_bind_text(contains_stmt_, 2, text.data(), static_cast<int>(text.size()), SQLITE_TRANSIENT);
    const bool found = sqlite3_step(contains_stmt_) == SQLITE_ROW;
    sqlite3_reset(contains_stmt_);
    return found;
}
} // namespace metasequoia::zhuyin
