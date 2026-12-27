// A new Server session must not leave a composition behind whose letters the Server no longer has.
#include "../src/Composition/InlinePreview.h"
#include "../src/IPC/LocalResetText.h"
#include "../src/Key/OfflineCommitPolicy.h"
#include "../src/Thread/ThreadFocusDeparturePolicy.h"
#include <cstdint>
#include <iostream>
#include <string>

using TfEditCookie = unsigned long;
using HRESULT = long;
using UINT = unsigned;
using BOOL = int;
constexpr BOOL FALSE = 0;
constexpr BOOL TRUE = 1;
#define FAILED(hr) ((hr) < 0)

struct ITfContext
{
};

namespace GlobalSettings
{
namespace TsfPreeditStyle
{
constexpr const char *Raw = "raw";
constexpr const char *Empty = "empty";
} // namespace TsfPreeditStyle
std::string style = TsfPreeditStyle::Raw;
const std::string &getTsfPreeditStyle()
{
    return style;
}
} // namespace GlobalSettings

namespace GlobalIme
{
std::wstring word_for_creating_word;
}

struct CStringRange
{
    std::wstring text;
    void Set(const wchar_t *value, size_t length)
    {
        text.assign(value, length);
    }
    const wchar_t *c_str() const
    {
        return text.c_str();
    }
};

struct Engine
{
    std::wstring buffer;
    Engine &GetKeystrokeBuffer()
    {
        return *this;
    }
    std::wstring ToWString() const
    {
        return buffer;
    }
};

LocalResetText openedResetText = LocalResetText::Discard;

struct FocusState
{
    bool LocalResetKeepsTypedText() const
    {
        return openedResetText != LocalResetText::Discard;
    }
    bool LocalResetWaitsForQueuedSessions() const
    {
        return openedResetText == LocalResetText::KeepBehindQueuedSessions;
    }
    bool resetPending = false;
    bool IsLocalResetPending() const
    {
        return resetPending;
    }
};

struct _KEYSTROKE_STATE
{
};
constexpr std::uint64_t FANY_IME_NO_REQUEST_ID = 0;

UINT nextResetToken = 0;
UINT BeginNamedpipeLocalSessionReset(LocalResetText text)
{
    openedResetText = text;
    return ++nextResetToken;
}

struct CMetasequoiaIME
{
    bool composing = true;
    bool offline = false;
    InlinePreview _inlinePreview = InlinePreview::None;
    FocusState _focus;
    UINT _localResyncResetToken = 0;
    Engine engine;
    Engine *_pCompositionProcessorEngine = &engine;
    std::wstring document;

    bool _IsComposing() const
    {
        return composing;
    }
    bool _IsServerUnavailableFallbackActive() const
    {
        return offline;
    }
    void _RequestLocalSessionReset(ITfContext *context, UINT token)
    {
        _RequestCompositionResetEditSession(context, _KEYSTROKE_STATE{}, token);
    }
    HRESULT _RequestKeepTypedTextEditSession(ITfContext *context, UINT)
    {
        _HandleKeepTypedTextAndEndComposition(1, context);
        return 0;
    }
    HRESULT _InvokeKeyHandler(ITfContext *, int, wchar_t, int, const _KEYSTROKE_STATE &, std::uint64_t, std::wstring,
                              UINT)
    {
        document.clear();
        composing = false;
        return 0;
    }
    std::wstring _ApplyCharacterWidthForCommit(const std::wstring &text)
    {
        return text;
    }
    HRESULT _SetCompositionTextAndSelection(TfEditCookie, ITfContext *, CStringRange *range)
    {
        document = range->text;
        _inlinePreview = InlinePreview::None;
        return 0;
    }
    void _DebugCompositionRecovery(const wchar_t *, HRESULT)
    {
    }
    void _DeleteCandidateList(BOOL, ITfContext *)
    {
        engine.buffer.clear();
    }
    void _ClearCreatingWordState()
    {
        GlobalIme::word_for_creating_word.clear();
    }
    void _TerminateComposition(TfEditCookie, ITfContext *, BOOL discardPreview)
    {
        if (discardPreview && _inlinePreview != InlinePreview::None)
        {
            document.clear();
        }
        composing = false;
    }

    struct KeptTextCaret
    {
    };
    KeptTextCaret _CaptureKeptTextCaret(TfEditCookie, ITfContext *)
    {
        return {};
    }
    void _PlaceKeptTextCaret(TfEditCookie, ITfContext *, KeptTextCaret)
    {
    }

    struct
    {
        bool waiting = false;
        bool LeaveWaitingCommits()
        {
            return waiting;
        }
    } _commitReplyPoller;
    bool _backspaceHoldArmed = false;
    int queuesCleared = 0;
    void _ClearDeferredKeyDowns()
    {
        ++queuesCleared;
        _backspaceHoldArmed = false;
    }
    void _ArmEmptyDeferredProjection()
    {
    }

    bool _EndCompositionBeforeSessionRestart(LocalResetText text = LocalResetText::Keep);
    HRESULT _RequestCompositionResetEditSession(ITfContext *pContext, const _KEYSTROKE_STATE &keyState,
                                                UINT resetToken);
    void _HandleKeepTypedTextAndEndComposition(TfEditCookie ec, ITfContext *pContext);
};

#include "session_restart_source.h"

int failures = 0;
void Expect(bool ok, const char *what)
{
    if (!ok)
    {
        std::cerr << "FAILED: " << what << '\n';
        ++failures;
    }
}

void Type(CMetasequoiaIME &ime, const std::wstring &shown)
{
    GlobalSettings::style = GlobalSettings::TsfPreeditStyle::Raw;
    GlobalIme::word_for_creating_word.clear();
    ime.engine.buffer = L"nihao";
    ime.document = shown;
}

int main()
{
    {
        CMetasequoiaIME ime;
        Type(ime, L"ni'hao");
        ime._inlinePreview = InlinePreview::Spelling;
        Expect(ime._EndCompositionBeforeSessionRestart() && !ime.composing && ime.document == L"ni'hao",
               "the shown spelling stays, discard-on-blur preview included, and the composition ends");
        Expect(ime.engine.buffer.empty() && ime.queuesCleared == 0, "the next letters start a fresh spelling");
    }
    {
        CMetasequoiaIME ime;
        Type(ime, L"");
        GlobalSettings::style = GlobalSettings::TsfPreeditStyle::Empty;
        GlobalIme::word_for_creating_word = L"\x4F60";
        ime.engine.buffer = L"hao";
        ime._EndCompositionBeforeSessionRestart();
        Expect(ime.document == L"\x4F60hao", "a hidden preedit writes the chosen words and the spelling");
        Expect(GlobalIme::word_for_creating_word.empty(), "the chosen words do not follow into the next composition");
    }
    {
        CMetasequoiaIME ime;
        Type(ime, L"nihao");
        ITfContext context;
        openedResetText = LocalResetText::Discard;
        ime._RequestLocalSessionReset(&context, 1);
        Expect(ime.document.empty(), "a reset opened to discard cancels");
    }
    {
        CMetasequoiaIME ime;
        Type(ime, L"heard");
        ime._inlinePreview = InlinePreview::Voice;
        ITfContext context;
        openedResetText = LocalResetText::Keep;
        ime._RequestLocalSessionReset(&context, 1);
        Expect(ime.document.empty(), "a voice preview goes even when the reset keeps typed text");
    }
    for (const InlinePreview preview : {InlinePreview::None, InlinePreview::Spelling})
    {
        CMetasequoiaIME ime;
        Type(ime, L"nihao");
        ime._inlinePreview = preview;
        ime.offline = true;
        ime.engine.buffer = L"nihao";
        GlobalSettings::style = GlobalSettings::TsfPreeditStyle::Empty;
        ime._commitReplyPoller.waiting = ime._backspaceHoldArmed = true;
        ime._EndCompositionBeforeSessionRestart(LocalResetText::KeepBehindQueuedSessions);
        Expect(ime.queuesCleared == 1 && ime._backspaceHoldArmed, "keys typed before the caret left are swallowed");
        Expect(ime.document == (preview == InlinePreview::None ? L"nihao" : L""),
               "a caret that left keeps the typed text, except a preview set to vanish");
    }
    for (int left = 0; left < 3; ++left)
    {
        CMetasequoiaIME ime;
        Type(ime, L"nihao");
        ime.offline = left == 0;
        ime._inlinePreview = left == 1 ? InlinePreview::Voice : InlinePreview::None;
        ime._focus.resetPending = left == 2;
        Expect(!ime._EndCompositionBeforeSessionRestart() && ime.composing,
               "offline spelling, voice previews and pending resets are left alone");
    }
    Expect(DocumentSwitchResetText(InlinePreview::None) == LocalResetText::Keep &&
               DocumentSwitchResetText(InlinePreview::Spelling) == LocalResetText::Discard,
           "another document keeps the typed text, except a preview set to vanish");
    constexpr unsigned long kOwn = 7;
    struct Departure
    {
        unsigned long foreground;
        unsigned long focus;
        bool claimed;
        bool cancelsPreview;
        bool lost;
    };
    for (const Departure &departure :
         {Departure{kOwn, kOwn, false, false, false}, Departure{kOwn, 0, true, false, true},
          Departure{kOwn + 1, kOwn, false, true, true}, Departure{0, 0, false, false, true},
          Departure{kOwn, kOwn + 1, false, false, true}})
    {
        ThreadFocusDeparture leaving;
        Expect(leaving.Note(departure.foreground, departure.focus, kOwn) == departure.cancelsPreview,
               "only a named other process cancels a preview");
        Expect(leaving.TakeServerCopyLost(departure.claimed) == departure.lost,
               "another process, an unnamed foreground, focus in another process or another claim loses the copy");
        Expect(!leaving.TakeServerCopyLost(false), "one departure ends one composition");
    }
    return failures == 0 ? 0 : 1;
}
