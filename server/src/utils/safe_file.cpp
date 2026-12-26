#include "utils/safe_file.h"

#include <windows.h>

#include <algorithm>
#include <system_error>

namespace
{
class FileHandle
{
  public:
    FileHandle(const std::filesystem::path &path, DWORD access, DWORD share, DWORD disposition)
        : handle_(CreateFileW(path.c_str(), access, share, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr))
    {
    }

    ~FileHandle()
    {
        if (*this)
            CloseHandle(handle_);
    }

    FileHandle(const FileHandle &) = delete;
    FileHandle &operator=(const FileHandle &) = delete;

    explicit operator bool() const
    {
        return handle_ != INVALID_HANDLE_VALUE;
    }

    HANDLE get() const
    {
        return handle_;
    }

  private:
    HANDLE handle_;
};

void ClearReadOnlyAttribute(const std::filesystem::path &path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_READONLY) == 0)
        return;
    SetFileAttributesW(path.c_str(), attributes & ~FILE_ATTRIBUTE_READONLY);
}

bool WriteAll(HANDLE file, const std::string &text)
{
    DWORD written = 0;
    return WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) && written == text.size();
}

bool SetLength(HANDLE file, long long length)
{
    LARGE_INTEGER at{};
    at.QuadPart = length;
    return SetFilePointerEx(file, at, nullptr, FILE_BEGIN) && SetEndOfFile(file);
}

bool OverwriteInPlace(const std::filesystem::path &path, const std::string &text)
{
    const FileHandle file(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_ALWAYS);
    if (!file)
        return false;
    OVERLAPPED whole{};
    if (!LockFileEx(file.get(), LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, MAXDWORD, MAXDWORD, &whole))
        return false;
    LARGE_INTEGER old_size{};
    LARGE_INTEGER start{};
    const long long size = static_cast<long long>(text.size());
    bool ok = GetFileSizeEx(file.get(), &old_size) != FALSE;
    if (ok && size > old_size.QuadPart)
        ok = SetLength(file.get(), size);
    if (ok)
    {
        std::string padded = text;
        padded.resize(static_cast<size_t>((std::max)(size, old_size.QuadPart)), '\n');
        ok = SetFilePointerEx(file.get(), start, nullptr, FILE_BEGIN) && WriteAll(file.get(), padded);
    }
    if (ok)
        SetLength(file.get(), size);
    UnlockFileEx(file.get(), 0, MAXDWORD, MAXDWORD, &whole);
    return ok;
}
} // namespace

namespace SafeFile
{
std::optional<std::string> ReadWholeFile(const std::filesystem::path &path)
{
    const FileHandle file(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, OPEN_EXISTING);
    if (!file)
    {
        const DWORD error = GetLastError();
        if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
            return std::string();
        return std::nullopt;
    }
    std::string text;
    char buffer[16384];
    DWORD got = 0;
    do
    {
        if (!ReadFile(file.get(), buffer, sizeof(buffer), &got, nullptr))
            return std::nullopt;
        text.append(buffer, got);
    } while (got != 0);
    return text;
}

bool ReplaceFileText(const std::filesystem::path &path, const std::string &text)
{
    std::filesystem::path temp_path = path;
    temp_path += L".tmp";
    ClearReadOnlyAttribute(path);
    ClearReadOnlyAttribute(temp_path);
    {
        const FileHandle temp(temp_path, GENERIC_WRITE, FILE_SHARE_READ, CREATE_ALWAYS);
        if (!temp || !WriteAll(temp.get(), text))
            return false;
    }
    if (MoveFileExW(temp_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        return true;
    if (!OverwriteInPlace(path, text))
        return false;
    std::error_code error;
    std::filesystem::remove(temp_path, error);
    return true;
}
} // namespace SafeFile
