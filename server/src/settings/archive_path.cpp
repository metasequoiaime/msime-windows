#include "archive_path.h"

#include <cctype>
#include <string>

namespace archive_path
{
namespace
{

// Windows 在路径中间也会解析设备名：staging 目录下出现 "CON" 或 "NUL.txt" 这样的段，打开的就是设备而不是文件。
bool IsReservedDeviceName(std::string_view segment)
{
    const std::size_t dot = segment.find('.');
    std::string base(segment.substr(0, dot));
    for (char &ch : base)
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (base == "CON" || base == "PRN" || base == "AUX" || base == "NUL" || base == "CONIN$" || base == "CONOUT$")
        return true;
    return base.size() == 4 && (base.compare(0, 3, "COM") == 0 || base.compare(0, 3, "LPT") == 0) && base[3] >= '1' &&
           base[3] <= '9';
}

} // namespace

bool IsSafeArchivePath(std::string_view path)
{
    if (path.empty() || path.size() > 1024)
        return false;
    if (path.front() == '/')
        return false;
    if (path.size() >= 2 && std::isalpha(static_cast<unsigned char>(path[0])) && path[1] == ':')
        return false;
    for (const char ch : path)
    {
        const unsigned char byte = static_cast<unsigned char>(ch);
        if (byte == '\\' || byte == ':' || byte < 0x20 || byte == 0x7F)
            return false;
    }

    std::size_t start = 0;
    while (start <= path.size())
    {
        const std::size_t end = path.find('/', start);
        const std::string_view segment =
            end == std::string_view::npos ? path.substr(start) : path.substr(start, end - start);
        if (segment.empty() || segment == "." || segment == "..")
            return false;
        if (segment.back() == '.' || segment.back() == ' ')
            return false;
        if (IsReservedDeviceName(segment))
            return false;
        if (end == std::string_view::npos)
            break;
        start = end + 1;
    }
    return true;
}

} // namespace archive_path
