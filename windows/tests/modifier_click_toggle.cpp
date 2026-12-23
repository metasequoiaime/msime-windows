#include <windows.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "Key/ModifierClickWatch.h"

namespace
{
std::array<bool, 256> down{};
std::array<bool, 256> pressedSinceRead{};
std::array<bool, 256> toggled{};
int postedReleases = 0;

SHORT FakeAsyncKeyState(int key)
{
    const int state = (down[key & 0xff] ? 0x8000 : 0) | (pressedSinceRead[key & 0xff] ? 1 : 0);
    pressedSinceRead[key & 0xff] = false;
    return static_cast<SHORT>(state);
}

SHORT FakeThreadKeyState(int key)
{
    return static_cast<SHORT>((down[key & 0xff] ? 0x8000 : 0) | (toggled[key & 0xff] ? 1 : 0));
}

BOOL FakePostMessage(HWND, UINT, WPARAM, LPARAM)
{
    ++postedReleases;
    return TRUE;
}

void Press(int key)
{
    down[key] = true;
    pressedSinceRead[key] = true;
    toggled[key] = !toggled[key];
}

void Release(int key)
{
    down[key] = false;
}

void Click()
{
    Press(VK_LBUTTON);
    Release(VK_LBUTTON);
}

void ClickThatTheEditControlReadsFirst()
{
    Click();
    FakeAsyncKeyState(VK_LBUTTON);
}
} // namespace

#define GetAsyncKeyState FakeAsyncKeyState
#define GetKeyState FakeThreadKeyState
#undef PostMessage
#define PostMessage FakePostMessage
#define GetMessageExtraInfo() 0
#define DebugTsfIssue47(...)

struct ITfContext
{
};
struct _KEYSTROKE_STATE
{
};

namespace Global
{
const GUID MetasequoiaIMEGuidImeModePreserveKey = {1, 0, 0, {0}};
const GUID MetasequoiaIMEGuidImeModePreserveKey03 = {3, 0, 0, {0}};
BOOL IsShiftKeyDownOnly = FALSE;
void UpdateModifiers(WPARAM, LPARAM)
{
}
} // namespace Global

namespace FanyUtils
{
struct Hotkeys
{
    bool shift = true;
    bool ctrl = true;
};
Hotkeys ReadConfiguredSwitchLanguageHotkeys()
{
    return {};
}
} // namespace FanyUtils

bool IsShiftVk(UINT code)
{
    return code == VK_SHIFT;
}
bool IsSelfGeneratedSendInputExtraInfo(ULONG_PTR)
{
    return false;
}
void ClearReleasedShiftModifierState()
{
}
constexpr UINT WM_BareShiftRelease = WM_USER + 100;

struct CMetasequoiaIME
{
    bool _shiftHotkeyArmed = false;
    bool _ctrlHotkeyArmed = false;
    std::chrono::steady_clock::time_point _modifierHotkeyExpire{};
    ModifierClickWatch _modifierClickWatch;

    HHOOK _bareShiftHook = nullptr;
    BYTE _bareShiftDownMask = 0;
    bool _bareShiftArmed = false;
    UINT _bareShiftSequence = 0;
    uint64_t _bareShiftFocusGeneration = 0;
    uint64_t _deferredKeyFocusGeneration = 1;
    ULONGLONG _bareShiftExpireTick = 0;
    HWND _msgWndHandle = reinterpret_cast<HWND>(1);
    static CMetasequoiaIME *_bareShiftHookOwner;

    bool candidateSlotsEnabled = false;
    int candidateSlots = 0;
    std::vector<int> toggles;

    bool _TryQueueCandidateSlotRelease(ITfContext *, WPARAM wParam, LPARAM)
    {
        const bool armed = wParam == VK_SHIFT ? _shiftHotkeyArmed : _ctrlHotkeyArmed;
        if (!candidateSlotsEnabled || !armed)
            return false;
        _shiftHotkeyArmed = false;
        _ctrlHotkeyArmed = false;
        ++candidateSlots;
        return true;
    }
    bool _HasDeferredKeyBarrier() const
    {
        return false;
    }
    BOOL _IsKeyEaten(ITfContext *, UINT, UINT *, WCHAR *, _KEYSTROKE_STATE *, void *, bool, LPARAM)
    {
        return FALSE;
    }
    void _MarkBareShiftHandled()
    {
    }
    bool _QueueInputHotkey(ITfContext *, REFGUID hotkeyGuid, BOOL *)
    {
        toggles.push_back(static_cast<int>(hotkeyGuid.Data1));
        return true;
    }

    void _TrackModifierHotkeyArming(WPARAM wParam, LPARAM lParam, bool isKeyUp);
    void _DisarmModifierHotkeyAfterMouseClick(WPARAM wParam);
    bool _MatchModifierReleaseHotkey(WPARAM wParam, GUID *hotkeyGuid);
    static LRESULT CALLBACK _BareShiftKeyboardHookProc(int code, WPARAM wParam, LPARAM lParam);
    HRESULT OnTestKeyUp(ITfContext *pContext, WPARAM wParam, LPARAM lParam, BOOL *pIsEaten);
    HRESULT OnKeyUp(ITfContext *pContext, WPARAM wParam, LPARAM lParam, BOOL *pIsEaten);
};

CMetasequoiaIME *CMetasequoiaIME::_bareShiftHookOwner = nullptr;

#include "modifier_click_source.h"

#undef PostMessage
#undef GetKeyState
#undef GetAsyncKeyState

namespace
{
enum class Callbacks
{
    TestThenKeyUp,
    TestKeyUpOnly,
    KeyUpOnly,
};

enum class Mouse
{
    Idle,
    ClickedBefore,
    ClickedDuring,
};

int failures = 0;

void Expect(bool condition, const char *what, int modifier)
{
    if (!condition)
    {
        ++failures;
        std::printf("FAILED: %s (modifier 0x%02x)\n", what, modifier);
    }
}

void PressModifier(CMetasequoiaIME &ime, int modifier, Mouse mouse)
{
    down = {};
    pressedSinceRead = {};
    if (mouse == Mouse::ClickedBefore)
        Click();
    Press(modifier);
    ime._TrackModifierHotkeyArming(modifier, 1, false);
    if (mouse == Mouse::ClickedDuring)
        ClickThatTheEditControlReadsFirst();
}

void ReleaseModifier(CMetasequoiaIME &ime, int modifier, Callbacks callbacks = Callbacks::TestThenKeyUp)
{
    ITfContext context;
    BOOL eaten = TRUE;
    Release(modifier);
    if (callbacks != Callbacks::KeyUpOnly)
        ime.OnTestKeyUp(&context, modifier, 0, &eaten);
    if (callbacks != Callbacks::TestKeyUpOnly)
        ime.OnKeyUp(&context, modifier, 0, &eaten);
}

void SinkToggle(int modifier, Mouse mouse, Callbacks callbacks)
{
    CMetasequoiaIME ime;
    PressModifier(ime, modifier, mouse);
    ReleaseModifier(ime, modifier, callbacks);
    const std::vector<int> expected =
        mouse == Mouse::ClickedDuring ? std::vector<int>{} : std::vector<int>{modifier == VK_SHIFT ? 1 : 3};
    Expect(ime.toggles == expected, "sink toggle", modifier);
}

void SinkCandidateSlot(int modifier, Mouse mouse)
{
    CMetasequoiaIME ime;
    ime.candidateSlotsEnabled = true;
    PressModifier(ime, modifier, mouse);
    ReleaseModifier(ime, modifier);
    Expect(ime.candidateSlots == (mouse == Mouse::ClickedDuring ? 0 : 1), "candidate slot", modifier);
    Expect(ime.toggles.empty(), "a candidate slot press never toggles", modifier);
}

void SinkReleaseAfterTheTimeLimit(int modifier)
{
    CMetasequoiaIME ime;
    PressModifier(ime, modifier, Mouse::Idle);
    ime._modifierHotkeyExpire = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    ReleaseModifier(ime, modifier);
    Expect(ime.toggles.empty(), "sink release after the time limit", modifier);
}

void SinkAutoRepeatKeepsTheClick(int modifier)
{
    CMetasequoiaIME ime;
    PressModifier(ime, modifier, Mouse::ClickedDuring);
    ime._TrackModifierHotkeyArming(modifier, 0x40000001, false);
    ReleaseModifier(ime, modifier);
    Expect(ime.toggles.empty(), "auto-repeat keeps the earlier click", modifier);
}

void HookedShift(const char *what, Mouse mouse, bool expired, bool autoRepeat, int expectedPosts)
{
    down = {};
    pressedSinceRead = {};
    postedReleases = 0;
    CMetasequoiaIME ime;
    CMetasequoiaIME::_bareShiftHookOwner = &ime;
    if (mouse == Mouse::ClickedBefore)
        Click();
    Press(VK_SHIFT);
    CMetasequoiaIME::_BareShiftKeyboardHookProc(HC_ACTION, VK_SHIFT, 0x002A0001);
    if (mouse == Mouse::ClickedDuring)
        ClickThatTheEditControlReadsFirst();
    if (expired)
        ime._bareShiftExpireTick = 0;
    if (autoRepeat)
        CMetasequoiaIME::_BareShiftKeyboardHookProc(HC_ACTION, VK_SHIFT, 0x402A0001);
    Release(VK_SHIFT);
    CMetasequoiaIME::_BareShiftKeyboardHookProc(HC_ACTION, VK_SHIFT, static_cast<LPARAM>(0xC02A0001u));
    Expect(postedReleases == expectedPosts, what, VK_SHIFT);
    CMetasequoiaIME::_bareShiftHookOwner = nullptr;
}
} // namespace

int main()
{
    for (const int modifier : {VK_SHIFT, VK_CONTROL})
    {
        for (const Mouse mouse : {Mouse::Idle, Mouse::ClickedBefore, Mouse::ClickedDuring})
        {
            for (const Callbacks callbacks : {Callbacks::TestThenKeyUp, Callbacks::TestKeyUpOnly, Callbacks::KeyUpOnly})
                SinkToggle(modifier, mouse, callbacks);
        }
        SinkCandidateSlot(modifier, Mouse::Idle);
        SinkCandidateSlot(modifier, Mouse::ClickedDuring);
        SinkReleaseAfterTheTimeLimit(modifier);
        SinkAutoRepeatKeepsTheClick(modifier);
    }
    HookedShift("mintty idle release", Mouse::Idle, false, false, 1);
    HookedShift("mintty click before the press", Mouse::ClickedBefore, false, false, 1);
    HookedShift("mintty click during the press", Mouse::ClickedDuring, false, false, 0);
    HookedShift("mintty release after the time limit", Mouse::Idle, true, false, 0);
    HookedShift("mintty auto-repeat keeps the earlier click", Mouse::ClickedDuring, false, true, 0);
    return failures == 0 ? 0 : 1;
}
