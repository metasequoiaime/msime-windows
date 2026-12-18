#pragma once

// 词格解码里搭配（octagram）打分的两个热路径部件，全拼/双拼词格与直接辅助码解析器共用。
//
// 每次击键，解码要对 beam × 边数 条状态转移各打一次搭配分，句子一长就是上万次。逐次用
// std::string 拼尾窗、构造查询键，堆分配本身就是解码的大头；而相邻两次击键的词格几乎
// 重合，绝大多数（尾窗、词）组合上一键已经查过。这里的两个部件分别去掉这两份浪费，
// 结果与不用它们时逐位相同。

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace quanpin
{

// 搭配打分的上下文窗口：.gram 的查询键最多编入 8 个码点，尾窗留 8 个足够。
constexpr std::size_t kCollocationTailCodepoints = 8;

// 路径已累计词文本的尾部（至多 kCollocationTailCodepoints 个码点）。合法 UTF-8 下 8 个码点
// 至多 32 字节，放在定长缓冲里；词库行不保证是合法 UTF-8，真超出时退回 std::string。
// 截断规则：数非续字节当码点，从头跳过多出来的码点。
class CollocationTail
{
  public:
    std::string_view view() const
    {
        return overflow_.empty() ? std::string_view(bytes_.data(), size_) : std::string_view(overflow_);
    }

    // view() + word 之后只留末尾 kCollocationTailCodepoints 个码点。
    CollocationTail extended(std::string_view word) const
    {
        const std::string_view tail = view();
        const std::size_t total = tail.size() + word.size();
        CollocationTail next;
        if (total <= kScratch)
        {
            std::array<char, kScratch> scratch;
            std::copy(tail.begin(), tail.end(), scratch.begin());
            std::copy(word.begin(), word.end(), scratch.begin() + static_cast<std::ptrdiff_t>(tail.size()));
            next.assign(keep_tail(std::string_view(scratch.data(), total)));
        }
        else
        {
            const std::string joined = std::string(tail) + std::string(word);
            next.assign(keep_tail(joined));
        }
        return next;
    }

  private:
    static constexpr std::size_t kCapacity = 48;
    static constexpr std::size_t kScratch = 160;

    static std::string_view keep_tail(std::string_view text)
    {
        std::size_t total = 0;
        for (unsigned char c : text)
        {
            if ((c & 0xC0) != 0x80)
                ++total;
        }
        if (total <= kCollocationTailCodepoints)
            return text;
        std::size_t skip = total - kCollocationTailCodepoints;
        std::size_t i = 0;
        while (i < text.size() && skip > 0)
        {
            ++i;
            --skip;
            while (i < text.size() && (static_cast<unsigned char>(text[i]) & 0xC0) == 0x80)
                ++i;
        }
        return text.substr(i);
    }

    void assign(std::string_view text)
    {
        if (text.size() <= kCapacity)
        {
            std::copy(text.begin(), text.end(), bytes_.begin());
            size_ = static_cast<std::uint8_t>(text.size());
            overflow_.clear();
        }
        else
        {
            size_ = 0;
            overflow_.assign(text);
        }
    }

    std::array<char, kCapacity> bytes_{};
    std::uint8_t size_ = 0;
    std::string overflow_;
};

// 搭配分只取决于（尾窗、词、是否句尾）和模型本身，是纯函数：记下来跨假设、跨按键复用。
// 持有者在换模型或换打分参数时必须 clear()。不是线程安全的，跟词典对象同一条线程用。
//
// 每次转移都要查一次，查表本身不能比 .gram 查询还贵：开放寻址，键的字节连续存在一块缓冲里，
// 查询不拼键、插入不逐条分配。命中一律逐字节核对整个键，哈希碰撞只会多比一次，不会答错。
class CollocationMemo
{
  public:
    template <typename Score> double get(std::string_view tail, std::string_view word, bool is_rear, Score &&score)
    {
        const std::uint64_t hash = hash_key(tail, word, is_rear);
        if (!slots_.empty())
        {
            const std::size_t mask = slots_.size() - 1;
            for (std::size_t i = static_cast<std::size_t>(hash) & mask;; i = (i + 1) & mask)
            {
                const Slot &slot = slots_[i];
                if (slot.tail_size == kEmpty)
                    break;
                if (slot.hash == hash && slot.rear == is_rear && matches(slot, tail, word))
                    return slot.value;
            }
        }
        const double value = score(tail, word, is_rear);
        insert(hash, tail, word, is_rear, value);
        return value;
    }

    void clear()
    {
        slots_.clear();
        bytes_.clear();
        size_ = 0;
    }

    std::size_t size() const
    {
        return size_;
    }

  private:
    // 一句十几个音节的词格每键约有数千个不同组合，这个上限够连续打好几句不清空，
    // 又把常驻内存压在十来 MB 以内。
    static constexpr std::size_t kLimit = 200000;
    static constexpr std::uint32_t kEmpty = 0xFFFFFFFFu;
    static constexpr std::size_t kInitialSlots = 4096;

    struct Slot
    {
        std::uint64_t hash = 0;
        double value = 0;
        // bytes_ 里 [offset, offset + tail_size) 是尾窗，紧接着 word_size 个字节是词。
        std::uint32_t offset = 0;
        std::uint32_t tail_size = kEmpty;
        std::uint32_t word_size = 0;
        bool rear = false;
    };

    static std::uint64_t mix(std::uint64_t hash, std::string_view text)
    {
        for (const char c : text)
            hash = (hash ^ static_cast<unsigned char>(c)) * 1099511628211ull;
        return hash;
    }

    static std::uint64_t hash_key(std::string_view tail, std::string_view word, bool is_rear)
    {
        std::uint64_t hash = mix(1469598103934665603ull, tail);
        // 尾窗与词的分界也进哈希：「ab」+「c」与「a」+「bc」是不同的键。
        hash = (hash ^ (0x100u + tail.size())) * 1099511628211ull;
        hash = mix(hash, word);
        hash = (hash ^ (is_rear ? 0x201u : 0x200u)) * 1099511628211ull;
        // 低位决定槽位，FNV 的低位分布偏弱，再搅一次。
        hash ^= hash >> 29;
        hash *= 0xBF58476D1CE4E5B9ull;
        hash ^= hash >> 32;
        return hash;
    }

    bool matches(const Slot &slot, std::string_view tail, std::string_view word) const
    {
        return slot.tail_size == tail.size() && slot.word_size == word.size() &&
               std::string_view(bytes_.data() + slot.offset, slot.tail_size) == tail &&
               std::string_view(bytes_.data() + slot.offset + slot.tail_size, slot.word_size) == word;
    }

    void insert(std::uint64_t hash, std::string_view tail, std::string_view word, bool is_rear, double value)
    {
        // 键的字节以 32 位偏移记录；超出时整体清掉，和条目数到上限一样。
        if (size_ >= kLimit || bytes_.size() + tail.size() + word.size() >= kEmpty)
            clear();
        if (slots_.empty())
            slots_.resize(kInitialSlots);
        else if ((size_ + 1) * 10 > slots_.size() * 7)
            grow();
        Slot slot;
        slot.hash = hash;
        slot.value = value;
        slot.offset = static_cast<std::uint32_t>(bytes_.size());
        slot.tail_size = static_cast<std::uint32_t>(tail.size());
        slot.word_size = static_cast<std::uint32_t>(word.size());
        slot.rear = is_rear;
        bytes_.append(tail);
        bytes_.append(word);
        place(slot);
        ++size_;
    }

    void place(const Slot &slot)
    {
        const std::size_t mask = slots_.size() - 1;
        std::size_t i = static_cast<std::size_t>(slot.hash) & mask;
        while (slots_[i].tail_size != kEmpty)
            i = (i + 1) & mask;
        slots_[i] = slot;
    }

    void grow()
    {
        std::vector<Slot> old(slots_.size() * 2);
        old.swap(slots_);
        for (const Slot &slot : old)
        {
            if (slot.tail_size != kEmpty)
                place(slot);
        }
    }

    std::vector<Slot> slots_;
    std::string bytes_;
    std::size_t size_ = 0;
};

} // namespace quanpin
