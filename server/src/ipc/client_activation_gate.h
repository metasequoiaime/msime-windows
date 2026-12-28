#pragma once

#include <mutex>

namespace FanyImeIpc
{
class ClientActivationGate
{
  public:
    template <typename Post> bool Activate(Post try_post)
    {
        std::lock_guard lock(mutex_);
        deferred_ = !try_post();
        return !deferred_;
    }

    template <typename Post> void Replay(Post try_post)
    {
        std::lock_guard lock(mutex_);
        if (deferred_)
            deferred_ = !try_post();
    }

    template <typename Post> bool Deactivate(Post try_post)
    {
        std::lock_guard lock(mutex_);
        deferred_ = false;
        return try_post();
    }

  private:
    std::mutex mutex_;
    bool deferred_ = false;
};
} // namespace FanyImeIpc
