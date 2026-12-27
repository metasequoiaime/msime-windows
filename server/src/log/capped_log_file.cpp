#include "capped_log_file.h"

#include <windows.h>

#include "utils/common_utils.h"

namespace
{
std::wstring Format(const SYSTEMTIME &now)
{
    wchar_t buffer[40]{};
    swprintf_s(buffer, L"%04u-%02u-%02u %02u:%02u:%02u.%03u", static_cast<unsigned>(now.wYear),
               static_cast<unsigned>(now.wMonth), static_cast<unsigned>(now.wDay), static_cast<unsigned>(now.wHour),
               static_cast<unsigned>(now.wMinute), static_cast<unsigned>(now.wSecond),
               static_cast<unsigned>(now.wMilliseconds));
    return buffer;
}
} // namespace

namespace DiagnosticLog
{
Stamp Stamp::Now()
{
    Stamp stamp;
    GetLocalTime(&stamp.time);
    stamp.thread_id = GetCurrentThreadId();
    return stamp;
}

bool CappedLogFile::Rotate()
{
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if (!GetFileAttributesExW(path_.c_str(), GetFileExInfoStandard, &attributes))
        return true;
    const unsigned long long size =
        (static_cast<unsigned long long>(attributes.nFileSizeHigh) << 32) | attributes.nFileSizeLow;
    if (size < max_bytes_)
        return true;
    if (!MoveFileExW(path_.c_str(), (path_ + L".1").c_str(), MOVEFILE_REPLACE_EXISTING))
        return false;
    headed_ = false;
    return true;
}

void CappedLogFile::AppendRecord(const std::wstring &line, const Stamp &stamp) const
{
    const std::wstring record = Format(stamp.time) + L" [p" + std::to_wstring(GetCurrentProcessId()) + L":t" +
                                std::to_wstring(stamp.thread_id) + L"] " + line + L"\r\n";
    const std::string utf8 = wstring_to_string(record);

    HANDLE file = CreateFileW(path_.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD written = 0;
    if (GetLastError() != ERROR_ALREADY_EXISTS)
    {
        const char bom[] = "\xEF\xBB\xBF";
        WriteFile(file, bom, 3, &written, nullptr);
    }
    WriteFile(file, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr);
    CloseHandle(file);
}

void CappedLogFile::Append(const std::wstring &line, const std::function<std::wstring()> &session_header,
                           const Stamp &stamp)
{
    if (!Rotate())
        return;
    if (!headed_)
    {
        AppendRecord(session_header(), stamp);
        headed_ = true;
    }
    AppendRecord(line, stamp);
}
} // namespace DiagnosticLog
