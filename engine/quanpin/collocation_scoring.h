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
#include <unordered_map>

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
class CollocationMemo
{
  public:
    template <typename Score> double get(std::string_view tail, std::string_view word, bool is_rear, Score &&score)
    {
        // 复用同一个键缓冲：命中时不分配，只有未命中插入时才拷一份。
        key_.clear();
        key_.append(tail).push_back('\x1f');
        key_.append(word).push_back(is_rear ? '1' : '0');
        auto found = memo_.find(key_);
        if (found != memo_.end())
            return found->second;
        if (memo_.size() >= kLimit)
            memo_.clear();
        const double value = score(tail, word, is_rear);
        memo_.emplace(key_, value);
        return value;
    }

    void clear()
    {
        memo_.clear();
    }

    std::size_t size() const
    {
        return memo_.size();
    }

  private:
    // 一句十几个音节的词格每键约有数千个不同组合，这个上限够连续打好几句不清空，
    // 又把常驻内存压在十来 MB 以内。
    static constexpr std::size_t kLimit = 200000;
    std::unordered_map<std::string, double> memo_;
    std::string key_;
};

} // namespace quanpin
