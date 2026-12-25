#pragma once

#include "engine/core/word_item.h"
#include "global/globals.h"
#include "ipc/candidate_interaction_latch_policy.h"
#include "ipc/candidate_render_sync.h"
#include "ipc/window_phase.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace FanyImeIpc
{
// A page is the immutable value produced by the candidate build. The module owns its generation and never exposes
// the worker's live item list to selection.
struct CandidatePage
{
    std::string input;
    std::uint64_t layout_epoch = 0;
    int page_size = 0;
    Global::CandidatePageSnapshotPtr snapshot;
    std::shared_ptr<const std::vector<WordItem>> items;
    std::uint64_t generation = 0;
};

struct CandidateChoice
{
    std::shared_ptr<const CandidatePage> page;
    WordItem item;
    int index_in_page = 0;
    int absolute_index = 0;
    bool waited = false;
    bool timed_out = false;
};

// 用户正看着的那一页，shown 是界面实际画出的个数。
struct SeenPage
{
    std::shared_ptr<const CandidatePage> page;
    int shown = 0;
};

struct PublishedPaintWait
{
    bool needed = false;
    bool synced = false;
    long long waited_ms = 0;
    std::uint64_t published = 0;
    std::uint64_t painted = 0;
};

// Worker-affine publish/show/latch/selection state machine. The only UI-thread entries are Painted(),
// NoteInteraction(), SetPhase(), OnScreen() and LastPaintedGeneration(); everything else runs on the task thread and
// is serialized by the task queue.
class CandidatePages
{
  public:
    class SurfacePort
    {
      public:
        virtual ~SurfacePort() = default;
        virtual void publish(const CandidatePage &page) = 0;
        virtual void request_show() = 0;
        virtual void hide() = 0;
        virtual void dismiss_window(bool late) = 0;
        virtual bool uiless() const = 0;
    };

    explicit CandidatePages(SurfacePort &surface, std::chrono::milliseconds wait = std::chrono::milliseconds{80})
        : surface_(surface), wait_(wait)
    {
    }

    // True while a page is published for the current input. Callers use this to decide whether a resolution can
    // trust the module instead of falling back to the worker's live list.
    bool HasPage() const
    {
        std::lock_guard lock(mutex_);
        return static_cast<bool>(published_);
    }

    // Generation of the page last published, 0 when there is none. A report the presenter measured on an older
    // page is stale against it.
    std::uint64_t PublishedGeneration() const
    {
        std::lock_guard lock(mutex_);
        return published_ ? published_->generation : 0;
    }

    void SetPhase(WindowPhase phase)
    {
        std::lock_guard lock(mutex_);
        SetPhaseLocked(phase);
    }

    void Withdraw()
    {
        SetPhase(WindowPhase::Hidden);
        surface_.dismiss_window(false);
    }

    void DismissWindow(bool late = false)
    {
        surface_.dismiss_window(late);
    }

    bool OnScreen() const noexcept
    {
        return IsOnScreen(Phase());
    }

    WindowPhase Phase() const noexcept
    {
        return phase_.load(std::memory_order_acquire);
    }

    std::uint64_t LastPublishedGeneration() const noexcept
    {
        return published_generation_.load(std::memory_order_acquire);
    }

    std::uint64_t LastPaintedGeneration() const noexcept
    {
        return painted_generation_.load(std::memory_order_acquire);
    }

    PublishedPaintWait WaitForPublishedPaint()
    {
        const bool uiless = surface_.uiless();
        const auto lags = [this, uiless] {
            return ShouldWaitForCandidateRender(LastPaintedGeneration(), LastPublishedGeneration(), uiless, OnScreen());
        };
        if (!lags())
            return {};
        std::unique_lock lock(mutex_);
        surface_.request_show();
        const auto started = std::chrono::steady_clock::now();
        const bool synced = cv_.wait_for(lock, wait_, [&lags] { return !lags(); });
        const auto waited =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started);
        return {true, synced, static_cast<long long>(waited.count()), LastPublishedGeneration(),
                LastPaintedGeneration()};
    }

    // 界面线程记下的鼠标操作所在页面代次，0 表示没有。不走任务队列：排在它前面的异步结果
    // 必须在合并前就看到它，而且鼠标事件不能打断翻页任务的合并。
    void NoteInteraction(std::uint64_t painted_generation) noexcept
    {
        if (painted_generation != 0)
            interaction_generation_.store(painted_generation, std::memory_order_release);
    }

    // 只认用户操作时屏幕上那一页：已发布但还没画出来的一页不算。
    bool TakeInteraction()
    {
        const std::uint64_t generation = interaction_generation_.exchange(0, std::memory_order_acq_rel);
        if (!ShouldLatchCandidateInteraction(generation, LastPaintedGeneration()))
            return false;
        Gesture(generation);
        return true;
    }

    // Silent publish: the page is what the next show will paint, but no frame is requested. The key path builds a
    // page this way and the caller decides whether to show it.
    void Publish(CandidatePage page)
    {
        std::lock_guard lock(mutex_);
        BeginInputIfChanged(page.input);
        StorePage(std::move(page));
    }

    // First frame, first choice, page move or layout change: publish and request a paint immediately.
    void Show(CandidatePage page)
    {
        std::lock_guard lock(mutex_);
        BeginInputIfChanged(page.input);
        StorePage(std::move(page));
        surface_.request_show();
    }

    // Show the page that was already published, without stamping a new generation.
    void Show()
    {
        std::lock_guard lock(mutex_);
        surface_.request_show();
    }

    // An asynchronous result (mixed input, rerank, cloud/AI, gloss) for the current input: publish and paint now.
    // There is no coalescing window and no per-input frame budget — callers only reach here when the visible list
    // really changed, and holding a real change back leaves the screen behind the list. Returns false when the page
    // belongs to another input or a latched interaction blocks async updates.
    bool Update(CandidatePage page)
    {
        std::lock_guard lock(mutex_);
        if (input_.empty() || page.input != input_ || latched_)
            return false;
        StorePage(std::move(page));
        surface_.request_show();
        return true;
    }

    // Paint the page that is already published. Callers use this after a silent Publish when an asynchronous source
    // decided the rebuilt page should be shown.
    bool UpdateCurrent()
    {
        std::shared_ptr<const CandidatePage> page;
        {
            std::lock_guard lock(mutex_);
            page = published_;
        }
        if (!page)
            return false;
        return Update(*page);
    }

    void Hide()
    {
        std::lock_guard lock(mutex_);
        input_.clear();
        published_.reset();
        rendered_.reset();
        published_pages_.clear();
        latched_ = false;
        rendered_generation_ = 0;
        SetPhaseLocked(WindowPhase::Hidden);
        surface_.hide();
    }

    // Keyboard selection: waits at most wait_ for the rendered generation to catch up, then commits the rendered
    // page. It never commits a newer rebuild the user has not seen.
    std::optional<CandidateChoice> CommitSlot(int index_in_page)
    {
        return Commit(index_in_page, true);
    }

    std::optional<CandidateChoice> CommitHighlighted()
    {
        std::unique_lock lock(mutex_);
        const auto page = (rendered_ && rendered_->input == input_) ? rendered_ : published_;
        if (!page || !page->snapshot)
            return std::nullopt;
        const int index = page->snapshot->selected_index_in_page;
        lock.unlock();
        return Commit(index, true);
    }

    // Pointer selection: the pointer already targeted the rendered page, so do not block the worker.
    std::optional<CandidateChoice> CommitAt(int index_in_page)
    {
        return Commit(index_in_page, false);
    }

    // 按键动作依据的页：当前输入画出来的那一页，落后时像选词一样最多等 wait_。没画过、已隐藏、自绘候选的宿主
    // 返回空。
    std::optional<SeenPage> Seen()
    {
        std::unique_lock lock(mutex_);
        if (surface_.uiless())
            return std::nullopt;
        WaitForPaint(lock);
        if (!rendered_ || rendered_->input != input_ || !rendered_->snapshot || !rendered_->items)
            return std::nullopt;
        return SeenPage{rendered_, ShownCount(*rendered_)};
    }

    // 界面发起的动作（右键菜单、删除快捷键）依据的页：界面报上它画出那一页的代次。那一页已经不在、输入串对不上
    // 或那一格没画出来时返回空，调用方什么也不做。
    std::optional<WordItem> ItemOnPage(std::uint64_t generation, int index_in_page) const
    {
        std::lock_guard lock(mutex_);
        const auto found = std::find_if(published_pages_.begin(), published_pages_.end(),
                                        [generation](const auto &page) { return page->generation == generation; });
        if (found == published_pages_.end() || (*found)->input != input_ || !(*found)->snapshot || !(*found)->items)
            return std::nullopt;
        const CandidatePage &page = **found;
        const int absolute = page.snapshot->page_start + index_in_page;
        if (index_in_page < 0 || index_in_page >= ShownCount(page) || absolute < 0 ||
            absolute >= static_cast<int>(page.items->size()))
            return std::nullopt;
        return (*page.items)[static_cast<std::size_t>(absolute)];
    }

    // UI thread: the presenter echoes the generation it actually painted (including the dedup path). Returns true
    // when this echo belongs to a page the module still knows; a stale or foreign echo must not advance the mirror.
    // shown_count >= 0 says the presenter drew only that many leading items of the page (a fixed-width horizontal
    // window that fits fewer than page_size); slots past it are not on screen and cannot be committed.
    bool Painted(std::uint64_t generation, int shown_count = -1)
    {
        std::lock_guard lock(mutex_);
        if (generation == 0 || generation > published_generation_ || generation < rendered_generation_)
            return false;
        const auto found = std::find_if(published_pages_.begin(), published_pages_.end(),
                                        [generation](const auto &page) { return page->generation == generation; });
        if (found == published_pages_.end() || (*found)->layout_epoch != layout_epoch_)
            return false;
        rendered_ = *found;
        rendered_generation_ = generation;
        painted_generation_.store(AdvanceRenderedCandidateGeneration(LastPaintedGeneration(), generation),
                                  std::memory_order_release);
        rendered_shown_count_ = shown_count;
        cv_.notify_all();
        return true;
    }

    // The user interacted with the page it saw. Freeze only that page; later async updates are rejected
    // until a page for a new input is published or the page is hidden.
    void Gesture(std::uint64_t generation)
    {
        std::lock_guard lock(mutex_);
        if (generation == 0 || generation != rendered_generation_ || !rendered_ || !OnScreen())
            return;
        latched_ = true;
    }

  private:
    void SetPhaseLocked(WindowPhase phase)
    {
        phase_.store(phase, std::memory_order_release);
        if (!IsOnScreen(phase))
            rendered_.reset();
        cv_.notify_all();
    }

    void BeginInputIfChanged(const std::string &input)
    {
        if (input == input_)
            return;
        latched_ = false;
    }

    void StorePage(CandidatePage page)
    {
        input_ = page.input;
        layout_epoch_ = page.layout_epoch;
        const auto published = Store(std::move(page));
        published_ = published;
        surface_.publish(*published);
    }

    std::shared_ptr<const CandidatePage> Store(CandidatePage page)
    {
        page.generation = ++published_generation_;
        if (page.snapshot)
        {
            auto snapshot = std::make_shared<Global::CandidatePageSnapshot>(*page.snapshot);
            snapshot->generation = page.generation;
            page.snapshot = std::move(snapshot);
        }
        auto stored = std::make_shared<const CandidatePage>(std::move(page));
        published_pages_.push_back(stored);
        while (published_pages_.size() > kPageHistory)
            published_pages_.pop_front();
        return stored;
    }

    struct PaintWait
    {
        bool waited = false;
        bool timed_out = false;
    };

    PaintWait WaitForPaint(std::unique_lock<std::mutex> &lock)
    {
        const bool rendered_is_current = rendered_ && rendered_->input == input_;
        if (wait_.count() <= 0 || !OnScreen() || surface_.uiless() ||
            (rendered_is_current && rendered_generation_ >= published_generation_))
            return {};
        // A silently published page has no frame on the way. Ask for one before waiting, or the timeout
        // would always expire; the presenter dedups when the page is already on screen.
        surface_.request_show();
        const bool painted =
            cv_.wait_for(lock, wait_, [this] { return rendered_generation_ >= published_generation_ || !published_; });
        return {true, !painted};
    }

    // 这一页用户能看到几格：界面回报过只画出前几个时以它为准。
    int ShownCount(const CandidatePage &page) const
    {
        const int count = page.snapshot ? static_cast<int>(page.snapshot->page_words.size()) : 0;
        if (rendered_ && page.generation == rendered_generation_ && rendered_shown_count_ >= 0)
            return (std::min)(count, rendered_shown_count_);
        return count;
    }

    std::optional<CandidateChoice> Commit(int index_in_page, bool allow_wait)
    {
        std::unique_lock lock(mutex_);
        if (!published_ && !rendered_)
            return std::nullopt;

        const PaintWait wait = allow_wait ? WaitForPaint(lock) : PaintWait{};

        const auto page = (rendered_ && rendered_->input == input_) ? rendered_ : published_;
        if (!page || !page->snapshot || !page->items)
            return std::nullopt;
        // With no painted page for the current input there is nothing older to fall back to: use the published
        // page rather than dropping the key. This is the first-frame/timeout path; every other path prefers the
        // page the user actually saw.

        const int count = ShownCount(*page);
        if (index_in_page < 0 || index_in_page >= count || index_in_page >= page->page_size || page->page_size <= 0)
            return std::nullopt;
        const int start = page->snapshot->page_start;
        const int absolute = start + index_in_page;
        if (absolute < 0 || absolute >= static_cast<int>(page->items->size()))
            return std::nullopt;

        CandidateChoice choice;
        choice.page = page;
        choice.item = (*page->items)[static_cast<std::size_t>(absolute)];
        choice.index_in_page = index_in_page;
        choice.absolute_index = absolute;
        choice.waited = wait.waited;
        choice.timed_out = wait.timed_out;
        return choice;
    }

    static constexpr std::size_t kPageHistory = 32;

    SurfacePort &surface_;
    std::chrono::milliseconds wait_;

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::string input_;
    std::uint64_t layout_epoch_ = 0;
    std::atomic<std::uint64_t> published_generation_{0};
    std::atomic<std::uint64_t> painted_generation_{0};
    std::atomic<std::uint64_t> interaction_generation_{0};
    std::uint64_t rendered_generation_ = 0;
    std::atomic<WindowPhase> phase_{WindowPhase::Hidden};
    int rendered_shown_count_ = -1;
    bool latched_ = false;
    std::shared_ptr<const CandidatePage> published_;
    std::shared_ptr<const CandidatePage> rendered_;
    std::deque<std::shared_ptr<const CandidatePage>> published_pages_;
};
} // namespace FanyImeIpc
