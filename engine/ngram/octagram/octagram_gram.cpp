#include "octagram_gram.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace gram
{
namespace
{

uint32_t read_u32(const char *p)
{
    const auto *b = reinterpret_cast<const unsigned char *>(p);
    return static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) | (static_cast<uint32_t>(b[2]) << 16) |
           (static_cast<uint32_t>(b[3]) << 24);
}

// 读一个原始 UTF-8 码点并推进 i。续字节缺位或非法序列按 Latin-1 单字节兜底：
// 搭配查询遇到乱码最多损失一次命中，不值得为它抛错。
uint32_t next_codepoint(std::string_view text, size_t &i)
{
    const auto lead = static_cast<unsigned char>(text[i++]);
    // 续字节：只在确实存在且形态合法时消费，值按需拼接。
    const auto take = [&text, &i]() -> uint32_t {
        if (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80)
            return static_cast<unsigned char>(text[i++]) & 0x3F;
        return 0;
    };
    if (lead < 0x80)
        return lead;
    if ((lead & 0xE0) == 0xC0)
        return (static_cast<uint32_t>(lead & 0x1F) << 6) | take();
    if ((lead & 0xF0) == 0xE0)
    {
        const uint32_t high = take();
        const uint32_t low = take(); // 两次调用必须先后求值，不能写进同一个表达式
        return (static_cast<uint32_t>(lead & 0x0F) << 12) | (high << 6) | low;
    }
    if ((lead & 0xF8) == 0xF0)
    {
        const uint32_t b1 = take();
        const uint32_t b2 = take();
        const uint32_t b3 = take();
        return (static_cast<uint32_t>(lead & 0x07) << 18) | (b1 << 12) | (b2 << 6) | b3;
    }
    return lead;
}

inline double scale_value(int value)
{
    return value >= 0 ? static_cast<double>(value) / GramDb::kValueScale : -1.0;
}

} // namespace

namespace
{
// 单个码点的编码至多占 6 字节（变长前缀 1 + 7bit 组至多 5）。
constexpr size_t kMaxEncodedBytesPerCodepoint = 6;

// 按 gram_encoding.cc 的规则编码一个码点，经 sink(char) 逐字节输出。encode() 与查询路径的
// 定长缓冲共用这一份，两边的字节必须完全一致，否则查询键对不上 Trie。
template <typename Sink> void encode_codepoint(uint32_t u, Sink &&sink)
{
    if (u < 0x80)
    {
        // 编码串里不允许出现 NUL（要当 C 字符串用），0 被转成 0xE0 占位。
        sink(u == 0 ? static_cast<char>(0xE0) : static_cast<char>(u));
    }
    else if (u >= 0x4000 && u < 0xA000)
    {
        // CJK 常用区压成 2 字节：首字节平移进 0x4080-0xA07F，避开 ASCII 与
        // 0xE0 变长前缀。
        if ((u & 0xFF) == 0)
        {
            sink(static_cast<char>(0xE1));
            sink(static_cast<char>((u >> 8) + 0x40));
        }
        else
        {
            sink(static_cast<char>((u >> 8) + 0x40));
            sink(static_cast<char>(u & 0xFF));
        }
    }
    else
    {
        int bits = 32;
        while (bits > 0 && (u & 0xFE000000) == 0)
        {
            bits -= 7;
            u <<= 7;
        }
        int bytes_to_encode = (bits + 6) / 7;
        sink(static_cast<char>(0xE0 | bytes_to_encode));
        while (bytes_to_encode > 0)
        {
            --bytes_to_encode;
            sink(static_cast<char>(((u >> 25) & 0x7F) | 0x80));
            u <<= 7;
        }
    }
}

// 查询路径的定长编码缓冲：输入至多 kMaxEncodedUnicode 个码点，放得下全部字节和结尾 NUL，
// 每次查询不再为上下文和词各分配一个 std::string。
struct EncodedKey
{
    char bytes[GramDb::kMaxEncodedUnicode * kMaxEncodedBytesPerCodepoint + 1];
    size_t size = 0;

    // utf8 的码点数必须不超过 kMaxEncodedUnicode，调用方先用 first/last 截好。
    explicit EncodedKey(std::string_view utf8)
    {
        size_t i = 0;
        while (i < utf8.size())
            encode_codepoint(next_codepoint(utf8, i), [this](char c) { bytes[size++] = c; });
        bytes[size] = '\0';
    }
};

// first_codepoints / last_codepoints 的零拷贝版本：返回的是原串的子视图。
std::string_view first_codepoints_view(std::string_view utf8, size_t n)
{
    size_t seen = 0;
    size_t i = 0;
    while (i < utf8.size() && seen < n)
    {
        next_codepoint(utf8, i);
        ++seen;
    }
    return utf8.substr(0, i);
}

std::string_view last_codepoints_view(std::string_view utf8, size_t total, size_t n)
{
    if (total <= n)
        return utf8;
    size_t skip = total - n;
    size_t i = 0;
    while (i < utf8.size() && skip > 0)
    {
        next_codepoint(utf8, i);
        --skip;
    }
    return utf8.substr(i);
}

} // namespace

// ---- gram_encoding.cc 的移植 ------------------------------------------------

std::string GramDb::encode(std::string_view utf8)
{
    std::string out;
    out.reserve(utf8.size());
    size_t i = 0;
    while (i < utf8.size())
        encode_codepoint(next_codepoint(utf8, i), [&out](char c) { out.push_back(c); });
    return out;
}

const char *next_unicode(const char *p)
{
    const auto first = static_cast<unsigned char>(*p);
    return p + ((first & 0x80) == 0 ? 1 : (first & 0xF0) == 0xE0 ? (first & 0x0F) + 1 : 2);
}

size_t unicode_length(std::string_view encoded, size_t byte_length)
{
    size_t len = 0;
    size_t i = 0;
    while (i < byte_length && i < encoded.size())
    {
        i = static_cast<size_t>(next_unicode(encoded.data() + i) - encoded.data());
        ++len;
    }
    return len;
}

size_t codepoint_count(std::string_view utf8)
{
    size_t n = 0;
    for (size_t i = 0; i < utf8.size();)
    {
        next_codepoint(utf8, i);
        ++n;
    }
    return n;
}

std::string first_codepoints(std::string_view utf8, size_t n)
{
    size_t seen = 0;
    size_t i = 0;
    while (i < utf8.size() && seen < n)
    {
        next_codepoint(utf8, i);
        ++seen;
    }
    return std::string(utf8.substr(0, i));
}

std::string last_codepoints(std::string_view utf8, size_t n)
{
    const size_t total = codepoint_count(utf8);
    if (total <= n)
        return std::string(utf8);
    size_t skip = total - n;
    size_t i = 0;
    while (i < utf8.size() && skip > 0)
    {
        next_codepoint(utf8, i);
        --skip;
    }
    return std::string(utf8.substr(i));
}

// ---- gram_db.cc 的移植（装载换成 Win32 mmap）--------------------------------

GramDb::~GramDb()
{
    if (view_ != nullptr)
        UnmapViewOfFile(view_);
    if (mapping_handle_ != nullptr)
        CloseHandle(mapping_handle_);
    if (file_handle_ != nullptr)
        CloseHandle(file_handle_);
}

bool GramDb::open(const std::filesystem::path &file)
{
    auto reset_mapping = [&]() {
        trie_.clear();
        array_size_ = 0;
        view_bytes_ = 0;
        if (view_ != nullptr)
        {
            UnmapViewOfFile(view_);
            view_ = nullptr;
        }
        if (mapping_handle_ != nullptr)
        {
            CloseHandle(mapping_handle_);
            mapping_handle_ = nullptr;
        }
        if (file_handle_ != nullptr)
        {
            CloseHandle(file_handle_);
            file_handle_ = nullptr;
        }
    };
    reset_mapping();
    error_.clear();

    // std::filesystem::path 在 Windows 上是宽字符，直接喂 Create*W，不经窄化。
    // FILE_SHARE_DELETE：别的进程要能在映射着的时候换掉或删掉这个文件。
    file_handle_ = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_handle_ == INVALID_HANDLE_VALUE)
    {
        // 归一成 void* 空值：INVALID_HANDLE_VALUE 不是 nullptr，但语义上就是没打开。
        file_handle_ = nullptr;
        error_ = "cannot open file";
        return false;
    }

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file_handle_, &size) || size.QuadPart <= 0)
    {
        reset_mapping();
        error_ = "empty file";
        return false;
    }
    view_bytes_ = static_cast<size_t>(size.QuadPart);

    mapping_handle_ = CreateFileMappingW(file_handle_, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (mapping_handle_ == nullptr)
    {
        reset_mapping();
        error_ = "cannot create mapping";
        return false;
    }
    view_ = static_cast<const char *>(MapViewOfFile(mapping_handle_, FILE_MAP_READ, 0, 0, 0));
    if (view_ == nullptr)
    {
        reset_mapping();
        error_ = "cannot map view";
        return false;
    }

    // 头部布局（rime MappedFile 上的 Metadata，偏移 0）：format char[32]、
    // uint32 checksum、uint32 double_array_size（单位数，非字节）、
    // int32 OffsetPtr<char>（相对自身字段的偏移）。
    constexpr size_t kFormatOffset = 0;
    constexpr size_t kArraySizeOffset = 36;
    constexpr size_t kOffsetPtrOffset = 40;
    constexpr size_t kHeaderBytes = 44;
    if (view_bytes_ < kHeaderBytes)
    {
        reset_mapping();
        error_ = "file too small for Metadata";
        return false;
    }
    const std::string_view format(view_ + kFormatOffset, 14);
    if (format != "Rime::Grammar/")
    {
        error_ = "format magic mismatch: " + std::string(format);
        reset_mapping();
        return false;
    }
    array_size_ = read_u32(view_ + kArraySizeOffset);
    const int32_t offset = static_cast<int32_t>(read_u32(view_ + kOffsetPtrOffset));
    const size_t array_offset = offset >= 0 ? kOffsetPtrOffset + static_cast<size_t>(offset) : view_bytes_ + 1;
    // darts 单元 4 字节；镜像必须完整落在映射内。空表（array_size_ == 0）由 Darts 边界检查安全拦截。
    if (offset < 0 || array_offset > view_bytes_ || array_size_ > (view_bytes_ - array_offset) / 4)
    {
        reset_mapping();
        error_ = "double-array image out of bounds";
        return false;
    }
    const char *array = view_ + array_offset;
    trie_.set_array(array, array_size_);
    return true;
}

int GramDb::lookup(const char *context_encoded, const char *word_encoded, Match *results) const
{
    if (array_size_ == 0)
        return 0;
    size_t node_pos = 0;
    size_t key_pos = 0;
    trie_.traverse(context_encoded, node_pos, key_pos);
    if (key_pos == std::strlen(context_encoded))
    {
        const size_t found = trie_.commonPrefixSearch(word_encoded, results, kMaxResults, 0, node_pos);
        return static_cast<int>((std::min<size_t>)(found, static_cast<size_t>(kMaxResults)));
    }
    return 0;
}

double GramDb::query(std::string_view context, std::string_view word, bool is_rear, const GrammarConfig &config,
                     QueryStats *stats) const
{
    double result = config.non_collocation_penalty;
    QueryStats local{};
    QueryStats &s = stats != nullptr ? *stats : local;
    if (!valid() || context.empty())
        return result;

    // 与 octagram.cc 一致：上下文取尾部 (collocation_max_length - 1) 个码点，
    // 词取头部同样数量，再各自 encode。collocation_len = 上下文现存码点数 +
    // 命中键的码点数，决定吃 collocation 惩罚还是更狠的 weak 惩罚。
    const int n = (std::min)(kMaxEncodedUnicode, config.collocation_max_length - 1);
    if (n < 1)
        return result;

    // 每次击键要查上万次，这里不分配：截取是原串的子视图，编码进栈上的定长缓冲。
    const std::string_view context_tail =
        last_codepoints_view(context, codepoint_count(context), static_cast<size_t>(n));
    int remaining_windows = static_cast<int>(codepoint_count(context_tail));
    const EncodedKey context_query(context_tail);
    const std::string_view word_head = first_codepoints_view(word, static_cast<size_t>(n));
    const int word_head_len = static_cast<int>(codepoint_count(word_head));
    const EncodedKey word_query(word_head);
    const std::string_view word_query_view(word_query.bytes, word_query.size);

    const char *context_ptr = context_query.bytes;
    for (; remaining_windows > 0; --remaining_windows, context_ptr = next_unicode(context_ptr))
    {
        ++s.context_windows;
        Match matches[kMaxResults];
        const int num = (std::min)(lookup(context_ptr, word_query.bytes, matches), kMaxResults);
        if (num <= 0)
            continue;
        ++s.matched_windows;
        const bool at_window_start = context_ptr == context_query.bytes;
        for (int i = 0; i < num; ++i)
        {
            ++s.matches;
            const Match &match = matches[i];
            const double scaled = scale_value(match.value);
            if (scaled > s.best_value)
                s.best_value = scaled;
            const int match_len = static_cast<int>(unicode_length(word_query_view, match.length));
            const int collocation_len = remaining_windows + match_len;
            const bool whole_query = at_window_start && match.length == word_query.size;
            const double penalty = (collocation_len >= config.collocation_min_length || whole_query)
                                       ? config.collocation_penalty
                                       : config.weak_collocation_penalty;
            const double candidate = scaled + penalty;
            if (candidate > result)
                result = candidate;
        }
    }

    if (is_rear)
    {
        // 句尾标记只在「词未被头部截断」时查：截过的词查 $ 无意义。
        if (word_head_len == static_cast<int>(codepoint_count(word)))
        {
            Match matches[kMaxResults];
            if (lookup(word_query.bytes, "$", matches) > 0)
            {
                const double candidate = scale_value(matches[0].value) + config.rear_penalty;
                if (candidate > result)
                    result = candidate;
            }
        }
    }
    return result;
}

// ---- 进程内共享 --------------------------------------------------------------

namespace
{
// 缓存的锁与存储提升到文件作用域：shared_gram_db_evict 要在同一把锁下摘引用。
std::mutex &shared_cache_mutex()
{
    static std::mutex mutex;
    return mutex;
}

struct CachedGram
{
    std::uint64_t revision = 0;
    std::shared_ptr<GramDb> db;
};

std::unordered_map<std::string, CachedGram> &shared_cache()
{
    static std::unordered_map<std::string, CachedGram> cache;
    return cache;
}
} // namespace

std::uint64_t gram_file_revision(const std::filesystem::path &file)
{
    const HANDLE handle =
        CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return 0;
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL read = GetFileInformationByHandle(handle, &info);
    CloseHandle(handle);
    if (!read)
        return 0;
    std::uint64_t revision = 14695981039346656037ULL;
    for (const DWORD part : {info.nFileIndexHigh, info.nFileIndexLow, info.nFileSizeHigh, info.nFileSizeLow,
                             info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime})
        revision = (revision ^ part) * 1099511628211ULL;
    return revision;
}

std::shared_ptr<const GramDb> shared_gram_db(const std::filesystem::path &file)
{
    // 照 ngram::shared_language_model：实例按路径缓存、多会话共享。缓存引用可以
    // 被 shared_gram_db_evict 摘掉（设置侧删除模型包后），词典在下一次
    // set_sentence_association 时松手；在飞查询按值持有 shared_ptr 副本，实例的
    // 析构时机由引用计数兜底——没有「永不析构」，也就没有删不掉的文件。
    const std::string key = file.u8string();
    std::lock_guard lock(shared_cache_mutex());
    auto &slot = shared_cache()[key];
    const std::uint64_t revision = gram_file_revision(file);
    if (!slot.db || slot.revision != revision)
    {
        auto db = std::make_shared<GramDb>();
        db->open(file);
        slot = {revision, std::move(db)};
    }
    return slot.db;
}

void shared_gram_db_evict(const std::filesystem::path &file)
{
    const std::string key = file.u8string();
    std::lock_guard lock(shared_cache_mutex());
    shared_cache().erase(key);
}

} // namespace gram
