#include "candidate_diag_log.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "capped_log_file.h"
#include "config/ime_config.h"
#include "diagnostic_log_naming.h"
#include "log_line_queue.h"
#include "msime_version.h"
#include "utils/common_utils.h"

namespace
{
constexpr unsigned long long kMaxLogBytes = 4ull * 1024ull * 1024ull;

// Shared budget for both channels. The folder is a diagnostic aid, not an
// archive, and every session adds one or two files.
constexpr size_t kMaxLogFiles = 10;

// How many names to try when another process already wrote a file for the same
// second before giving up and keeping the name of the last attempt.
constexpr unsigned kMaxNameAttempts = 100;

constexpr std::size_t kMaxPendingBytes = 2 * 1024 * 1024;

constexpr std::chrono::seconds kExitDrainTimeout{2};

struct ChannelState
{
    bool resolved = false;
    DiagnosticLog::CappedLogFile file;
};

std::wstring EnsureDirectory(const std::wstring &path)
{
    if (path.empty())
        return {};
    if (!CreateDirectoryW(path.c_str(), nullptr))
    {
        if (GetLastError() != ERROR_ALREADY_EXISTS)
            return {};
        const DWORD attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0)
            return {};
    }
    return path;
}

std::wstring ResolveLogDirectory()
{
    // The data directory follows the location picked during setup, so the logs
    // stay next to the dictionaries instead of in the user's own folders. It is
    // deliberately not the Desktop: that folder belongs to the user, may be
    // synced to OneDrive and hides when it is redirected.
    const std::wstring data_directory = CommonUtils::get_ime_data_path_w();
    if (!data_directory.empty())
    {
        // A development profile can point the data directory at a folder that
        // does not exist yet; create it before the logs subfolder.
        EnsureDirectory(data_directory);
        std::wstring logs = EnsureDirectory(DiagnosticLogNaming::DirectoryFor(data_directory));
        if (!logs.empty())
            return logs;
    }

    // An offline redirected profile can leave the data directory unavailable;
    // diagnostics must still land somewhere the user can find and send.
    wchar_t temp_path[MAX_PATH]{};
    const DWORD temp_length = GetTempPathW(MAX_PATH, temp_path);
    if (temp_length != 0 && temp_length < MAX_PATH)
        return EnsureDirectory(std::wstring(temp_path) + L"metasequoiaime-logs");
    return {};
}

std::wstring SessionHeaderLine()
{
    const std::wstring server_state = GetConfiguredDiagnosticLogEnabled() ? L"on" : L"off";
    const std::wstring tsf_state = GetConfiguredTsfDiagnosticLogEnabled() ? L"on" : L"off";
    return L"[session] version=" + string_to_wstring(MSIME_PRODUCT_VERSION) + L" server_log=" + server_state +
           L" tsf_log=" + tsf_state;
}

class LogFiles
{
  public:
    void Write(const DiagnosticLog::Line &line)
    {
        const bool tsf = line.channel == DiagnosticLog::Channel::Tsf;
        ChannelState &state = tsf ? tsf_ : server_;
        Open(state, tsf ? DiagnosticLogNaming::kTsfChannel : DiagnosticLogNaming::kServerChannel, line.stamp.time);
        if (!state.file.path().empty())
            state.file.Append(line.text, SessionHeaderLine, line.stamp);
    }

  private:
    // Deletes the oldest files once the folder holds more than the budget. Only
    // names carrying our prefix are touched; dictionary-build.log and anything the
    // user put there stays. Files still in use by either channel are skipped:
    // removing one would silently restart that session's file.
    void Prune(const std::wstring &directory) const
    {
        WIN32_FIND_DATAW entry{};
        const std::wstring pattern = directory + L"\\" + DiagnosticLogNaming::kFilePrefix + L"*";
        HANDLE find = FindFirstFileW(pattern.c_str(), &entry);
        if (find == INVALID_HANDLE_VALUE)
            return;

        std::vector<std::wstring> names;
        do
        {
            if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
                continue;
            names.emplace_back(entry.cFileName);
        } while (FindNextFileW(find, &entry));
        FindClose(find);

        // The current file is not on disk yet when a channel opens, so leaving one
        // slot for it keeps the folder at the budget after the first write.
        if (names.size() < kMaxLogFiles)
            return;
        std::sort(names.begin(), names.end());
        size_t excess = names.size() + 1 - kMaxLogFiles;
        for (const std::wstring &name : names)
        {
            if (excess == 0)
                break;
            const std::wstring path = directory + L"\\" + name;
            if (path == server_.file.path() || path == tsf_.file.path())
                continue;
            if (DeleteFileW(path.c_str()))
                --excess;
        }
    }

    void Open(ChannelState &state, const wchar_t *channel, const SYSTEMTIME &first_line_time)
    {
        if (state.resolved)
            return;
        state.resolved = true;

        if (!directory_)
            directory_ = ResolveLogDirectory();
        const std::wstring &directory = *directory_;
        if (directory.empty())
            return;

        for (unsigned sequence = 1; sequence <= kMaxNameAttempts; ++sequence)
        {
            const std::wstring candidate =
                directory + L"\\" + DiagnosticLogNaming::FileNameFor(channel, first_line_time, sequence);
            if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES)
            {
                state.file = DiagnosticLog::CappedLogFile(candidate, kMaxLogBytes);
                break;
            }
        }
        if (!state.file.path().empty())
            Prune(directory);
    }

    std::optional<std::wstring> directory_;
    ChannelState server_;
    ChannelState tsf_;
};

std::atomic<DiagnosticLog::LineQueue *> g_queue{nullptr};

DiagnosticLog::LineQueue &Queue()
{
    static DiagnosticLog::LineQueue *const queue = [] {
        auto *created = new DiagnosticLog::LineQueue(
            kMaxPendingBytes,
            [files = std::make_shared<LogFiles>()](const DiagnosticLog::Line &line) { files->Write(line); });
        g_queue.store(created);
        return created;
    }();
    return *queue;
}

void Post(DiagnosticLog::Channel channel, const std::wstring &line)
{
    try
    {
        Queue().Post({channel, DiagnosticLog::Stamp::Now(), line});
    }
    catch (...)
    {
        // Diagnostics must never affect the input path.
    }
}
} // namespace

namespace DiagnosticLog
{
bool IsEnabled()
{
    return GetConfiguredDiagnosticLogEnabled();
}

void Write(const std::wstring &line)
{
    Post(Channel::Server, line);
}

void WriteTsf(const std::wstring &line)
{
    Post(Channel::Tsf, line);
}

void Flush()
{
    if (LineQueue *queue = g_queue.load())
        queue->Drain(kExitDrainTimeout);
}
} // namespace DiagnosticLog
