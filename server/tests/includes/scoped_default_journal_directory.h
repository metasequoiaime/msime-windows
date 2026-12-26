#pragma once

#include "engine/user_dictionary/user_dictionary_journal.h"

#include <cstdlib>
#include <filesystem>
#include <string>

// 把数据目录指向 path，让 default_user_db_path() 落在里面、连接按线程缓存。析构时关掉缓存的连接，恢复环境变量。
class ScopedDefaultJournalDirectory
{
  public:
    explicit ScopedDefaultJournalDirectory(const std::filesystem::path &path)
    {
        wchar_t *previous = nullptr;
        size_t size = 0;
        if (_wdupenv_s(&previous, &size, kName) == 0 && previous != nullptr)
        {
            had_previous_ = true;
            previous_ = previous;
            free(previous);
        }
        _wputenv_s(kName, path.c_str());
    }
    ~ScopedDefaultJournalDirectory()
    {
        user_dictionary::close_default_user_database();
        _wputenv_s(kName, had_previous_ ? previous_.c_str() : L"");
    }
    ScopedDefaultJournalDirectory(const ScopedDefaultJournalDirectory &) = delete;
    ScopedDefaultJournalDirectory &operator=(const ScopedDefaultJournalDirectory &) = delete;

  private:
    static constexpr const wchar_t *kName = L"METASEQUOIA_IME_DATA_DIR";
    std::wstring previous_;
    bool had_previous_ = false;
};
