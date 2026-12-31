#pragma once

#include <atomic>
#include <cstdint>

namespace VoiceInput
{
// 0 = no lock; an even ticket = Space asked for a lock the control thread has
// not applied yet; ticket | 1 = applied. Tickets are never reused, so a command
// carrying an old ticket cannot touch a newer request.
struct RecordingLock
{
    std::atomic<std::uintptr_t> state{0};
    std::atomic<std::uintptr_t> next_ticket{2};

    static std::uintptr_t TicketOf(std::uintptr_t state_value)
    {
        return state_value & ~std::uintptr_t{1};
    }

    std::uintptr_t CurrentTicket() const
    {
        return TicketOf(state.load(std::memory_order_acquire));
    }

    bool IsRequested() const
    {
        return state.load(std::memory_order_acquire) != 0;
    }

    std::uintptr_t Request()
    {
        if (IsRequested())
            return 0;
        const std::uintptr_t ticket = next_ticket.fetch_add(2, std::memory_order_relaxed);
        std::uintptr_t expected = 0;
        if (!state.compare_exchange_strong(expected, ticket, std::memory_order_acq_rel, std::memory_order_acquire))
            return 0;
        return ticket;
    }

    bool Apply(std::uintptr_t ticket)
    {
        std::uintptr_t expected = ticket;
        return state.compare_exchange_strong(expected, ticket | std::uintptr_t{1}, std::memory_order_acq_rel,
                                             std::memory_order_acquire);
    }

    void Withdraw(std::uintptr_t ticket)
    {
        std::uintptr_t expected = ticket;
        state.compare_exchange_strong(expected, 0, std::memory_order_acq_rel, std::memory_order_acquire);
    }

    // Clear the pending or applied lock only when it belongs to the request the
    // command was created for. A newer Space request always has a newer ticket.
    void ClearForRequest(std::uintptr_t ticket)
    {
        if (ticket == 0)
            return;
        std::uintptr_t current = state.load(std::memory_order_acquire);
        while (TicketOf(current) == ticket)
        {
            if (state.compare_exchange_weak(current, 0, std::memory_order_acq_rel, std::memory_order_acquire))
                return;
        }
    }

    // A Stop/Cancel executes on the control thread, so an applied lock present at
    // its entry belongs to the recording it is ending. Clear that applied lock, or
    // the pending request carrying this command's ticket; a newer pending request
    // must stay for its own Lock command.
    void ClearForRecordingEnd(std::uintptr_t ticket)
    {
        std::uintptr_t current = state.load(std::memory_order_acquire);
        while (current != 0 && ((current & std::uintptr_t{1}) != 0 || TicketOf(current) == ticket))
        {
            if (state.compare_exchange_weak(current, 0, std::memory_order_acq_rel, std::memory_order_acquire))
                return;
        }
    }
};
} // namespace VoiceInput
