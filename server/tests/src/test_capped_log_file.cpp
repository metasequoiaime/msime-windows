#include "log/capped_log_file.h"
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace
{
std::string Contents(const std::filesystem::path &path)
{
    std::ifstream input(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

size_t CountOf(const std::string &text, const std::string &needle)
{
    size_t count = 0;
    for (size_t at = text.find(needle); at != std::string::npos; at = text.find(needle, at + 1))
        ++count;
    return count;
}
} // namespace

TEST_CASE(a_log_that_cannot_be_rotated_stops_growing_and_resumes_once_it_can)
{
    const std::filesystem::path directory =
        test::TempRoot() / (L"msime-capped-log-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    const std::filesystem::path path = directory / L"trace.log";
    constexpr unsigned long long kLimit = 400;
    constexpr size_t kOneRecord = 150;
    DiagnosticLog::CappedLogFile log(path.wstring(), kLimit);
    const auto header = [] { return std::wstring(L"[session]"); };
    const std::wstring line(40, L'x');

    log.Append(line, header);
    const HANDLE holder = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    for (int i = 0; i < 100; ++i)
        log.Append(line, header);
    const auto size_while_held = std::filesystem::file_size(path);
    CloseHandle(holder);
    REQUIRE(size_while_held <= kLimit + kOneRecord);
    const size_t written = CountOf(Contents(path), "xxxx\r\n");

    log.Append(L"after", header, {{2001, 2, 6, 3, 4, 5, 6, 7}, 42});
    REQUIRE_EQ(CountOf(Contents(path.wstring() + L".1"), "xxxx\r\n"), written);
    const std::string fresh = Contents(path);
    REQUIRE(fresh.find("[session]") != std::string::npos);
    REQUIRE(fresh.find("2001-02-03 04:05:06.007") != std::string::npos);
    REQUIRE(fresh.find(":t42] after") != std::string::npos);
    std::filesystem::remove_all(directory);
}
