// Production write/cancel bodies run with an in-memory text store. No windows or installed TIP.
#include "../src/Composition/InlinePreview.h"
#include "../../engine/contracts/chinese_ascii_spacing.h"
#include "../../engine/contracts/character_width.h"
#include <windows.h>
#include <msctf.h>
#include <functional>
#include <iostream>
#include <string>

struct TestRange
{
    std::wstring text;
    std::function<void()> duringWrite;
    HRESULT Collapse(TfEditCookie, TfAnchor)
    {
        return S_OK;
    }
    HRESULT ShiftEndToRange(TfEditCookie, TestRange *, TfAnchor)
    {
        return S_OK;
    }
    void Release()
    {
    }
};

// The generated methods use only this small text-store surface.
#define ITfRange TestRange
struct TestSelection
{
    TestRange *range = nullptr;
    TF_SELECTIONSTYLE style{};
};
#define TF_SELECTION TestSelection
struct TestContext
{
    TestRange range;
    HRESULT GetSelection(TfEditCookie, ULONG, ULONG, TestSelection *selection, ULONG *fetched)
    {
        selection->range = &range;
        *fetched = 1;
        return S_OK;
    }
    HRESULT GetStart(TfEditCookie, TestRange **out)
    {
        *out = &range;
        return S_OK;
    }
    HRESULT SetSelection(TfEditCookie, ULONG, TestSelection *)
    {
        return S_OK;
    }
};
#define ITfContext TestContext
struct TestComposition
{
    TestRange *range;
    HRESULT GetRange(TestRange **out)
    {
        *out = range;
        return S_OK;
    }
};
struct CStringRange
{
    std::wstring text;
    void Set(const wchar_t *value, size_t length)
    {
        text.assign(value, length);
    }
    const wchar_t *Get() const
    {
        return text.c_str();
    }
    size_t GetLength() const
    {
        return text.size();
    }
};
struct TestEngine
{
    int purges = 0;
    void PurgeVirtualKey()
    {
        ++purges;
    }
};
namespace GlobalIme
{
std::wstring word_for_creating_word, pending_create_word_preedit;
}
namespace MsimeStats
{
int ClassifyText(const wchar_t *, size_t)
{
    return 0;
}
void QueueStatisticsEvent(int)
{
}
} // namespace MsimeStats
HRESULT SafeRangeSetText(TestRange *range, TfEditCookie, DWORD, const wchar_t *text, LONG length)
{
    range->text.assign(text, length);
    if (range->duringWrite)
        range->duringWrite();
    return S_OK;
}

class CMetasequoiaIME
{
  public:
    TestEngine engine;
    TestEngine *_pCompositionProcessorEngine = &engine;
    TestComposition composition{nullptr};
    TestComposition *_pComposition = nullptr;
    InlinePreview _inlinePreview = InlinePreview::None;
    int _gaDisplayAttributeInput = 0;
    int cancels = 0;
    int commits = 0;
    HRESULT _AddComposingAndChar(TfEditCookie, TestContext *, CStringRange *, InlinePreview = InlinePreview::None);
    HRESULT _AddCharAndFinalize(TfEditCookie, TestContext *, CStringRange *, bool = false);
    HRESULT _InsertTextToComposition(TfEditCookie, TestContext *, CStringRange *);
    HRESULT _SetCompositionTextAndSelection(TfEditCookie, TestContext *, CStringRange *);
    // Voice preview and commit must not call this at all. Returning the
    // converted text makes a regression show up in the value checks below.
    std::wstring _ApplyCharacterWidthForCommit(const std::wstring &text)
    {
        return FanyImeCharacterWidth::ToFullWidth(text);
    }
    HRESULT _HandleUpdateVoiceComposition(TfEditCookie, TestContext *, const std::wstring &);
    HRESULT _HandleCommitVoiceComposition(TfEditCookie, TestContext *, const std::wstring &);
    HRESULT _HandleCancelVoiceComposition(TfEditCookie, TestContext *);
    void _StartComposition(TestContext *context)
    {
        composition.range = &context->range;
        _pComposition = &composition;
    }
    void _DeleteCandidateList(BOOL, TestContext *)
    {
    }
    void _SetCompositionDisplayAttributesForRange(TfEditCookie, TestContext *, TestRange *, int)
    {
    }
    BOOL _FindComposingRange(TfEditCookie, TestContext *, TestRange *, TestRange **out)
    {
        *out = nullptr;
        return FALSE;
    }
    void _SetInputString(TfEditCookie ec, TestContext *context, TestRange *, CStringRange *text, BOOL)
    {
        SafeRangeSetText(&context->range, ec, 0, text->Get(), static_cast<LONG>(text->GetLength()));
    }
    HRESULT _HandleCancel(TfEditCookie, TestContext *context)
    {
        ++cancels;
        context->range.text.clear();
        _pComposition = nullptr;
        return S_OK;
    }
    HRESULT _HandleCompleteCommitFirst(TfEditCookie, TestContext *)
    {
        ++commits;
        _pComposition = nullptr;
        return S_OK;
    }
    // 中英文间加空格：直接写入（没有组合）时由 _AddCharAndFinalize 自己决定首尾补不补。
    bool spacingActive = false;
    FanyImeChineseAsciiSpacing::Padding spacingPadding;
    std::wstring remembered;
    bool _IsChineseAsciiSpacingActive() const
    {
        return spacingActive;
    }
    FanyImeChineseAsciiSpacing::Padding _DecideChineseAsciiSpacing(TfEditCookie, TestContext *, TestRange *,
                                                                   std::wstring_view)
    {
        return spacingPadding;
    }
    void _RememberChineseAsciiSpacingText(std::wstring_view written)
    {
        remembered.assign(written);
    }
    void _ForgetChineseAsciiSpacingMemory()
    {
        remembered.clear();
    }
};

#include "voice_ownership_source.h"

int main()
{
    int failures = 0;
    auto check = [&](bool ok, const char *label) {
        std::cout << (ok ? "PASS " : "FAIL ") << label << '\n';
        failures += !ok;
    };
    // Cover each ordinary write entry, including candidate/punctuation and explicit commits.
    for (int entry = 0; entry != 4; ++entry)
    {
        CMetasequoiaIME service;
        TestContext context;
        check(service._HandleUpdateVoiceComposition(0, &context, L"voice") == S_OK &&
                  service._inlinePreview == InlinePreview::Voice && context.range.text == L"voice",
              "voice update owns the preview");
        bool voiceMarkerDuringWrite = true;
        context.range.duringWrite = [&] { voiceMarkerDuringWrite = service._inlinePreview == InlinePreview::Voice; };
        CStringRange keyboard{L"keyboard"};
        HRESULT hr = entry == 0   ? service._AddComposingAndChar(0, &context, &keyboard)
                     : entry == 1 ? service._AddCharAndFinalize(0, &context, &keyboard)
                     : entry == 2 ? service._InsertTextToComposition(0, &context, &keyboard)
                                  : service._SetCompositionTextAndSelection(0, &context, &keyboard);
        check(hr == S_OK && !voiceMarkerDuringWrite && service._inlinePreview != InlinePreview::Voice,
              "ordinary write releases voice ownership before reentrant host callbacks");
        int purges = service.engine.purges;
        check(service._HandleCancelVoiceComposition(0, &context) == S_OK && service.cancels == 0 &&
                  service.engine.purges == purges && context.range.text == L"keyboard",
              "late voice cancel preserves keyboard text and engine state");
        GlobalIme::word_for_creating_word = L"keyboard word";
        GlobalIme::pending_create_word_preedit = L"keyboard pending";
        check(service._HandleUpdateVoiceComposition(0, &context, L"late preview") == S_OK &&
                  service._inlinePreview != InlinePreview::Voice && context.range.text == L"keyboard" &&
                  service.engine.purges == purges,
              "late voice update cannot reclaim keyboard composition");
        for (const std::wstring text : {std::wstring(), std::wstring(L"late result")})
        {
            check(service._HandleCommitVoiceComposition(0, &context, text) == S_OK && service.commits == 0 &&
                      context.range.text == L"keyboard" && service.engine.purges == purges &&
                      GlobalIme::word_for_creating_word == L"keyboard word" &&
                      GlobalIme::pending_create_word_preedit == L"keyboard pending",
                  "late voice commit preserves keyboard text and pending word state");
        }
    }
    CMetasequoiaIME typing;
    TestContext editor;
    typing._StartComposition(&editor);
    CStringRange spelling;
    spelling.Set(L"dazi", 4);
    InlinePreview duringWrite = InlinePreview::None;
    editor.range.duringWrite = [&] { duringWrite = typing._inlinePreview; };
    typing._AddComposingAndChar(0, &editor, &spelling, InlinePreview::Spelling);
    check(duringWrite == InlinePreview::Spelling, "a host ending an unselected spelling sees a disposable preview");
    CStringRange candidate;
    candidate.Set(L"打字", 2);
    typing._InsertTextToComposition(0, &editor, &candidate);
    check(duringWrite == InlinePreview::None && editor.range.text == L"打字",
          "a host ending the candidate write sees committed text");

    CMetasequoiaIME service;
    TestContext context;
    service._HandleUpdateVoiceComposition(0, &context, L"first");
    bool voiceMarkerDuringWrite = false;
    context.range.duringWrite = [&] { voiceMarkerDuringWrite = service._inlinePreview == InlinePreview::Voice; };
    service._HandleUpdateVoiceComposition(0, &context, L"second");
    check(voiceMarkerDuringWrite && context.range.text == L"second", "streaming update retains voice ownership");
    service._HandleCancelVoiceComposition(0, &context);
    check(service.cancels == 1 && context.range.text.empty() && service._inlinePreview != InlinePreview::Voice,
          "voice cancellation still removes its own preview");
    service._HandleCancelVoiceComposition(0, &context);
    check(service.cancels == 1, "duplicate cancellation is harmless");
    service._HandleUpdateVoiceComposition(0, &context, L"new voice");
    service._HandleCommitVoiceComposition(0, &context, L"final voice");
    check(service.commits == 1 && service._inlinePreview != InlinePreview::Voice &&
              context.range.text == L"final voice",
          "a live voice composition still commits normally");

    // 直接写入时按两侧补空格，写进文档和记下来的都是补过的文字；开关关着原样写。
    CMetasequoiaIME spacing;
    TestContext document;
    CStringRange python;
    python.Set(L"Python", 6);
    spacing.spacingActive = true;
    spacing.spacingPadding.before = true;
    spacing.spacingPadding.after = true;
    check(spacing._AddCharAndFinalize(0, &document, &python) == S_OK && document.range.text == L" Python " &&
              spacing.remembered == L" Python ",
          "direct write pads both edges and remembers the written text");
    spacing.spacingActive = false;
    check(spacing._AddCharAndFinalize(0, &document, &python) == S_OK && document.range.text == L"Python" &&
              spacing.remembered.empty(),
          "spacing off writes the text unchanged and forgets the memory");
    return failures ? 1 : 0;
}
