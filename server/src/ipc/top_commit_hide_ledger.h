#pragma once

#include <cstdint>

namespace FanyImeIpc
{
// 顶字推送后的 HideCandidate 抑制标记：CommitCandidateAndContinue 会让 DLL 提交文本并
// 结束旧组合，TSF 随之发来 HideCandidateWnd；若 HideCandidate 处理器照常 ClearState，
// 会把服务端刚重建好的余码组合（如「数据」顶字后剩下的 x）抹掉，用户后续按键从空组合
// 开始组词——这正是「顶字后 x 没进组词」的根因。所有值都只在 worker 线程读写。
// 顶字与四码唯一自动上屏都会推送，每次推送成功记一笔、每个 HideCandidate 消费一笔；
// 不能在下一个按键时撤销：快打时下一个字母常常先于 DLL 应用推送到达服务端，那时撤销
// 标记，随后到来的 HideCandidateWnd 就会把余码清掉。推送被 DLL 丢弃（焦点/组合纪元已变）
// 时不会有对应的 HideCandidateWnd，所以另设一个时限，过期的记账不再压制真正的清理。
class TopCommitHideLedger
{
  public:
    void Note(std::uint64_t client_id, std::uint64_t activation_epoch, std::uint64_t now_ms)
    {
        if (client_id != client_id_ || activation_epoch != activation_epoch_)
        {
            pending_hides_ = 0;
        }
        client_id_ = client_id;
        activation_epoch_ = activation_epoch;
        ++pending_hides_;
        last_push_ms_ = now_ms;
    }

    // 消费一笔推送记账；返回这个 HideCandidate 是否对应一次仍在时限内的顶字/自动上屏推送。
    bool Consume(std::uint64_t client_id, std::uint64_t activation_epoch, std::uint64_t now_ms)
    {
        if (pending_hides_ == 0 || client_id != client_id_ || activation_epoch != activation_epoch_)
        {
            return false;
        }
        --pending_hides_;
        return now_ms - last_push_ms_ <= kSuppressMs;
    }

  private:
    static constexpr std::uint64_t kSuppressMs = 1000;
    std::uint64_t client_id_ = 0;
    std::uint64_t activation_epoch_ = 0;
    std::uint32_t pending_hides_ = 0;
    std::uint64_t last_push_ms_ = 0;
};
} // namespace FanyImeIpc
