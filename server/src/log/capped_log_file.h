#pragma once

#include <windows.h>

#include <functional>
#include <string>

namespace DiagnosticLog
{
struct Stamp
{
    SYSTEMTIME time{};
    DWORD thread_id = 0;

    static Stamp Now();
};

class CappedLogFile
{
  public:
    CappedLogFile() = default;
    CappedLogFile(std::wstring path, unsigned long long max_bytes) : path_(std::move(path)), max_bytes_(max_bytes)
    {
    }

    void Append(const std::wstring &line, const std::function<std::wstring()> &session_header,
                const Stamp &stamp = Stamp::Now());

    const std::wstring &path() const
    {
        return path_;
    }

  private:
    bool Rotate();
    void AppendRecord(const std::wstring &line, const Stamp &stamp) const;

    std::wstring path_;
    unsigned long long max_bytes_ = 0;
    bool headed_ = false;
};
} // namespace DiagnosticLog
