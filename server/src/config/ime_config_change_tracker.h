#pragma once

#include "config/ime_config.h"
#include <optional>
#include <utility>

// Hands the caller the values it saw last time whenever a different config has been loaded since, so
// that it can act on the difference. Not thread safe: one tracker belongs to one thread.
template <typename Snapshot> class ImeConfigChangeTracker
{
  public:
    template <typename Capture> std::optional<Snapshot> Poll(Capture capture)
    {
        ReloadImeConfigIfChanged();
        std::optional<Snapshot> current;
        const ImeConfigRevision revision = ReadLoadedImeConfig([&] { current.emplace(capture()); });
        std::optional<Snapshot> previous;
        if (seen_ && !(seen_->first == revision))
            previous = std::move(seen_->second);
        seen_.emplace(revision, std::move(*current));
        return previous;
    }

  private:
    std::optional<std::pair<ImeConfigRevision, Snapshot>> seen_;
};
