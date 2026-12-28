#include "PunctuationLock.h"

#include "Ipc.h"

namespace HostSettings
{
namespace PunctuationLock
{
namespace
{
SRWLOCK g_lock = SRWLOCK_INIT;
Connection *g_connections = nullptr;

struct Exclusive
{
    Exclusive()
    {
        AcquireSRWLockExclusive(&g_lock);
    }
    ~Exclusive()
    {
        ReleaseSRWLockExclusive(&g_lock);
    }
    Exclusive(const Exclusive &) = delete;
    Exclusive &operator=(const Exclusive &) = delete;
};
} // namespace

bool HeldLocked()
{
    for (const Connection *connection = g_connections; connection; connection = connection->next_)
        if (connection->Holds())
            return true;
    return false;
}

namespace
{
void StoreUnlessHeld(int lock)
{
    const Exclusive guard;
    if (!HeldLocked())
        Global::hostState.PunctuationLockMode.store(lock, std::memory_order_relaxed);
}
} // namespace

Connection::Connection(const std::atomic<void *> &workerPipe, const std::atomic<unsigned> &generation)
    : workerPipe_(workerPipe), generation_(generation)
{
    const Exclusive guard;
    next_ = g_connections;
    g_connections = this;
}

Connection::~Connection()
{
    const Exclusive guard;
    Connection **link = &g_connections;
    while (*link != this)
        link = &(*link)->next_;
    *link = next_;
}

bool Connection::Holds() const
{
    return carriedOn_ && HostSettingsChannel::StillConnected(workerPipe_, generation_, *carriedOn_);
}

void Connection::Received(const std::optional<FanyImeHostSettings::Settings> &settings, unsigned connection)
{
    const Exclusive guard;
    carriedOn_.reset();
    if (!settings || (settings->present & FanyImeHostSettings::Field::PunctuationLock) == 0)
        return;
    carriedOn_ = connection;
    if (connection == generation_.load(std::memory_order_acquire))
        Global::hostState.PunctuationLockMode.store(settings->punctuation_lock, std::memory_order_relaxed);
}

bool HeldBySnapshot()
{
    const Exclusive guard;
    return HeldLocked();
}

void Pushed(int lock)
{
    StoreUnlessHeld(lock);
}

void ReadFromFile(int lock)
{
    StoreUnlessHeld(lock);
}
} // namespace PunctuationLock
} // namespace HostSettings
