#pragma once

#include <atomic>

namespace FanyImeManualPunctuation
{
constexpr int None = 0;
constexpr int Chinese = 1;
constexpr int Ascii = 2;

inline int DecodePayload(const wchar_t *payload)
{
    if (payload[0] == L'\0' || payload[1] != L'\0')
    {
        return None;
    }
    const int choice = payload[0] - L'0';
    return choice == Chinese || choice == Ascii ? choice : None;
}

class Memory
{
  public:
    bool PrefersChinese() const
    {
        return prefersChinese_.load(std::memory_order_relaxed);
    }

    void Pick(bool chinese)
    {
        Adopt(chinese);
        unreported_.store(chinese ? Chinese : Ascii);
    }

    void Adopt(bool chinese)
    {
        prefersChinese_.store(chinese, std::memory_order_relaxed);
    }

    int Unreported() const
    {
        return unreported_.load();
    }

    void Reported(int pick)
    {
        unreported_.compare_exchange_strong(pick, None);
    }

  private:
    std::atomic_bool prefersChinese_{true};
    std::atomic<int> unreported_{None};
};

class Authority
{
  public:
    int Observe(int reported, bool scopeGlobal, bool clientSwitched)
    {
        if (reported == Chinese || reported == Ascii)
        {
            choice_ = reported;
            return None;
        }
        return scopeGlobal && clientSwitched ? choice_ : None;
    }

  private:
    int choice_ = None;
};
} // namespace FanyImeManualPunctuation
