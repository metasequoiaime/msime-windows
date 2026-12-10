#include "bz2_tar.h"

#include "archive_path.h"

#include <bzlib.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <limits>
#include <utility>

namespace bz2_tar
{
namespace
{

namespace fs = std::filesystem;

constexpr std::size_t kBlockSize = 512;
constexpr std::size_t kBufferSize = 64 * 1024;
// 构造过的包能塞几十万条空成员把解压拖死；模型包只有几十条。
constexpr std::size_t kMaxEntries = 100000;
// GNU 的长文件名头（'L'/'K'）与 pax 头（'x'）都只是字符串，不该有几百 KB。
constexpr unsigned long long kMaxMetaSize = 1024 * 1024;

// tar 头里各字段的位置。
constexpr std::size_t kNameOffset = 0;
constexpr std::size_t kNameLength = 100;
constexpr std::size_t kSizeOffset = 124;
constexpr std::size_t kSizeLength = 12;
constexpr std::size_t kChecksumOffset = 148;
constexpr std::size_t kChecksumLength = 8;
constexpr std::size_t kTypeOffset = 156;
constexpr std::size_t kLinkOffset = 157;
constexpr std::size_t kLinkLength = 100;
constexpr std::size_t kMagicOffset = 257;
constexpr std::size_t kPrefixOffset = 345;
constexpr std::size_t kPrefixLength = 155;

// bzip2 解码：从 Windows 句柄读压缩字节，吐出解压后的字节流。
// 逐段处理：pbzip2 会把包切成多段 bz2 流，解完一段还有非零输入就重开一个解码器接着解。
class BzDecoder
{
  public:
    explicit BzDecoder(HANDLE file) : file_(file), input_(kBufferSize)
    {
    }
    ~BzDecoder()
    {
        if (started_)
            BZ2_bzDecompressEnd(&stream_);
    }
    BzDecoder(const BzDecoder &) = delete;
    BzDecoder &operator=(const BzDecoder &) = delete;

    // 解出至多 want 字节。读到流的结尾时 got 可以是 0（之后一直为 0），出错才返回 false。
    bool Read(char *out, std::size_t want, std::size_t &got, std::string &error)
    {
        got = 0;
        if (want == 0)
            return true;
        if (!started_ && !Start(error))
            return false;
        while (got < want && !finished_)
        {
            if (stream_.avail_in == 0 && !Fill(error))
                return false;
            if (stream_.avail_in == 0)
            {
                // 输入已经读完，解码器却没报流结束：包被截断了。
                error = "压缩包不完整（bzip2 数据提前结束）";
                return false;
            }
            stream_.next_out = out + got;
            stream_.avail_out = static_cast<unsigned int>(want - got);
            const int status = BZ2_bzDecompress(&stream_);
            got = want - stream_.avail_out;
            if (status == BZ_STREAM_END)
            {
                if (!AfterStream(error))
                    return false;
            }
            else if (status != BZ_OK)
            {
                if (status == BZ_DATA_ERROR_MAGIC && streams_ > 1)
                    error = "压缩包已损坏（多段数据里有一段不是 bzip2）";
                else if (status == BZ_DATA_ERROR_MAGIC)
                    error = "压缩包不是 bzip2 格式（后缀或内容不符）";
                else
                    error = "压缩包已损坏（bzip2 解压失败）";
                return false;
            }
        }
        return true;
    }

    // 已消耗的压缩字节数：报进度用，最多超前一个输入缓冲。
    unsigned long long Consumed() const
    {
        return bytes_read_ - stream_.avail_in;
    }

  private:
    bool Start(std::string &error)
    {
        std::memset(&stream_, 0, sizeof(stream_));
        if (BZ2_bzDecompressInit(&stream_, 0, 0) != BZ_OK)
        {
            error = "无法初始化 bzip2 解码器";
            return false;
        }
        started_ = true;
        ++streams_;
        return true;
    }

    bool Fill(std::string &error)
    {
        if (eof_)
            return true;
        DWORD read = 0;
        if (!ReadFile(file_, input_.data(), static_cast<DWORD>(input_.size()), &read, nullptr))
        {
            error = "无法读取压缩包";
            return false;
        }
        if (read == 0)
        {
            eof_ = true;
            return true;
        }
        bytes_read_ += read;
        stream_.next_in = input_.data();
        stream_.avail_in = read;
        return true;
    }

    static bool AllZero(const char *data, std::size_t size)
    {
        for (std::size_t index = 0; index < size; ++index)
        {
            if (data[index] != '\0')
                return false;
        }
        return true;
    }

    bool AfterStream(std::string &error)
    {
        while (stream_.avail_in == 0 && !eof_)
        {
            if (!Fill(error))
                return false;
        }
        // 末尾的零填充不是下一段流。
        if (stream_.avail_in == 0 || AllZero(stream_.next_in, stream_.avail_in))
        {
            finished_ = true;
            return true;
        }
        char *next = stream_.next_in;
        const unsigned int available = stream_.avail_in;
        BZ2_bzDecompressEnd(&stream_);
        if (!Start(error))
            return false;
        stream_.next_in = next;
        stream_.avail_in = available;
        return true;
    }

    HANDLE file_;
    bz_stream stream_{};
    std::vector<char> input_;
    unsigned long long bytes_read_ = 0;
    bool started_ = false;
    bool eof_ = false;
    bool finished_ = false;
    int streams_ = 0;
};

// tar 层面的顺序读取：头块、成员内容、填充都从这里走。
class Reader
{
  public:
    explicit Reader(HANDLE file) : decoder_(file)
    {
    }

    // 读满 size 字节；读不满就是包被截断了。
    bool ReadExact(char *out, std::size_t size, std::string &error)
    {
        std::size_t done = 0;
        while (done < size)
        {
            std::size_t got = 0;
            if (!decoder_.Read(out + done, size - done, got, error))
                return false;
            if (got == 0)
            {
                error = "压缩包不完整（bzip2 数据提前结束）";
                return false;
            }
            done += got;
        }
        return true;
    }

    // 读不到 size 字节（流刚好结束）不算错，got 会是 0 或更小的一块。
    bool ReadUpTo(char *out, std::size_t size, std::size_t &got, std::string &error)
    {
        return decoder_.Read(out, size, got, error);
    }

    bool Skip(unsigned long long size, std::string &error)
    {
        char buffer[kBufferSize];
        while (size > 0)
        {
            const std::size_t chunk = static_cast<std::size_t>((std::min)(size, sizeof(buffer)));
            if (!ReadExact(buffer, chunk, error))
                return false;
            size -= chunk;
        }
        return true;
    }

    unsigned long long Consumed() const
    {
        return decoder_.Consumed();
    }

  private:
    BzDecoder decoder_;
};

std::string Text(const char *field, std::size_t length)
{
    std::size_t size = 0;
    while (size < length && field[size] != '\0')
        ++size;
    return std::string(field, size);
}

// tar 的数字字段是八进制 ASCII（后面跟着空格或 NUL）；GNU 对超大值改用 base-256。
bool Number(const char *field, std::size_t length, unsigned long long &value)
{
    value = 0;
    const auto first = static_cast<unsigned char>(field[0]);
    if ((first & 0x80) != 0)
    {
        if ((first & 0x40) != 0) // 负数的大小或校验和都不合法
            return false;
        value = first & 0x3F;
        for (std::size_t index = 1; index < length; ++index)
        {
            // 12 字节的字段最多能装 94 位，超出 64 位的高位不能静默丢掉，否则一个巨大的 size 会读成小数。
            if (value > ((std::numeric_limits<unsigned long long>::max)() >> 8))
                return false;
            value = (value << 8) | static_cast<unsigned char>(field[index]);
        }
        return true;
    }
    bool started = false;
    for (std::size_t index = 0; index < length; ++index)
    {
        const char ch = field[index];
        if (ch == ' ' || ch == '\0')
        {
            // 右对齐的数字前面会垫空格，开始之前的空位直接跳过。
            if (!started)
                continue;
            break;
        }
        if (ch < '0' || ch > '7')
            return false;
        value = value * 8 + static_cast<unsigned long long>(ch - '0');
        started = true;
    }
    return true;
}

bool IsZeroBlock(const char *block)
{
    for (std::size_t index = 0; index < kBlockSize; ++index)
    {
        if (block[index] != '\0')
            return false;
    }
    return true;
}

// 头块自带的校验和：把校验和字段当空格算总和，旧 tar 用有符号字节，两种都认。
bool ChecksumMatches(const char *block)
{
    unsigned long long stored = 0;
    if (!Number(block + kChecksumOffset, kChecksumLength, stored))
        return false;
    long long unsigned_sum = 0;
    long long signed_sum = 0;
    for (std::size_t index = 0; index < kBlockSize; ++index)
    {
        const bool in_checksum = index >= kChecksumOffset && index < kChecksumOffset + kChecksumLength;
        const auto byte = static_cast<unsigned char>(in_checksum ? ' ' : block[index]);
        unsigned_sum += byte;
        signed_sum += static_cast<signed char>(in_checksum ? ' ' : block[index]);
    }
    return stored == static_cast<unsigned long long>(unsigned_sum) ||
           stored == static_cast<unsigned long long>(signed_sum);
}

std::string TrimTerminator(std::string text)
{
    while (!text.empty() && (text.back() == '\0' || text.back() == '\n'))
        text.pop_back();
    return text;
}

// pax 头（'x'/'g'）的正文是一串「长度 键=值\n」；只认路径、链接目标与大小。
void ParsePax(const std::string &payload, std::string &path, std::string &link, bool &has_size,
              unsigned long long &size)
{
    std::size_t at = 0;
    while (at < payload.size())
    {
        std::size_t newline = payload.find('\n', at);
        if (newline == std::string::npos)
            newline = payload.size();
        const std::string line = payload.substr(at, newline - at);
        at = newline + 1;
        const std::size_t space = line.find(' ');
        if (space == std::string::npos)
            continue;
        const std::string record = line.substr(space + 1);
        const std::size_t equals = record.find('=');
        if (equals == std::string::npos)
            continue;
        const std::string key = record.substr(0, equals);
        const std::string value = record.substr(equals + 1);
        if (key == "path")
            path = value;
        else if (key == "linkpath")
            link = value;
        else if (key == "size" && !value.empty() && value.size() < 20)
        {
            size = 0;
            has_size = true;
            for (const char ch : value)
            {
                if (ch < '0' || ch > '9')
                {
                    has_size = false;
                    break;
                }
                size = size * 10 + static_cast<unsigned long long>(ch - '0');
            }
        }
    }
}

bool Utf8ToWide(const std::string &text, std::wstring &wide)
{
    wide.clear();
    if (text.empty())
        return true;
    const int length =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0)
        return false;
    wide.resize(static_cast<std::size_t>(length));
    return MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), wide.data(),
                               length) == length;
}

// tar -C dir . 打的包会把成员名写成 ./pkg/x，GNU tar 解包时也会去掉开头的 /：成员名与硬链接目标共用这一步，
// 两处归一化不许分叉。
std::string NormalizeMemberName(std::string name)
{
    for (;;)
    {
        if (!name.empty() && name.front() == '/')
        {
            name.erase(0, 1);
            continue;
        }
        if (name.compare(0, 2, "./") == 0)
        {
            name.erase(0, 2);
            continue;
        }
        return name;
    }
}

// 路径里有 `..` 段就是冲着爬出目录来的，不管点没点名都按坏包处理。
bool HasParentSegment(const std::string &path)
{
    std::size_t start = 0;
    while (start <= path.size())
    {
        const std::size_t end = path.find('/', start);
        if (path.compare(start, end == std::string::npos ? std::string::npos : end - start, "..") == 0)
            return true;
        if (end == std::string::npos)
            return false;
        start = end + 1;
    }
    return false;
}

void AppendSegment(std::string &path, const std::string &segment)
{
    if (!path.empty())
        path.push_back('/');
    path += segment;
}

// 链接目标按 base 解析成模型内的路径；绝对路径、爬出模型的 `..`、反斜杠或盘符一律拒绝。
bool ResolveInside(const std::string &base, const std::string &target, std::string &resolved)
{
    if (!target.empty() && (target.front() == '/' || target.front() == '\\'))
        return false;
    std::string parts = base;
    std::size_t start = 0;
    while (start <= target.size())
    {
        const std::size_t end = target.find('/', start);
        const std::string part = end == std::string::npos ? target.substr(start) : target.substr(start, end - start);
        if (part.empty() || part == ".")
        {
            // 重复斜杠与结尾斜杠只是写法，不占层级。
        }
        else if (part == "..")
        {
            if (parts.empty())
                return false;
            const std::size_t slash = parts.rfind('/');
            parts = slash == std::string::npos ? std::string() : parts.substr(0, slash);
        }
        else
        {
            if (part.find('\\') != std::string::npos || part.find(':') != std::string::npos)
                return false;
            AppendSegment(parts, part);
        }
        if (end == std::string::npos)
            break;
        start = end + 1;
    }
    if (parts.empty())
        return false;
    resolved = std::move(parts);
    return true;
}

class Extractor
{
  public:
    Extractor(HANDLE archive, fs::path destination, const Spec &spec, const std::function<void(int)> &on_progress)
        : reader_(archive), destination_(std::move(destination)), spec_(spec), on_progress_(on_progress)
    {
    }

    bool Run(std::string &error)
    {
        bool ok = Walk() && MaterializeLinks();
        if (!ok)
        {
            error = error_;
            return false;
        }
        Report(100);
        return true;
    }

  private:
    struct PendingLink
    {
        std::string relative;    // root 之后、strip 之前，链接目标按它解析
        std::string destination; // 落盘用的相对路径
        std::string target;
        bool symbolic = false;
    };

    bool Fail(std::string message)
    {
        error_ = std::move(message);
        return false;
    }

    void Report(unsigned long long consumed)
    {
        if (!on_progress_ || spec_.compressed_size <= 0)
            return;
        const auto total = static_cast<unsigned long long>(spec_.compressed_size);
        const int percent = static_cast<int>((std::min)(100ULL, consumed * 100 / total));
        Report(percent);
    }

    void Report(int percent)
    {
        if (!on_progress_ || percent == reported_)
            return;
        reported_ = percent;
        on_progress_(percent);
    }

    // 成员名 → root 之后的相对路径。包外的成员（打包工具夹带的 pax_global_header、__MACOSX/、
    // 同级 LICENSE）直接跳过：root 对不上时一个文件也解不出来，交给调用方逐文件报缺，比一句“结构不符”清楚。
    // 只有爬出目录的 `..` 在这里判坏；尾随点号、设备名之类 Windows 落不了盘的名字留到确定要解出时再查，
    // 免得包里一个用不到的 test_wavs/aux.wav 拖垮整次安装。
    bool RelativeUnderRoot(const std::string &member, std::string &relative)
    {
        std::string trimmed = NormalizeMemberName(member);
        while (!trimmed.empty() && trimmed.back() == '/')
            trimmed.pop_back();
        if (trimmed == spec_.root)
        {
            relative.clear();
            return true;
        }
        const std::string prefix = spec_.root + "/";
        if (trimmed.size() <= prefix.size() || trimmed.compare(0, prefix.size(), prefix) != 0)
        {
            relative.clear();
            return true;
        }
        relative = trimmed.substr(prefix.size());
        if (HasParentSegment(relative))
            return Fail("压缩包里的路径不安全：" + member);
        return true;
    }

    bool Wanted(const std::string &relative) const
    {
        for (const std::string &wanted : spec_.wanted)
        {
            if (relative.size() < wanted.size() || relative.compare(0, wanted.size(), wanted) != 0)
                continue;
            if (relative.size() == wanted.size() || relative[wanted.size()] == '/')
                return true;
        }
        return false;
    }

    // 落盘位置：丢掉前 strip 段后还剩几段。
    bool Landing(const std::string &relative, std::string &landing) const
    {
        std::size_t start = 0;
        for (int index = 0; index < spec_.strip; ++index)
        {
            const std::size_t slash = relative.find('/', start);
            if (slash == std::string::npos)
                return false;
            start = slash + 1;
        }
        landing = relative.substr(start);
        return !landing.empty();
    }

    bool DestinationFor(const std::string &landing, fs::path &path)
    {
        std::wstring wide;
        if (!Utf8ToWide(landing, wide))
            return Fail("压缩包里的文件名不是 UTF-8：" + landing);
        path = destination_ / fs::path(wide);
        return true;
    }

    bool SkipPadding(unsigned long long size)
    {
        const unsigned long long padding = (kBlockSize - size % kBlockSize) % kBlockSize;
        return padding == 0 || reader_.Skip(padding, error_);
    }

    bool CopyPayload(unsigned long long size, std::string &payload)
    {
        payload.resize(static_cast<std::size_t>(size));
        return reader_.ReadExact(payload.data(), payload.size(), error_);
    }

    // 无关成员也要把内容读完，才能走到下一个头。
    bool SkipEntry(unsigned long long size)
    {
        if (!reader_.Skip(size, error_) || !SkipPadding(size))
            return false;
        // 跳过的成员也报进度：模型包只取自己那几个文件，不报的话进度条会长时间不动。
        Report(reader_.Consumed());
        return true;
    }

    bool CreateDirectories(const fs::path &path, const std::string &landing)
    {
        std::error_code ec;
        fs::create_directories(path, ec);
        if (ec)
            return Fail("无法创建目录：" + landing);
        return true;
    }

    bool WriteEntry(const fs::path &destination, const std::string &landing, unsigned long long size)
    {
        if (!CreateDirectories(destination.parent_path(), landing))
            return false;
        std::ofstream out(destination, std::ios::binary | std::ios::trunc);
        if (!out)
            return Fail("无法写入模型文件，请检查磁盘空间与权限");
        char buffer[kBufferSize];
        unsigned long long left = size;
        while (left > 0)
        {
            const std::size_t chunk = static_cast<std::size_t>((std::min)(left, sizeof(buffer)));
            if (!reader_.ReadExact(buffer, chunk, error_))
                return false;
            if (spec_.budget != 0 && written_ + chunk > spec_.budget)
                return Fail("压缩包解出的内容超出预期，已中止");
            written_ += chunk;
            out.write(buffer, static_cast<std::streamsize>(chunk));
            if (!out)
                return Fail("无法写入模型文件，请检查磁盘空间与权限");
            left -= chunk;
            Report(reader_.Consumed());
        }
        // 最后一段缓冲在关闭时才真正落盘；交给析构就没人看它成没成，截断的模型会被当成装好了。
        out.close();
        if (!out)
            return Fail("无法写入模型文件，请检查磁盘空间与权限");
        return SkipPadding(size);
    }

    void DropPendingLink(const std::string &landing)
    {
        pending_.erase(std::remove_if(pending_.begin(), pending_.end(),
                                      [&landing](const PendingLink &link) { return link.destination == landing; }),
                       pending_.end());
    }

    bool Walk()
    {
        std::string long_name;
        std::string long_link;
        std::string pax_path;
        std::string pax_link;
        bool pax_has_size = false;
        unsigned long long pax_size = 0;
        std::vector<char> block(kBlockSize);
        std::size_t entries = 0;
        for (;;)
        {
            std::size_t got = 0;
            if (!reader_.ReadUpTo(block.data(), block.size(), got, error_))
                return false;
            if (got == 0)
                break; // 流的结尾，没有结束块也算完
            if (got != block.size())
                return Fail("压缩包已损坏（tar 头不完整）");
            if (IsZeroBlock(block.data()))
                break; // 结束块；后面的填充不用再看
            if (++entries > kMaxEntries)
                return Fail("压缩包成员过多，已中止");
            if (!ChecksumMatches(block.data()))
                return Fail("压缩包已损坏（tar 头校验和不符）");
            unsigned long long size = 0;
            if (!Number(block.data() + kSizeOffset, kSizeLength, size))
                return Fail("压缩包已损坏（成员大小不可读）");
            const char type = block[kTypeOffset];

            if (type == 'L' || type == 'K' || type == 'x' || type == 'g')
            {
                if (size > kMaxMetaSize)
                    return Fail("压缩包已损坏（元数据头异常）");
                std::string payload;
                if (!CopyPayload(size, payload) || !SkipPadding(size))
                    return false;
                if (type == 'L')
                    long_name = TrimTerminator(std::move(payload));
                else if (type == 'K')
                    long_link = TrimTerminator(std::move(payload));
                else if (type == 'x')
                    ParsePax(payload, pax_path, pax_link, pax_has_size, pax_size);
                // 'g' 是全局头，GNU 只往里写 comment，模型包用不到：读完丢掉，不拿它的 size 当后续成员的。
                Report(reader_.Consumed());
                continue;
            }

            std::string name = Text(block.data() + kNameOffset, kNameLength);
            std::string link = Text(block.data() + kLinkOffset, kLinkLength);
            // ustar 的 prefix 只在 POSIX 头里有。GNU oldgnu 的 magic 同样以 "ustar" 开头，区别在 magic 的第
            // 6 字节：POSIX 写 0，oldgnu 写空格，并且 oldgnu 的 345..368 放的是 atime，当成 prefix 拼进名字
            // 会把好好的包解坏。
            const bool posix_header =
                std::memcmp(block.data() + kMagicOffset, "ustar", 5) == 0 && block[kMagicOffset + 5] == '\0';
            if (posix_header)
            {
                const std::string prefix = Text(block.data() + kPrefixOffset, kPrefixLength);
                if (!prefix.empty())
                {
                    // 名字字段占满 100 字节时 GNU 与 libarchive 直接拼 prefix，中间不插分隔符；插了就对不上包里的名字。
                    name = name.size() == kNameLength ? prefix + name : prefix + "/" + name;
                }
            }
            if (!long_name.empty())
                name = std::move(long_name);
            if (!long_link.empty())
                link = std::move(long_link);
            if (!pax_path.empty())
                name = std::move(pax_path);
            if (!pax_link.empty())
                link = std::move(pax_link);
            if (pax_has_size)
            {
                size = pax_size;
                pax_has_size = false;
            }
            long_name.clear();
            long_link.clear();
            pax_path.clear();
            pax_link.clear();

            if (name.empty())
                return Fail("压缩包已损坏（成员名为空）");
            std::string relative;
            if (!RelativeUnderRoot(name, relative))
                return false;
            std::string landing;
            if (relative.empty() || !Wanted(relative) || !Landing(relative, landing))
            {
                if (!SkipEntry(size))
                    return false;
                continue;
            }
            // 要落盘的成员才按 Windows 的文件名规则查：尾随空格/点号、设备名、冒号一律拒绝。
            if (!archive_path::IsSafeArchivePath(relative))
                return Fail("压缩包里的路径不安全：" + name);
            fs::path destination;
            if (!DestinationFor(landing, destination))
                return false;

            // 同名成员以包里靠后的为准（与 tar 一致）：链接要等到最后才物化，先出现的同名链接得在这里作废，
            // 不然它会在收尾时把后来的普通文件盖掉。
            DropPendingLink(landing);
            if (type == '5')
            {
                if (!CreateDirectories(destination, landing) || !SkipEntry(size))
                    return false;
            }
            else if (type == '0' || type == '\0' || type == '7')
            {
                if (!WriteEntry(destination, landing, size))
                    return false;
            }
            else if (type == '1' || type == '2')
            {
                pending_.push_back({relative, landing, link, type == '2'});
                if (!SkipEntry(size))
                    return false;
            }
            else
            {
                // 设备节点、FIFO 之类不会出现在模型包里，跳过。
                if (!SkipEntry(size))
                    return false;
            }
        }
        return true;
    }

    // 软硬链接解不出真的链接来（Windows 上没有符号链接权限），一律改成副本；等所有普通文件落盘后再做。
    bool MaterializeLinks()
    {
        std::vector<PendingLink> pending = std::move(pending_);
        pending_.clear();
        // 链接可以串成 A→B→C：一轮只做这轮能落地的，只要每轮都有进展就接着跑（链再长也最多 N 轮），
        // 哪一轮一个也落不了地才算坏包。
        while (!pending.empty())
        {
            std::vector<PendingLink> left;
            for (const PendingLink &link : pending)
            {
                bool retry = false;
                if (!Materialize(link, retry))
                    return false;
                if (retry)
                    left.emplace_back(link);
            }
            if (left.empty())
                return true;
            if (left.size() == pending.size())
                break; // 这一轮一个也没落地，再多跑也不会变
            pending = std::move(left);
        }
        if (pending.empty())
            return true;
        return Fail("压缩包里的链接指向不存在的位置或不是普通文件：" + pending.front().destination);
    }

    // retry 为 true 表示目标还没落盘，值得下一轮再试；其余失败都是直接报错。
    bool Materialize(const PendingLink &pending, bool &retry)
    {
        retry = false;
        std::string inside;
        if (pending.symbolic)
        {
            // 软链接的目标相对成员自己所在的目录，按剥掉 root 之前的相对路径解析。
            const std::size_t slash = pending.relative.rfind('/');
            const std::string base = slash == std::string::npos ? std::string() : pending.relative.substr(0, slash);
            if (!ResolveInside(base, pending.target, inside))
                return Fail("压缩包里的链接指向模型外的位置：" + pending.destination);
        }
        else
        {
            // 硬链接的目标是包内成员全名，带 root 前缀。
            const std::string trimmed = NormalizeMemberName(pending.target);
            const std::string prefix = spec_.root + "/";
            if (trimmed.size() <= prefix.size() || trimmed.compare(0, prefix.size(), prefix) != 0)
                return Fail("压缩包里的链接指向模型外的位置：" + pending.destination);
            inside = trimmed.substr(prefix.size());
        }
        // 链接目标与成员名用同一套判定：尾随空格/点号、设备名、内嵌 NUL 一律拒绝，两处规则不许分叉。
        if (!archive_path::IsSafeArchivePath(inside))
            return Fail("压缩包里的链接指向模型外的位置：" + pending.destination);
        std::string landing;
        if (!Landing(inside, landing))
            return Fail("压缩包里的链接指向模型外的位置：" + pending.destination);
        fs::path from;
        fs::path to;
        if (!DestinationFor(landing, from) || !DestinationFor(pending.destination, to))
            return false;
        std::error_code ec;
        if (!fs::is_regular_file(from, ec) || ec)
        {
            retry = true;
            return true;
        }
        const auto size = fs::file_size(from, ec);
        if (ec)
        {
            retry = true;
            return true;
        }
        if (spec_.budget != 0 && written_ + size > spec_.budget)
            return Fail("压缩包解出的内容超出预期，已中止");
        written_ += size;
        if (!CreateDirectories(to.parent_path(), pending.destination))
            return false;
        fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
        if (ec)
            return Fail("无法写入模型文件，请检查磁盘空间与权限");
        Report(reader_.Consumed());
        return true;
    }

    Reader reader_;
    fs::path destination_;
    Spec spec_;
    const std::function<void(int)> &on_progress_;
    std::vector<PendingLink> pending_;
    unsigned long long written_ = 0;
    int reported_ = -1;
    std::string error_;
};

} // namespace

bool Extract(HANDLE archive, const std::filesystem::path &destination, const Spec &spec,
             const std::function<void(int percent)> &on_progress, std::string &error)
{
    if (archive == INVALID_HANDLE_VALUE || archive == nullptr)
    {
        error = "无法读取压缩包";
        return false;
    }
    if (spec.root.empty() || spec.wanted.empty())
    {
        error = "模型包清单不完整";
        return false;
    }
    LARGE_INTEGER zero{};
    if (!SetFilePointerEx(archive, zero, nullptr, FILE_BEGIN))
    {
        error = "无法读取压缩包";
        return false;
    }
    Extractor extractor(archive, destination, spec, on_progress);
    return extractor.Run(error);
}

} // namespace bz2_tar
