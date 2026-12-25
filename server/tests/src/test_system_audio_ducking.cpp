#include "tests/includes/test_framework.h"
#include "voice-input/system_audio_ducking_policy.h"

#include <cmath>
#include <vector>

using VoiceInput::DuckedVolume;
using VoiceInput::SessionSeen;

namespace
{
bool Near(float a, float b)
{
    return std::fabs(a - b) < 0.0001f;
}
} // namespace

TEST_CASE(DuckingKeepsTheChosenShareOfEachAppsOwnVolume)
{
    REQUIRE(Near(VoiceInput::DuckTargetVolume(0.8f, 50), 0.4f));
    REQUIRE(Near(VoiceInput::DuckTargetVolume(0.5f, 20), 0.1f));
}

TEST_CASE(DuckingASecondSessionOfAnAppDoesNotCompound)
{
    const std::vector<DuckedVolume> ducked = {{L"player", 0.8f, 0.4f}};
    REQUIRE(Near(VoiceInput::DuckOriginalVolume(0.4f, L"player", ducked, SessionSeen::Opened), 0.8f));
    REQUIRE(Near(VoiceInput::DuckOriginalVolume(0.6f, L"player", ducked, SessionSeen::Opened), 0.6f));
    REQUIRE(Near(VoiceInput::DuckOriginalVolume(0.4f, L"browser", ducked, SessionSeen::Opened), 0.4f));
}

TEST_CASE(DuckingASessionPresentAtTheStartTakesItsOwnVolumeAsTheOriginal)
{
    const std::vector<DuckedVolume> ducked = {{L"player", 0.8f, 0.4f}};
    REQUIRE(Near(VoiceInput::DuckOriginalVolume(0.4f, L"player", ducked, SessionSeen::AtStart), 0.4f));
}

TEST_CASE(DuckingASessionOpenedWhileRecordingIsNotRaisedWhenItsVolumeIsAmbiguous)
{
    const std::vector<DuckedVolume> realVolume = {{L"player", 1.0f, 0.1f}, {L"player", 0.1f, 0.01f}};
    REQUIRE(Near(VoiceInput::DuckOriginalVolume(0.1f, L"player", realVolume, SessionSeen::Opened), 0.1f));
    const std::vector<DuckedVolume> sameTarget = {{L"player", 0.803f, 0.402f}, {L"player", 0.797f, 0.398f}};
    REQUIRE(Near(VoiceInput::DuckOriginalVolume(0.4f, L"player", sameTarget, SessionSeen::Opened), 0.797f));
}

TEST_CASE(DuckingRecoveryPicksTheRecordWhoseDuckedVolumeTheAppStillShows)
{
    const std::vector<DuckedVolume> records = {{L"player", 0.8f, 0.4f}, {L"player", 0.5f, 0.25f}};
    const auto first = VoiceInput::DuckRecoverVolume(0.4f, L"player", records);
    REQUIRE(first.has_value());
    REQUIRE(Near(*first, 0.8f));
    REQUIRE(Near(*VoiceInput::DuckRecoverVolume(0.25f, L"player", records), 0.5f));
    REQUIRE(!VoiceInput::DuckRecoverVolume(0.6f, L"player", records).has_value());
    REQUIRE(!VoiceInput::DuckRecoverVolume(0.4f, L"browser", records).has_value());
    const std::vector<DuckedVolume> sameTarget = {{L"player", 0.797f, 0.398f}, {L"player", 0.803f, 0.402f}};
    REQUIRE(Near(*VoiceInput::DuckRecoverVolume(0.4f, L"player", sameTarget), 0.797f));
}

TEST_CASE(DuckingRestoresTheOriginalUnlessTheUserMovedTheSlider)
{
    const DuckedVolume ducked = {L"player", 0.8f, 0.4f};
    const auto restored = VoiceInput::DuckRestoreVolume(0.4f, ducked);
    REQUIRE(restored.has_value());
    REQUIRE(Near(*restored, 0.8f));
    REQUIRE(!VoiceInput::DuckRestoreVolume(0.7f, ducked).has_value());
}
