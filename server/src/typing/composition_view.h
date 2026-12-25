#pragma once

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <tuple>
#include <utility>

namespace typing
{
struct CompositionView
{
    std::string raw_input_with_cases;
    std::string segmented_pinyin;
    std::string shuangpin_raw_segmentation;
    std::string shuangpin_quanpin_segmentation;
    bool has_shuangpin_forms = false;
    std::string word_prefix;
    std::size_t caret_position = 0;
    bool japanese_romaji = false;
    bool japanese_kana = false;
    bool temporary_japanese = false;
};

inline bool operator==(const CompositionView &left, const CompositionView &right)
{
    const auto fields = [](const CompositionView &view) {
        return std::tie(view.raw_input_with_cases, view.segmented_pinyin, view.shuangpin_raw_segmentation,
                        view.shuangpin_quanpin_segmentation, view.has_shuangpin_forms, view.word_prefix,
                        view.caret_position, view.japanese_romaji, view.japanese_kana, view.temporary_japanese);
    };
    return fields(left) == fields(right);
}

class PublishedComposition
{
  public:
    void Publish(CompositionView view)
    {
        if (*Load() == view)
            return;
        std::shared_ptr<const CompositionView> next = std::make_shared<const CompositionView>(std::move(view));
        const std::lock_guard lock(mutex_);
        view_.swap(next);
    }

    std::shared_ptr<const CompositionView> Load() const
    {
        const std::lock_guard lock(mutex_);
        return view_;
    }

  private:
    mutable std::mutex mutex_;
    std::shared_ptr<const CompositionView> view_ = std::make_shared<const CompositionView>();
};
} // namespace typing
