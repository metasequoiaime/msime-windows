#pragma once

#include "session/input_session.h"

#include <functional>
#include <memory>

namespace typing
{
class EngineSessions
{
  public:
    using Create = std::function<std::shared_ptr<IInputSession>()>;

    const std::shared_ptr<IInputSession> &Active() const;
    std::shared_ptr<IInputSession> Persistent() const;

    void Rebuild(const Create &create);
    void EnterTemporary(const Create &create_temporary);
    void LeaveTemporary();
    void SwitchTo(SchemeType wanted, const Create &create);

  private:
    std::shared_ptr<IInputSession> active_;
    std::shared_ptr<IInputSession> before_temporary_;
    // The other native language's session, parked by a language switch so switching
    // back neither rebuilds the engine nor reopens msime.db on the key path. Worker
    // thread only; a task that recreates the session from config drops it, since a
    // scheme or profile change makes it stale.
    std::shared_ptr<IInputSession> parked_;
};
} // namespace typing
