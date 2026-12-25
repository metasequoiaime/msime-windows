#pragma once

#include "typing/key_event.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <variant>

namespace FanyNamedPipe
{
struct Reply
{
    typing::KeyReply reply;
    std::optional<std::wstring> text = std::nullopt;
    std::function<void()> then = {};
};

struct UiLessPage
{
    std::function<void()> then = {};
};

struct NoReply
{
    template <std::size_t N> explicit NoReply(const char (&literal)[N]) : reason(literal)
    {
    }

    const char *reason;
};

using KeyOutcome = std::variant<Reply, UiLessPage, NoReply>;
} // namespace FanyNamedPipe
