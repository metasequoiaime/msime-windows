#pragma once

#include <sqlite3.h>

#include <map>
#include <mutex>

namespace test
{
namespace unsynced_sqlite_detail
{
inline sqlite3_vfs *real_vfs = nullptr;

inline int SkipSync(sqlite3_file *, int)
{
    return SQLITE_OK;
}

inline const sqlite3_io_methods *WithoutSync(const sqlite3_io_methods *methods)
{
    static std::mutex mutex;
    static std::map<const sqlite3_io_methods *, sqlite3_io_methods> patched;
    const std::lock_guard lock(mutex);
    const auto [entry, inserted] = patched.try_emplace(methods, *methods);
    if (inserted)
        entry->second.xSync = SkipSync;
    return &entry->second;
}

inline int Open(sqlite3_vfs *, const char *name, sqlite3_file *file, int flags, int *out_flags)
{
    const int result = real_vfs->xOpen(real_vfs, name, file, flags, out_flags);
    if (file->pMethods)
        file->pMethods = WithoutSync(file->pMethods);
    return result;
}
} // namespace unsynced_sqlite_detail

inline bool UseUnsyncedSqlite()
{
    using namespace unsynced_sqlite_detail;
    static sqlite3_vfs vfs;
    real_vfs = sqlite3_vfs_find(nullptr);
    if (!real_vfs)
        return false;
    vfs = *real_vfs;
    vfs.zName = "msime-tests-unsynced";
    vfs.pNext = nullptr;
    vfs.xOpen = Open;
    return sqlite3_vfs_register(&vfs, 1) == SQLITE_OK;
}
} // namespace test
