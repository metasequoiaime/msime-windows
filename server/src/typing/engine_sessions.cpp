#include "typing/engine_sessions.h"

#include <utility>

namespace typing
{
const std::shared_ptr<IInputSession> &EngineSessions::Active() const
{
    return active_;
}

std::shared_ptr<IInputSession> EngineSessions::Persistent() const
{
    return before_temporary_ ? before_temporary_ : active_;
}

void EngineSessions::Rebuild(const Create &create)
{
    LeaveTemporary();
    parked_.reset();
    active_ = create();
}

void EngineSessions::EnterTemporary(const Create &create_temporary)
{
    before_temporary_ = active_;
    active_ = create_temporary();
}

void EngineSessions::LeaveTemporary()
{
    if (!before_temporary_)
        return;
    active_ = before_temporary_;
    before_temporary_.reset();
}

void EngineSessions::SwitchTo(SchemeType wanted, const Create &create)
{
    LeaveTemporary();
    if (active_ && active_->current_scheme_type() == wanted)
        return;
    std::shared_ptr<IInputSession> next;
    if (parked_ && parked_->current_scheme_type() == wanted)
        next = std::move(parked_);
    else
        next = create();
    parked_ = std::move(active_);
    active_ = std::move(next);
}
} // namespace typing
