#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <sqlite3.h>
#include <string>
#include <string_view>
#include <vector>

namespace metasequoia::zhuyin
{
// Read-only SQLite contract matching upstream msime `language_dictionary.rs`
// for `msime-zhuyin.db` (metadata / syllables / entries WITHOUT ROWID tables).
inline constexpr const char *kDefaultFilename = "msime-zhuyin.db";
inline constexpr const char *kFormatVersion = "1";
inline constexpr const char *kMetadataFormatVersion = "format_version";
inline constexpr const char *kMetadataSourceCommit = "source_commit";
inline constexpr const char *kMetadataLicense = "license";

inline constexpr const char *kSchemaSql =
    "CREATE TABLE metadata(name TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;\n"
    "CREATE TABLE syllables(syllable TEXT PRIMARY KEY) WITHOUT ROWID;\n"
    "CREATE TABLE entries(key TEXT NOT NULL, text TEXT NOT NULL, weight INTEGER NOT NULL, PRIMARY KEY(key, text)) "
    "WITHOUT ROWID;\n"
    "CREATE INDEX entries_by_key_weight ON entries(key, weight DESC);\n";

struct ZhuyinEntry
{
    std::string text;
    std::int64_t weight = 0;

    bool operator==(const ZhuyinEntry &other) const noexcept
    {
        return text == other.text && weight == other.weight;
    }
    bool operator!=(const ZhuyinEntry &other) const noexcept
    {
        return !(*this == other);
    }
};

class ZhuyinDictionary
{
  public:
    ZhuyinDictionary() = default;
    ~ZhuyinDictionary();

    ZhuyinDictionary(const ZhuyinDictionary &) = delete;
    ZhuyinDictionary &operator=(const ZhuyinDictionary &) = delete;

    // Opens an existing `msime-zhuyin.db` read-only and validates `format_version == "1"`.
    // Never creates the file. Returns false on missing/corrupt/unsupported databases.
    bool open(const std::string &path, std::string *error = nullptr);
    void close() noexcept;
    bool is_open() const noexcept;
    const std::string &path() const noexcept
    {
        return path_;
    }

    // Reads a row from `metadata`.
    std::optional<std::string> metadata(std::string_view name) const;

    // Checks whether `syllable` exists in the `syllables` inventory table.
    bool has_syllable(std::string_view syllable) const;

    // Loads the full syllable inventory from `syllables`.
    std::vector<std::string> syllables() const;

    // Exact lookup on `entries` ordered by `weight DESC, text ASC`, up to `limit` rows.
    std::vector<ZhuyinEntry> lookup(std::string_view key, std::size_t limit = 64) const;

    // Convenience helper returning the highest-weight entry for `key`, if any.
    std::optional<ZhuyinEntry> lookup_best(std::string_view key) const;

    // Checks whether `(key, text)` exists in `entries`.
    bool contains(std::string_view key, std::string_view text) const;

  private:
    void close_locked() noexcept;
    std::optional<std::string> metadata_locked(std::string_view name) const;

    mutable std::mutex mutex_;
    std::string path_;
    sqlite3 *db_ = nullptr;
    sqlite3_stmt *metadata_stmt_ = nullptr;
    sqlite3_stmt *has_syllable_stmt_ = nullptr;
    sqlite3_stmt *lookup_stmt_ = nullptr;
    sqlite3_stmt *contains_stmt_ = nullptr;
};
} // namespace metasequoia::zhuyin
