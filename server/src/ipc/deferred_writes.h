#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
// 交给写线程的词库写入里，结果要让按键线程接着看到的那些（造词）。Settle() 在按键线程上跑：刚写完的逐个收尾；
// 还没写完的，当前输入长到可能出现它时，最多等到它入队后 grace 为止，期限按入队时刻算，连续多个按键加起来也不超过它。
// SettleAll() 不设期限，给会改同一个词的动作用。
class DeferredWrites
{
  private:
    struct Entry
    {
        std::size_t visible_from_input_length = 0;
        std::chrono::steady_clock::time_point deadline;
        std::function<void()> apply;
        bool done = false;
    };

  public:
    explicit DeferredWrites(std::chrono::milliseconds grace) : grace_(grace)
    {
    }

    // 返回要投给写线程的任务；apply 由之后某次 Settle() 在调用 Settle 的线程上跑一次。
    // visible_from_input_length：当前输入不足这么长时，这次写入的结果还不可能出现在候选里。
    std::function<void()> Track(std::function<void()> write, std::function<void()> apply,
                                std::size_t visible_from_input_length)
    {
        auto entry = std::make_shared<Entry>();
        entry->visible_from_input_length = visible_from_input_length;
        entry->deadline = std::chrono::steady_clock::now() + grace_;
        entry->apply = std::move(apply);
        {
            std::lock_guard lock(state_->mutex);
            state_->entries.push_back(entry);
        }
        return [state = state_, entry, write = std::move(write)] {
            struct Finish
            {
                State &state;
                Entry &entry;
                ~Finish()
                {
                    {
                        std::lock_guard lock(state.mutex);
                        entry.done = true;
                    }
                    state.finished.notify_all();
                }
            } finish{*state, *entry};
            write();
        };
    }

    void Settle(std::size_t input_length)
    {
        Collect([&](std::unique_lock<std::mutex> &lock, const Entry &entry) {
            if (input_length >= entry.visible_from_input_length)
                state_->finished.wait_until(lock, entry.deadline, [&] { return entry.done; });
        });
    }

    void SettleFinished()
    {
        Collect([](std::unique_lock<std::mutex> &, const Entry &) {});
    }

    void SettleAll()
    {
        Collect([&](std::unique_lock<std::mutex> &lock, const Entry &entry) {
            state_->finished.wait(lock, [&] { return entry.done; });
        });
    }

  private:
    template <typename WaitFor> void Collect(WaitFor wait_for)
    {
        std::vector<std::shared_ptr<Entry>> ready;
        {
            std::unique_lock lock(state_->mutex);
            auto &entries = state_->entries;
            for (std::size_t i = 0; i < entries.size(); ++i)
            {
                const auto entry = entries[i];
                wait_for(lock, *entry);
            }
            for (auto it = entries.begin(); it != entries.end();)
            {
                if ((*it)->done)
                {
                    ready.push_back(std::move(*it));
                    it = entries.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }
        for (const auto &entry : ready)
            entry->apply();
    }

  private:
    struct State
    {
        std::mutex mutex;
        std::condition_variable finished;
        std::vector<std::shared_ptr<Entry>> entries;
    };

    std::chrono::milliseconds grace_;
    std::shared_ptr<State> state_ = std::make_shared<State>();
};
} // namespace FanyImeIpc
