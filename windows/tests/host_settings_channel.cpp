#include "../../engine/contracts/ipc_negotiation.h"
#include "IPC/HostSettingsChannel.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <optional>
#include <utility>
#include <string>
#include <vector>

using FanyImeHostSettings::Encode;
using FanyImeHostSettings::Settings;
using HostSettingsChannel::Link;
namespace Field = FanyImeHostSettings::Field;

namespace
{
int failures = 0;

void Check(bool condition, const char *what)
{
    if (!condition)
    {
        std::printf("FAIL: %s\n", what);
        ++failures;
    }
}

Settings Changed()
{
    Settings settings;
    settings.default_english = true;
    settings.punctuation_lock = 2;
    settings.language_bar = false;
    settings.switch_language_ctrl = true;
    settings.input_state_chords[1] = {0x20, 3};
    settings.candidate_translations = true;
    for (int i = 0; i < 30; ++i)
        settings.vim_mode_apps.push_back("editor-" + std::to_string(i) + "-\xE4\xB8\xAD.exe");
    return settings;
}

struct Updates final : HostSettingsChannel::Listener
{
    std::vector<std::pair<unsigned, int>> seen;

    void Received(const std::optional<Settings> &settings, unsigned connection) override
    {
        seen.emplace_back(connection, settings ? settings->punctuation_lock : -1);
    }
};

struct Host
{
    std::atomic<void *> pipe{this};
    std::atomic<unsigned> connection{1};
    Updates updates;
    Link link{pipe, connection, updates};

    bool Receive(const std::wstring &frame, unsigned from)
    {
        wchar_t data[FanyImeHostSettings::PacketChars] = {};
        if (frame.size() >= FanyImeHostSettings::PacketChars)
        {
            Check(false, "a frame does not fit the packet");
            return false;
        }
        std::copy(frame.begin(), frame.end(), data);
        return link.Receive(data, from);
    }

    void Frame(const std::wstring &frame)
    {
        if (Receive(frame, connection.load()))
            link.Apply();
    }

    void Send(const std::vector<std::wstring> &frames)
    {
        for (const std::wstring &frame : frames)
            Frame(frame);
    }

    const Settings *Current() const
    {
        return link.Current();
    }

    bool Holds(const Settings &settings) const
    {
        return Current() && *Current() == settings;
    }
};

void RoundTrip()
{
    Host host;
    const auto frames = Encode(Changed(), 1);
    Check(frames.size() > 2, "a long list spans several frames");
    for (const auto &frame : frames)
        Check(frame.size() < FanyImeHostSettings::PacketChars, "every frame leaves room for the terminator");
    Check(Encode(Settings{}, 1).size() <= 2, "the usual snapshot takes at most two frames");
    host.Send(frames);
    Check(host.Holds(Changed()), "a complete snapshot is kept");
    Check(host.Current()->vim_mode_apps == Changed().vim_mode_apps, "the list survives byte for byte");
    Check(!(Changed() == Settings{}), "different settings compare unequal");
}

void Incomplete()
{
    const auto frames = Encode(Changed(), 2);
    for (std::size_t missing = 0; missing < frames.size(); ++missing)
    {
        Host host;
        for (std::size_t i = 0; i < frames.size(); ++i)
            if (i != missing)
                host.Frame(frames[i]);
        Check(!host.Current(), "a snapshot with a missing frame is not used");
    }
    Host reordered;
    auto swapped = frames;
    std::swap(swapped[1], swapped[2]);
    reordered.Send(swapped);
    Check(!reordered.Current(), "frames out of order are not used");

    Host mixed;
    auto other = Encode(Changed(), 3);
    mixed.Frame(frames[0]);
    for (std::size_t i = 1; i < other.size(); ++i)
        mixed.Frame(other[i]);
    Check(!mixed.Current(), "frames of two snapshots are not joined");
    mixed.Send(other);
    Check(mixed.Holds(Changed()), "a later complete snapshot is still taken");
}

void Ordering()
{
    Settings first;
    first.switch_language_ctrl = true;
    Host host;
    host.Send(Encode(first, 5));
    host.Send(Encode(Changed(), 6));
    Check(host.Holds(Changed()), "the later of two changes wins");
    host.Send(Encode(first, 5));
    Check(host.Holds(Changed()), "an older revision arriving late is ignored");
}

void Versions()
{
    Host host;
    auto frames = Encode(Changed(), 1);
    for (auto &frame : frames)
        frame[0] = 2;
    host.Send(frames);
    Check(!host.Current(), "an unknown format version is ignored");

    auto extended = Encode(Settings{}, 2);
    std::wstring later = extended.back().substr(0, FanyImeHostSettings::HeaderChars) + L"later_field 7\n";
    later[1] = static_cast<wchar_t>(extended.size() + 1);
    for (auto &frame : extended)
        frame[2] = later[1];
    later[2] = later[1];
    extended.push_back(later);
    host.Send(extended);
    Check(host.Holds(Settings{}), "an unknown field is skipped");

    std::wstring lacking = Encode(Changed(), 3).front();
    lacking[2] = 1;
    lacking.erase(lacking.rfind(L'\n') + 1);
    lacking.erase(FanyImeHostSettings::HeaderChars, lacking.find(L'\n') + 1 - FanyImeHostSettings::HeaderChars);
    host.Frame(lacking);
    Check(host.Current() && (host.Current()->present & Field::DefaultEnglish) == 0,
          "a field the sender does not know is marked absent");
    Check(host.Current() && (host.Current()->present & Field::LanguageBar) != 0 && !host.Current()->language_bar,
          "the fields it does send are still used");

    std::wstring truncated = Encode(Settings{}, 4).front();
    truncated[2] = 1;
    truncated.pop_back();
    Host broken;
    broken.Frame(truncated);
    Check(!broken.Current(), "a set cut off inside a line is rejected");

    Settings huge;
    huge.vim_mode_apps.assign(400, "a-rather-long-program-name.exe");
    const auto withdrawn = Encode(huge, 5);
    Check(withdrawn.size() == 1, "an oversized snapshot is not sent in part");
    host.Send(withdrawn);
    Check(!host.Current(), "it withdraws the snapshot so the file is read again");
}

void Reconnect()
{
    Host host;
    host.Send(Encode(Changed(), 9));
    host.pipe = nullptr;
    Check(!host.Current(), "nothing is current once the worker pipe is gone");
    host.Send(Encode(Changed(), 10));
    Check(!host.Current(), "nothing becomes current while there is no pipe");

    host.pipe = &host;
    host.connection = 2;
    Check(!host.Current(), "a new pipe starts without a snapshot");
    host.Send(Encode(Settings{}, 1));
    Check(host.Holds(Settings{}), "a restarted Server counts revisions from the start");

    Host replaced;
    replaced.Send(Encode(Changed(), 1));
    replaced.connection = 2;
    Check(!replaced.Current(), "a replaced pipe leaves nothing current");

    Host half;
    const auto frames = Encode(Changed(), 1);
    half.Frame(frames[0]);
    half.connection = 2;
    for (std::size_t i = 1; i < frames.size(); ++i)
        half.Frame(frames[i]);
    Check(!half.Current(), "half a snapshot does not carry over to a new connection");
    half.Send(frames);
    Check(half.Holds(Changed()), "the snapshot is taken when resent after a loss");

    Host late;
    for (const auto &frame : Encode(Changed(), 1))
        late.Receive(frame, 1);
    late.connection = 2;
    Check(late.link.Apply() == nullptr && !late.Current(), "a delivery from a replaced connection is dropped");
}

void LostPost()
{
    Host host;
    const auto frames = Encode(Changed(), 1);
    bool asked = false;
    for (const auto &frame : frames)
        asked = host.Receive(frame, 1);
    Check(asked, "a complete snapshot asks to be applied");
    bool again = false;
    for (const auto &frame : frames)
        again = host.Receive(frame, 1);
    Check(again, "the resent snapshot asks again when the first request was lost");
    Check(host.link.Apply() != nullptr && host.Holds(Changed()), "and applying it takes it");
    for (const auto &frame : frames)
        again = host.Receive(frame, 1);
    Check(!again, "an applied snapshot resent asks for nothing");
}

void TheListenerHearsEachRevisionOnceAsItArrives()
{
    Settings locked;
    locked.punctuation_lock = 1;

    Host host;
    for (const auto &frame : Encode(locked, 1))
        host.Receive(frame, 1);
    Check(host.updates.seen == std::vector<std::pair<unsigned, int>>{{1, 1}}, "heard before anything applies it");
    for (const auto &frame : Encode(locked, 1))
        host.Receive(frame, 1);
    Check(host.updates.seen.size() == 1, "the same revision is not heard twice");
    host.connection = 2;
    host.Send(Encode(Settings{}, 2));
    Check(host.updates.seen.back() == std::pair<unsigned, int>{2, 0}, "with the connection it came over");
}

void Pairings()
{
    using namespace FanyImeProtocol;
    constexpr std::uint32_t older = Capabilities;
    constexpr std::uint32_t newer = Capabilities | HostSettingsSnapshot;
    Check((Negotiate(Hello(1, 1, newer), newer).capabilities & HostSettingsSnapshot) != 0, "both new: offered");
    Check((Negotiate(Hello(1, 1, newer), older).capabilities & HostSettingsSnapshot) == 0, "old Server: not offered");
    Check(Negotiate(Hello(1, 1, newer), older).accepted, "old Server still accepts the new client");
    Check((Negotiate(Hello(1, 1, older), newer).capabilities & HostSettingsSnapshot) == 0, "old client: not offered");
}
} // namespace

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    RoundTrip();
    Incomplete();
    Ordering();
    Versions();
    Reconnect();
    LostPost();
    TheListenerHearsEachRevisionOnceAsItArrives();
    Pairings();
    std::printf("%d failure(s)\n", failures);
    return failures == 0 ? 0 : 1;
}
