#include "settings/bz2_tar.h"

#include <bzlib.h>
#include <Windows.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{

namespace fs = std::filesystem;

#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
            throw std::runtime_error("CHECK failed: " #expr " @ " __FILE__ ":" + std::to_string(__LINE__));            \
    } while (false)

void WriteOctal(std::string &block, std::size_t offset, std::size_t length, unsigned long long value)
{
    std::string text(length - 1, '0');
    for (std::size_t index = length - 1; index-- > 0;)
    {
        text[index] = static_cast<char>('0' + value % 8);
        value /= 8;
    }
    std::memcpy(&block[offset], text.data(), text.size());
    block[offset + length - 1] = ' ';
}

// tar 校验和：字段先按空格算，再把结果写回字段。
void FinishHeader(std::string &block)
{
    std::fill(&block[148], &block[148] + 8, ' ');
    unsigned sum = 0;
    for (const char ch : block)
        sum += static_cast<unsigned char>(ch);
    char field[8] = {};
    std::snprintf(field, sizeof(field), "%06o", sum);
    std::memcpy(&block[148], field, 6);
    block[154] = '\0';
    block[155] = ' ';
}

// pax 记录自带「<字节数> 」前缀，长度含前缀自身，所以前缀位数变了要重算。
std::string PaxRecord(const std::string &key_value)
{
    const std::string body = key_value + "\n";
    std::size_t length = body.size() + 2;
    std::string prefix = std::to_string(length) + " ";
    while (prefix.size() + body.size() != length)
    {
        length = prefix.size() + body.size();
        prefix = std::to_string(length) + " ";
    }
    return prefix + body;
}

// posix 为 true 时写 POSIX ustar 头（magic "ustar\0" + version "00"），prefix 落在 345；
// 否则写 GNU oldgnu 头（magic "ustar  \0"），那种头 345 之后是 atime，不是 prefix。
std::string MakeHeader(const std::string &name, unsigned long long size, char type, const std::string &link,
                       const std::string &prefix, bool posix)
{
    std::string block(512, '\0');
    std::memcpy(block.data(), name.data(), (std::min)(name.size(), static_cast<std::size_t>(100)));
    WriteOctal(block, 100, 8, 0644);
    WriteOctal(block, 108, 8, 0);
    WriteOctal(block, 116, 8, 0);
    WriteOctal(block, 124, 12, size);
    WriteOctal(block, 136, 12, 0);
    block[156] = type;
    std::memcpy(&block[157], link.data(), (std::min)(link.size(), static_cast<std::size_t>(100)));
    if (posix)
    {
        std::memcpy(&block[257], "ustar", 5);
        block[263] = '0';
        block[264] = '0';
        std::memcpy(&block[345], prefix.data(), (std::min)(prefix.size(), static_cast<std::size_t>(155)));
    }
    else
    {
        std::memcpy(&block[257], "ustar  ", 8);
    }
    std::memcpy(&block[265], "root", 4);
    std::memcpy(&block[297], "root", 4);
    FinishHeader(block);
    return block;
}

std::string Header(const std::string &name, unsigned long long size, char type, const std::string &link = {})
{
    return MakeHeader(name, size, type, link, std::string(), false);
}

class Tar
{
  public:
    void File(const std::string &name, const std::string &content)
    {
        data_ += Header(name, content.size(), '0');
        data_ += content;
        Pad(content.size());
    }
    void Dir(const std::string &name)
    {
        data_ += Header(name, 0, '5');
    }
    void Symlink(const std::string &name, const std::string &target)
    {
        data_ += Header(name, 0, '2', target);
    }
    void Hardlink(const std::string &name, const std::string &target)
    {
        data_ += Header(name, 0, '1', target);
    }
    // GNU 的长名：真名放在 '././@LongLink' 里，紧跟的头只带前 100 字节。
    void LongNameFile(const std::string &name, const std::string &content)
    {
        data_ += Header("././@LongLink", name.size() + 1, 'L');
        data_ += name;
        data_.push_back('\0');
        Pad(name.size() + 1);
        data_ += Header(name.substr(0, 100), content.size(), '0');
        data_ += content;
        Pad(content.size());
    }
    // pax 头：路径写在「<长度> path=<名字>\n」里。
    void PaxFile(const std::string &name, const std::string &content)
    {
        const std::string payload = PaxRecord("path=" + name);
        data_ += Header("PaxHeaders/x", payload.size(), 'x');
        data_ += payload;
        Pad(payload.size());
        data_ += Header("truncated-name", content.size(), '0');
        data_ += content;
        Pad(content.size());
    }
    // 全局 pax 头（'g'）：GNU 只往里写 comment，解压时读完丢掉。
    void GlobalHeader(const std::string &key_value)
    {
        const std::string payload = PaxRecord(key_value);
        data_ += Header("pax_global_header", payload.size(), 'g');
        data_ += payload;
        Pad(payload.size());
    }
    // POSIX ustar：超长名拆成 prefix（345）+ name（0）。
    void PosixFile(const std::string &prefix, const std::string &name, const std::string &content)
    {
        data_ += MakeHeader(name, content.size(), '0', std::string(), prefix, true);
        data_ += content;
        Pad(content.size());
    }
    // oldgnu 头的 345 之后是 atime，不该被当成 prefix 拼到名字前面。
    void FileWithAtime(const std::string &name, const std::string &content, const std::string &atime)
    {
        std::string block = Header(name, content.size(), '0');
        std::memcpy(&block[345], atime.data(), (std::min)(atime.size(), static_cast<std::size_t>(12)));
        FinishHeader(block);
        data_ += block;
        data_ += content;
        Pad(content.size());
    }
    // GNU 的长链接目标：'>100 字节的目标放在 '././@LongLink' 里。
    void LongLinkSymlink(const std::string &name, const std::string &target)
    {
        data_ += Header("././@LongLink", target.size() + 1, 'K');
        data_ += target;
        data_.push_back('\0');
        Pad(target.size() + 1);
        data_ += Header(name, 0, '2', target.substr(0, 100));
    }
    // pax 的 size 记录会覆盖头里声明的 size。每条记录自带「<字节数> 」前缀。
    void PaxFileWithSize(const std::string &name, const std::string &content, unsigned long long declared)
    {
        const std::string payload = PaxRecord("path=" + name) + PaxRecord("size=" + std::to_string(declared));
        data_ += Header("PaxHeaders/x", payload.size(), 'x');
        data_ += payload;
        Pad(payload.size());
        data_ += Header("truncated-name", 0, '0');
        data_ += content;
        Pad(content.size());
    }
    // 大小字段写成 GNU base-256：首字节 0x80，余下 11 字节大端。
    void FileWithBase256Size(const std::string &name, const std::string &size_bytes, const std::string &content)
    {
        std::string block = Header(name, 0, '0');
        block[124] = static_cast<char>(0x80);
        std::fill(&block[125], &block[136], '\0');
        std::memcpy(&block[136 - size_bytes.size()], size_bytes.data(), size_bytes.size());
        FinishHeader(block);
        data_ += block;
        data_ += content;
        Pad(content.size());
    }
    void TruncateBeforeEndBlocks()
    {
        truncate_ = true;
    }
    // 换个字节，模拟传输中损坏（校验和随之不符）。
    void CorruptAt(std::size_t offset)
    {
        if (offset < data_.size())
            data_[offset] = static_cast<char>(data_[offset] ^ 0xff);
    }
    std::string Bytes() const
    {
        if (truncate_)
            return data_;
        return data_ + std::string(1024, '\0');
    }

  private:
    void Pad(unsigned long long size)
    {
        const unsigned long long padding = (512 - size % 512) % 512;
        if (padding != 0)
            data_.append(static_cast<std::size_t>(padding), '\0');
    }

    std::string data_;
    bool truncate_ = false;
};

std::string Compress(const std::string &data)
{
    unsigned int size = static_cast<unsigned int>(data.size() * 1.01) + 600;
    std::string out(size, '\0');
    std::vector<char> input(data.begin(), data.end());
    const int status =
        BZ2_bzBuffToBuffCompress(out.data(), &size, input.data(), static_cast<unsigned int>(input.size()), 9, 0, 0);
    if (status != BZ_OK)
        throw std::runtime_error("BZ2_bzBuffToBuffCompress failed");
    out.resize(size);
    return out;
}

fs::path g_root;

fs::path WriteArchive(const std::string &name, const std::string &bytes)
{
    const fs::path path = g_root / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.close();
    CHECK(fs::exists(path));
    return path;
}

fs::path NewDestination(const std::string &name)
{
    const fs::path path = g_root / ("out-" + name);
    std::error_code ec;
    fs::remove_all(path, ec);
    return path;
}

bool Extract(const fs::path &archive, const fs::path &destination, const bz2_tar::Spec &spec, std::string &error)
{
    HANDLE file = CreateFileW(archive.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    int last = -1;
    const bool ok = bz2_tar::Extract(
        file, destination, spec,
        [&last](int percent) {
            CHECK(percent >= last && percent >= 0 && percent <= 100);
            last = percent;
        },
        error);
    CloseHandle(file);
    return ok;
}

std::string ReadAll(const fs::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

bz2_tar::Spec Spec(const std::vector<std::string> &wanted, int strip = 0)
{
    bz2_tar::Spec spec;
    spec.root = "pkg";
    spec.wanted = wanted;
    spec.strip = strip;
    spec.budget = 64ULL * 1024 * 1024;
    spec.compressed_size = 0;
    return spec;
}

void TestPicksWantedMembersOnly()
{
    Tar tar;
    tar.Dir("pkg/");
    tar.File("pkg/a.txt", "hello");
    tar.File("pkg/skip/me.txt", "nope");
    tar.File("pkg/sub/b.bin", std::string(700, 'b'));
    const fs::path archive = WriteArchive("pick.tar.bz2", Compress(tar.Bytes()));
    const fs::path destination = NewDestination("pick");
    std::string error;
    CHECK(Extract(archive, destination, Spec({"a.txt", "sub"}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "a.txt") == "hello");
    CHECK(fs::file_size(destination / "sub" / "b.bin") == 700);
    CHECK(!fs::exists(destination / "skip"));
    // 目录项与没点名的成员都不该解出东西来。
    CHECK(!fs::exists(destination / "pkg"));
}

void TestDirectoryWantedCoversSubtree()
{
    Tar tar;
    tar.Dir("pkg/modeldir");
    tar.File("pkg/modeldir/x.json", "{}");
    tar.File("pkg/modeldir/nested/y.bin", "y");
    tar.File("pkg/other/z.bin", "z");
    const fs::path archive = WriteArchive("dir.tar.bz2", Compress(tar.Bytes()));
    const fs::path destination = NewDestination("dir");
    std::string error;
    CHECK(Extract(archive, destination, Spec({"modeldir"}), error));
    CHECK(ReadAll(destination / "modeldir" / "x.json") == "{}");
    CHECK(ReadAll(destination / "modeldir" / "nested" / "y.bin") == "y");
    CHECK(!fs::exists(destination / "other"));
}

void TestStripDropsLeadingSegments()
{
    Tar tar;
    tar.File("pkg/lib/d.dll", "dll");
    const fs::path archive = WriteArchive("strip.tar.bz2", Compress(tar.Bytes()));
    const fs::path destination = NewDestination("strip");
    std::string error;
    CHECK(Extract(archive, destination, Spec({"lib/d.dll"}, 1), error));
    CHECK(ReadAll(destination / "d.dll") == "dll");
    CHECK(!fs::exists(destination / "lib"));
}

void TestLongNameAndPax()
{
    const std::string deep = "pkg/" + std::string(60, 'd') + "/" + std::string(60, 'e') + "/file.bin";
    Tar tar;
    tar.LongNameFile(deep, "long");
    tar.PaxFile("pkg/pax/name.bin", "pax");
    const fs::path archive = WriteArchive("long.tar.bz2", Compress(tar.Bytes()));
    const fs::path destination = NewDestination("long");
    std::string error;
    // 长名与 pax 头里写的都是 root 之后的完整相对路径，strip=0 原样落盘。
    CHECK(Extract(archive, destination,
                  Spec({std::string(60, 'd') + "/" + std::string(60, 'e') + "/file.bin", "pax/name.bin"}, 0), error));
    CHECK(ReadAll(destination / std::string(60, 'd') / std::string(60, 'e') / "file.bin") == "long");
    CHECK(ReadAll(destination / "pax" / "name.bin") == "pax");
}

void TestSymlinkBecomesCopy()
{
    Tar tar;
    tar.File("pkg/real.txt", "payload");
    tar.Symlink("pkg/link.txt", "real.txt");
    const fs::path archive = WriteArchive("link.tar.bz2", Compress(tar.Bytes()));
    const fs::path destination = NewDestination("link");
    std::string error;
    CHECK(Extract(archive, destination, Spec({"real.txt", "link.txt"}), error));
    CHECK(ReadAll(destination / "link.txt") == "payload");
    CHECK(!fs::is_symlink(destination / "link.txt"));
}

void TestUnsafeLinksAndPathsRejected()
{
    {
        Tar tar;
        tar.File("pkg/real.txt", "payload");
        tar.Symlink("pkg/link.txt", "../../outside.txt");
        const fs::path archive = WriteArchive("escalate.tar.bz2", Compress(tar.Bytes()));
        const fs::path destination = NewDestination("escalate");
        std::string error;
        CHECK(!Extract(archive, destination, Spec({"real.txt", "link.txt"}), error));
        CHECK(!error.empty());
        CHECK(!fs::exists(g_root / "outside.txt"));
    }
    {
        Tar tar;
        tar.File("pkg/../escape.txt", "evil");
        const fs::path archive = WriteArchive("dotdot.tar.bz2", Compress(tar.Bytes()));
        const fs::path destination = NewDestination("dotdot");
        std::string error;
        CHECK(!Extract(archive, destination, Spec({"escape.txt"}), error));
        CHECK(!fs::exists(g_root / "escape.txt"));
    }
    {
        // 包外的成员（同级的 LICENSE、pax_global_header、__MACOSX/）直接忽略，不影响包里该解的东西。
        Tar tar;
        tar.File("other/file.txt", "elsewhere");
        tar.File("pax_global_header", "52 comment=x\n");
        tar.File("pkg/a.txt", "hello");
        const fs::path archive = WriteArchive("outside.tar.bz2", Compress(tar.Bytes()));
        const fs::path destination = NewDestination("outside");
        std::string error;
        CHECK(Extract(archive, destination, Spec({"a.txt"}), error));
        CHECK(error.empty());
        CHECK(ReadAll(destination / "a.txt") == "hello");
        CHECK(!fs::exists(destination / "other"));
        CHECK(!fs::exists(destination / "file.txt"));
        CHECK(!fs::exists(destination / "pax_global_header"));
    }
}

void TestBudgetRejectsBomb()
{
    Tar tar;
    tar.File("pkg/big.bin", std::string(4096, 'x'));
    const fs::path archive = WriteArchive("bomb.tar.bz2", Compress(tar.Bytes()));
    const fs::path destination = NewDestination("bomb");
    std::string error;
    bz2_tar::Spec spec = Spec({"big.bin"});
    spec.budget = 1024;
    CHECK(!Extract(archive, destination, spec, error));
    CHECK(!error.empty());
    // 超预算是在写入途中发现的：半截文件可以留在原地（staging 由调用方整个删掉），但不能写满。
    CHECK(!fs::exists(destination / "big.bin") || fs::file_size(destination / "big.bin") < 4096);
}

void TestCorruptAndTruncated()
{
    {
        Tar tar;
        tar.File("pkg/a.txt", "hello");
        tar.CorruptAt(0);
        const fs::path archive = WriteArchive("corrupt.tar.bz2", Compress(tar.Bytes()));
        const fs::path destination = NewDestination("corrupt");
        std::string error;
        CHECK(!Extract(archive, destination, Spec({"a.txt"}), error));
        CHECK(!error.empty());
    }
    {
        // 压缩的是半截 tar：bzip2 流完整，tar 流不完整。
        Tar tar;
        tar.TruncateBeforeEndBlocks();
        tar.File("pkg/a.txt", std::string(2000, 'a'));
        std::string bytes = tar.Bytes();
        bytes.resize(bytes.size() - 600);
        const fs::path archive = WriteArchive("truncated.tar.bz2", Compress(bytes));
        const fs::path destination = NewDestination("truncated");
        std::string error;
        CHECK(!Extract(archive, destination, Spec({"a.txt"}), error));
        CHECK(!error.empty());
    }
    {
        // 压缩数据本身被砍断。
        Tar tar;
        tar.File("pkg/a.txt", std::string(20000, 'a'));
        std::string bytes = Compress(tar.Bytes());
        bytes.resize(bytes.size() / 2);
        const fs::path archive = WriteArchive("halfbzip.tar.bz2", bytes);
        const fs::path destination = NewDestination("halfbzip");
        std::string error;
        CHECK(!Extract(archive, destination, Spec({"a.txt"}), error));
        CHECK(!error.empty());
    }
    {
        // 根本不是 bzip2 数据。
        const fs::path archive = WriteArchive("plain.tar.bz2", std::string(2048, 'q'));
        const fs::path destination = NewDestination("plain");
        std::string error;
        CHECK(!Extract(archive, destination, Spec({"a.txt"}), error));
        CHECK(!error.empty());
    }
}

// pbzip2 这类并行压缩器把包切成多段 bz2 流首尾相接。
void TestConcatenatedStreams()
{
    Tar tar;
    tar.File("pkg/a.txt", std::string(5000, 'a'));
    const std::string bytes = tar.Bytes();
    const std::size_t half = bytes.size() / 2 / 512 * 512;
    const std::string archive_bytes = Compress(bytes.substr(0, half)) + Compress(bytes.substr(half));
    const fs::path archive = WriteArchive("concat.tar.bz2", archive_bytes);
    const fs::path destination = NewDestination("concat");
    std::string error;
    CHECK(Extract(archive, destination, Spec({"a.txt"}), error));
    CHECK(fs::file_size(destination / "a.txt") == 5000);
}

void TestInvalidArguments()
{
    std::string error;
    CHECK(!bz2_tar::Extract(INVALID_HANDLE_VALUE, g_root / "none", Spec({"a"}), nullptr, error));
    CHECK(!error.empty());

    Tar tar;
    tar.File("pkg/a.txt", "hello");
    const fs::path archive = WriteArchive("args.tar.bz2", Compress(tar.Bytes()));
    HANDLE file = CreateFileW(archive.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(file != INVALID_HANDLE_VALUE);
    error.clear();
    CHECK(!bz2_tar::Extract(file, g_root / "none", bz2_tar::Spec{}, nullptr, error));
    CHECK(!error.empty());
    error.clear();
    bz2_tar::Spec no_wanted;
    no_wanted.root = "pkg";
    no_wanted.strip = 0;
    CHECK(!bz2_tar::Extract(file, g_root / "none", no_wanted, nullptr, error));
    CHECK(!error.empty());
    // 同一个句柄连续用两次：每次都从文件头重新解。
    error.clear();
    CHECK(bz2_tar::Extract(file, g_root / "args-one", Spec({"a.txt"}, 0), nullptr, error));
    CHECK(bz2_tar::Extract(file, g_root / "args-two", Spec({"a.txt"}, 0), nullptr, error));
    CHECK(ReadAll(g_root / "args-two" / "a.txt") == "hello");
    // 没有成员、没有结束块的空包不算坏包：什么也不解，也不算失败。
    error.clear();
    const fs::path empty = WriteArchive("empty.tar.bz2", Compress(std::string(1024, '\0')));
    CHECK(Extract(empty, g_root / "args-empty", Spec({"a.txt"}), error));
    CHECK(!fs::exists(g_root / "args-empty" / "a.txt"));
    CloseHandle(file);
}

void TestHardlinkWithStrip()
{
    // 硬链接的目标是包内全名，剥段后也得指向剥段后的同一份文件。
    Tar tar;
    tar.File("pkg/lib/a.dll", "dll");
    tar.Hardlink("pkg/lib/b.dll", "pkg/lib/a.dll");
    std::string error;
    const fs::path destination = NewDestination("hardlink");
    const fs::path archive = WriteArchive("hardlink.tar.bz2", Compress(tar.Bytes()));
    CHECK(Extract(archive, destination, Spec({"lib/a.dll", "lib/b.dll"}, 1), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "a.dll") == "dll");
    CHECK(ReadAll(destination / "b.dll") == "dll");
    CHECK(!fs::is_symlink(destination / "b.dll"));
}

void TestSymlinkUnderStrip()
{
    // 软链接的目标相对成员自己所在目录，剥段之后的目录不该参与解析。
    Tar tar;
    tar.File("pkg/lib/real.so", "payload");
    tar.Symlink("pkg/lib/alias.so", "real.so");
    std::string error;
    const fs::path destination = NewDestination("symlink-strip");
    const fs::path archive = WriteArchive("symlink-strip.tar.bz2", Compress(tar.Bytes()));
    CHECK(Extract(archive, destination, Spec({"lib/real.so", "lib/alias.so"}, 1), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "alias.so") == "payload");
    CHECK(!fs::is_symlink(destination / "alias.so"));
}

void TestPosixPrefixFillsName()
{
    // name 字段占满 100 字节时 GNU 与 libarchive 直接拼 prefix、中间不插 '/'；插了就对不上名字。
    const std::string prefix = "pkg/" + std::string(60, 'q');
    const std::string name(100, 'm');
    Tar tar;
    tar.PosixFile(prefix, name, "full");
    std::string error;
    const fs::path destination = NewDestination("posix-full-name");
    const fs::path archive = WriteArchive("posix-full-name.tar.bz2", Compress(tar.Bytes()));
    const std::string relative = prefix.substr(4) + name;
    CHECK(Extract(archive, destination, Spec({relative}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / relative) == "full");
}

void TestWrongRootMemberNotExtracted()
{
    // 包根对不上时不做猜测：一个成员也不落地，由调用方的逐文件校验报缺。
    Tar tar;
    tar.File("pkg/deep/a.txt", "wanted");
    std::string error;
    const fs::path destination = NewDestination("wrong-root");
    const fs::path archive = WriteArchive("wrong-root.tar.bz2", Compress(tar.Bytes()));
    bz2_tar::Spec spec = Spec({"deep/a.txt"});
    spec.root = "pkg2";
    CHECK(Extract(archive, destination, spec, error));
    CHECK(error.empty());
    CHECK(!fs::exists(destination / "deep/a.txt"));
}

void TestBudgetZeroMeansUnlimited()
{
    Tar tar;
    tar.File("pkg/a.txt", std::string(1 << 20, 'x'));
    std::string error;
    const fs::path destination = NewDestination("budget-zero");
    const fs::path archive = WriteArchive("budget-zero.tar.bz2", Compress(tar.Bytes()));
    bz2_tar::Spec spec = Spec({"a.txt"});
    spec.budget = 0;
    CHECK(Extract(archive, destination, spec, error));
    CHECK(error.empty());
    CHECK(fs::file_size(destination / "a.txt") == (1 << 20));
}

void TestPosixPrefixName()
{
    // POSIX ustar 把超长名拆在 prefix(345) + name(0) 里。
    const std::string prefix = "pkg/" + std::string(58, 'p');
    const std::string name = std::string(58, 'n') + ".bin";
    Tar tar;
    tar.PosixFile(prefix, name, "split");
    std::string error;
    const fs::path destination = NewDestination("posix-prefix");
    const fs::path archive = WriteArchive("posix-prefix.tar.bz2", Compress(tar.Bytes()));
    const std::string relative = prefix.substr(4) + "/" + name;
    CHECK(Extract(archive, destination, Spec({relative}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / relative) == "split");
}

void TestOldgnuAtimeIsNotPrefix()
{
    // oldgnu 头的 345 是 atime，当成 prefix 的话名字会变成“0043210/pkg/a.txt”，整包一条也解不出来。
    Tar tar;
    tar.FileWithAtime("pkg/a.txt", "hello", "0043210");
    std::string error;
    const fs::path destination = NewDestination("oldgnu-atime");
    const fs::path archive = WriteArchive("oldgnu-atime.tar.bz2", Compress(tar.Bytes()));
    CHECK(Extract(archive, destination, Spec({"a.txt"}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "a.txt") == "hello");
    CHECK(!fs::exists(destination / "0043210"));
}

void TestLongLinkTarget()
{
    // 长链接目标走 'K' 头，不能被 100 字节的 link 字段截断。
    const std::string directory(110, 'd');
    const std::string target = directory + "/real.txt";
    Tar tar;
    tar.LongNameFile("pkg/" + target, "payload");
    tar.LongLinkSymlink("pkg/link.txt", target);
    std::string error;
    const fs::path destination = NewDestination("long-link");
    const fs::path archive = WriteArchive("long-link.tar.bz2", Compress(tar.Bytes()));
    CHECK(Extract(archive, destination, Spec({target, "link.txt"}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "link.txt") == "payload");
}

void TestPaxSizeOverridesHeader()
{
    // pax 的 size 记录覆盖头里声明的 size（这里是 0），不认的话后续头就会错位。
    const std::string content(1500, 'z');
    Tar tar;
    tar.PaxFileWithSize("pkg/pax.bin", content, content.size());
    std::string error;
    const fs::path destination = NewDestination("pax-size");
    const fs::path archive = WriteArchive("pax-size.tar.bz2", Compress(tar.Bytes()));
    CHECK(Extract(archive, destination, Spec({"pax.bin"}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "pax.bin") == content);
}

void TestChainedLinks()
{
    // A→B→C：链接目标本身也是链接，得等到目标物化完才能复制。入包顺序故意把 c 放在最前，
    // 第一轮 c 落不了地，必须靠重试才能解出来。
    Tar tar;
    tar.Symlink("pkg/c.txt", "b.txt");
    tar.Symlink("pkg/b.txt", "real.txt");
    tar.File("pkg/real.txt", "payload");
    std::string error;
    const fs::path destination = NewDestination("chained");
    const fs::path archive = WriteArchive("chained.tar.bz2", Compress(tar.Bytes()));
    CHECK(Extract(archive, destination, Spec({"real.txt", "b.txt", "c.txt"}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "c.txt") == "payload");
}

void TestHardlinkDotSlashTarget()
{
    // tar -C dir . 打的包会把成员名写成 ./pkg/x，硬链接目标同样带 ./，归一化后要比得上。
    Tar tar;
    tar.File("pkg/real.txt", "payload");
    tar.Hardlink("pkg/copy.txt", "./pkg/real.txt");
    std::string error;
    const fs::path destination = NewDestination("hardlink-dot-slash");
    const fs::path archive = WriteArchive("hardlink-dot-slash.tar.bz2", Compress(tar.Bytes()));
    CHECK(Extract(archive, destination, Spec({"real.txt", "copy.txt"}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "copy.txt") == "payload");
}

void TestOutsideRootMembersSkipped()
{
    // 现实的包会夹带 pax_global_header 与同级文件。它们不该被解出来，更不该让整包失败；
    // 根目录填错时同样什么都不落地，由调用方逐文件校验报「缺少 X」。
    Tar tar;
    tar.GlobalHeader("comment=made by gnu tar");
    tar.File("pax_global_header", "52 comment=x\n");
    tar.File("LICENSE", "apache");
    tar.File("pkg/a.txt", "wanted");
    std::string error;
    const fs::path destination = NewDestination("outside-root");
    const fs::path archive = WriteArchive("outside-root.tar.bz2", Compress(tar.Bytes()));
    CHECK(Extract(archive, destination, Spec({"a.txt"}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "a.txt") == "wanted");
    CHECK(!fs::exists(destination / "LICENSE"));
    CHECK(!fs::exists(destination / "pax_global_header"));

    bz2_tar::Spec wrong_root = Spec({"a.txt"});
    wrong_root.root = "another-package";
    const fs::path other = NewDestination("outside-root-wrong");
    CHECK(Extract(archive, other, wrong_root, error));
    CHECK(error.empty());
    CHECK(!fs::exists(other / "a.txt"));
}

void TestMissingLinkTargetFails()
{
    Tar tar;
    tar.File("pkg/real.txt", "payload");
    tar.Symlink("pkg/link.txt", "nowhere.txt");
    std::string error;
    const fs::path destination = NewDestination("missing-link");
    const fs::path archive = WriteArchive("missing-link.tar.bz2", Compress(tar.Bytes()));
    CHECK(!Extract(archive, destination, Spec({"real.txt", "link.txt"}), error));
    CHECK(error.find("链接") != std::string::npos);
}

void TestUnwantedWindowsHostileNamesIgnored()
{
    // 包里用不到的成员名在 Windows 上落不了盘（设备名、尾随点号/空格、冒号），只要没点名就不该拖垮安装；
    // 点了名的照旧拒绝。
    Tar tar;
    tar.File("pkg/test_wavs/aux.wav", "wav");
    tar.File("pkg/README.", "readme");
    tar.File("pkg/notes ", "notes");
    tar.File("pkg/a:b.txt", "colon");
    tar.File("pkg/a.txt", "wanted");
    const fs::path archive = WriteArchive("hostile-names.tar.bz2", Compress(tar.Bytes()));
    std::string error;
    const fs::path destination = NewDestination("hostile-names");
    CHECK(Extract(archive, destination, Spec({"a.txt"}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "a.txt") == "wanted");
    CHECK(!fs::exists(destination / "test_wavs"));

    const fs::path wanted = NewDestination("hostile-names-wanted");
    CHECK(!Extract(archive, wanted, Spec({"test_wavs"}), error));
    CHECK(error.find("不安全") != std::string::npos);
}

void TestParentSegmentRejectedEvenWhenUnwanted()
{
    // `..` 是冲着爬出目录来的，没点名也按坏包处理。
    Tar tar;
    tar.File("pkg/sub/../../escape.txt", "evil");
    tar.File("pkg/a.txt", "wanted");
    const fs::path archive = WriteArchive("dotdot-unwanted.tar.bz2", Compress(tar.Bytes()));
    std::string error;
    CHECK(!Extract(archive, NewDestination("dotdot-unwanted"), Spec({"a.txt"}), error));
    CHECK(error.find("不安全") != std::string::npos);
    CHECK(!fs::exists(g_root / "escape.txt"));
}

void TestDotSlashMemberNames()
{
    // tar -C dir . 打的包：成员名带 ./ 前缀，要和 root 比得上。
    Tar tar;
    tar.Dir("./");
    tar.Dir("./pkg/");
    tar.File("./pkg/a.txt", "dot");
    tar.File("./pkg/sub/b.txt", "slash");
    const fs::path archive = WriteArchive("dot-slash.tar.bz2", Compress(tar.Bytes()));
    std::string error;
    const fs::path destination = NewDestination("dot-slash");
    CHECK(Extract(archive, destination, Spec({"a.txt", "sub"}), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "a.txt") == "dot");
    CHECK(ReadAll(destination / "sub" / "b.txt") == "slash");
}

void TestLongReversedLinkChain()
{
    // 链再长也只要每轮有进展就该解完；倒序入包时每轮只能落地一条。
    Tar tar;
    std::vector<std::string> wanted{"real.txt"};
    for (int index = 8; index >= 1; --index)
    {
        const std::string name = "l" + std::to_string(index) + ".txt";
        const std::string target = index == 1 ? "real.txt" : "l" + std::to_string(index - 1) + ".txt";
        tar.Symlink("pkg/" + name, target);
        wanted.push_back(name);
    }
    tar.File("pkg/real.txt", "payload");
    const fs::path archive = WriteArchive("long-chain.tar.bz2", Compress(tar.Bytes()));
    std::string error;
    const fs::path destination = NewDestination("long-chain");
    CHECK(Extract(archive, destination, Spec(wanted), error));
    CHECK(error.empty());
    CHECK(ReadAll(destination / "l8.txt") == "payload");
}

void TestLaterEntryWins()
{
    {
        // 先链接、后普通文件：以后来的普通文件为准，收尾的链接物化不能把它盖掉。
        Tar tar;
        tar.File("pkg/real.txt", "old");
        tar.Symlink("pkg/t.txt", "real.txt");
        tar.File("pkg/t.txt", "new");
        const fs::path archive = WriteArchive("later-file.tar.bz2", Compress(tar.Bytes()));
        std::string error;
        const fs::path destination = NewDestination("later-file");
        CHECK(Extract(archive, destination, Spec({"real.txt", "t.txt"}), error));
        CHECK(ReadAll(destination / "t.txt") == "new");
    }
    {
        // 先普通文件、后链接：以链接为准。
        Tar tar;
        tar.File("pkg/real.txt", "target");
        tar.File("pkg/t.txt", "stale");
        tar.Symlink("pkg/t.txt", "real.txt");
        const fs::path archive = WriteArchive("later-link.tar.bz2", Compress(tar.Bytes()));
        std::string error;
        const fs::path destination = NewDestination("later-link");
        CHECK(Extract(archive, destination, Spec({"real.txt", "t.txt"}), error));
        CHECK(ReadAll(destination / "t.txt") == "target");
    }
}

void TestBase256Size()
{
    {
        // 合法的 base-256 大小照常读。
        Tar tar;
        tar.FileWithBase256Size("pkg/a.bin", std::string("\x00\x05", 2), "hello");
        const fs::path archive = WriteArchive("base256.tar.bz2", Compress(tar.Bytes()));
        std::string error;
        const fs::path destination = NewDestination("base256");
        CHECK(Extract(archive, destination, Spec({"a.bin"}), error));
        CHECK(ReadAll(destination / "a.bin") == "hello");
    }
    {
        // 超出 64 位的高位不能被静默截掉读成 5。
        Tar tar;
        tar.FileWithBase256Size("pkg/a.bin", std::string("\x01\x00\x00\x00\x00\x00\x00\x00\x00\x05", 10), "hello");
        const fs::path archive = WriteArchive("base256-overflow.tar.bz2", Compress(tar.Bytes()));
        std::string error;
        CHECK(!Extract(archive, NewDestination("base256-overflow"), Spec({"a.bin"}), error));
        CHECK(error.find("成员大小不可读") != std::string::npos);
    }
}

} // namespace

int main()
{
    SetConsoleOutputCP(CP_UTF8);
    wchar_t temp[MAX_PATH] = {};
    const DWORD length = GetTempPathW(MAX_PATH, temp);
    if (length == 0)
        return 1;
    g_root = fs::path(temp) / L"msime bz2 tar 测试";
    std::error_code ec;
    fs::remove_all(g_root, ec);
    fs::create_directories(g_root, ec);
    try
    {
        TestPicksWantedMembersOnly();
        TestDirectoryWantedCoversSubtree();
        TestStripDropsLeadingSegments();
        TestLongNameAndPax();
        TestSymlinkBecomesCopy();
        TestUnsafeLinksAndPathsRejected();
        TestBudgetRejectsBomb();
        TestBudgetZeroMeansUnlimited();
        TestCorruptAndTruncated();
        TestConcatenatedStreams();
        TestHardlinkWithStrip();
        TestSymlinkUnderStrip();
        TestPosixPrefixName();
        TestOldgnuAtimeIsNotPrefix();
        TestLongLinkTarget();
        TestPaxSizeOverridesHeader();
        TestChainedLinks();
        TestHardlinkDotSlashTarget();
        TestOutsideRootMembersSkipped();
        TestWrongRootMemberNotExtracted();
        TestPosixPrefixFillsName();
        TestMissingLinkTargetFails();
        TestInvalidArguments();
        TestUnwantedWindowsHostileNamesIgnored();
        TestParentSegmentRejectedEvenWhenUnwanted();
        TestDotSlashMemberNames();
        TestLongReversedLinkChain();
        TestLaterEntryWins();
        TestBase256Size();
    }
    catch (const std::exception &exception)
    {
        std::cerr << "bz2_tar tests failed: " << exception.what() << "\n";
        return 1;
    }
    if (std::getenv("MSIME_BZ2_TAR_TEST_KEEP_DIR") == nullptr)
        fs::remove_all(g_root, ec);
    std::cout << "bz2_tar tests passed\n";
    return 0;
}
