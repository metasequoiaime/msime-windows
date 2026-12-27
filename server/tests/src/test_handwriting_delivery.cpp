// Standalone tests for handwriting candidate delivery policy, TOML config reading,
// and Win32 KEYEVENTF_UNICODE input construction (including surrogate pairs).
#include "handwriting-panel/handwriting_delivery.h"
#include "utils/surface_theme_config.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
#define CHECK(expr)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(expr))                                                                                                   \
        {                                                                                                              \
            throw std::runtime_error("CHECK failed: " #expr);                                                          \
        }                                                                                                              \
    } while (false)

using HandwritingDelivery::BuildUnicodeInputs;
using HandwritingDelivery::DeliverCandidate;
using HandwritingDelivery::DeliveryOutcome;
using HandwritingDelivery::IsTextTargetWindowClass;
using HandwritingDelivery::SelectAction;
using HandwritingDelivery::ShouldClearCanvas;
using HandwritingDelivery::Target;

SelectAction ParseSelectActionFromToml(std::string_view text)
{
    return HandwritingDelivery::ParseSelectActionValue(
        SurfaceThemeConfig::ParseString(text, "handwriting", "select_action"));
}

void TestParseSelectActionFromToml()
{
    CHECK(ParseSelectActionFromToml("") == SelectAction::DirectCommit);
    CHECK(ParseSelectActionFromToml("[appearance]\ntheme_handwriting = \"dark\"\n") == SelectAction::DirectCommit);
    CHECK(ParseSelectActionFromToml("[handwriting]\nselect_action = \"commit\"\n") == SelectAction::DirectCommit);
    CHECK(ParseSelectActionFromToml("[handwriting]\nselect_action = \"copy\"\n") == SelectAction::CopyToClipboard);
    CHECK(ParseSelectActionFromToml("[handwriting] # comment\r\nselect_action = 'copy' # inline\r\n") ==
          SelectAction::CopyToClipboard);
    CHECK(ParseSelectActionFromToml("[ handwriting ]\nselect_action=\"copy\" # [other]\n") ==
          SelectAction::CopyToClipboard);
    CHECK(ParseSelectActionFromToml("[[handwriting]]\nselect_action = \"copy\"\n") == SelectAction::DirectCommit);
    CHECK(ParseSelectActionFromToml("\xEF\xBB\xBF[handwriting]\nselect_action = \"copy\"\n") ==
          SelectAction::CopyToClipboard);
    CHECK(ParseSelectActionFromToml("[handwriting]\nselect_action = \"unknown\"\n") == SelectAction::DirectCommit);
    CHECK(ParseSelectActionFromToml("[other]\nselect_action = \"copy\"\n[handwriting]\n") ==
          SelectAction::DirectCommit);
    CHECK(ParseSelectActionFromToml("[handwriting]\n[other]\nselect_action = \"copy\"\n") ==
          SelectAction::DirectCommit);
}

void TestShippedConfigsAreReadable()
{
    const std::filesystem::path shipped = std::filesystem::u8path(MSIME_DEFAULT_CONFIG_PATH);
    const std::filesystem::path dev =
        shipped.parent_path().parent_path().parent_path() / "server" / "assets" / "config" / "config.toml";
    for (const std::filesystem::path &path : {shipped, dev})
    {
        std::ifstream file(path, std::ios::binary);
        CHECK(static_cast<bool>(file));
        std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        CHECK(SurfaceThemeConfig::ParseString(content, "handwriting", "select_action") == "commit");
        CHECK(!SurfaceThemeConfig::ParseString(content, "appearance", "theme_mode").empty());
        CHECK(SurfaceThemeConfig::ParseString(content, "appearance", "theme_handwriting") == "follow");
        const std::string line = "select_action = \"commit\"";
        const size_t at = content.find(line);
        CHECK(at != std::string::npos);
        content.replace(at, line.size(), "select_action = \"copy\"");
        CHECK(ParseSelectActionFromToml(content) == SelectAction::CopyToClipboard);
    }
}

void TestTargetWindowClasses()
{
    CHECK(IsTextTargetWindowClass(L"Notepad"));
    CHECK(IsTextTargetWindowClass(L"Chrome_WidgetWin_1"));
    for (const wchar_t *excluded : {L"MetasequoiaImeSettingsWindow", L"Progman", L"WorkerW", L"Shell_TrayWnd"})
        CHECK(!IsTextTargetWindowClass(excluded));
}

void TestBuildUnicodeInputsBmpAndSurrogatePair()
{
    CHECK(BuildUnicodeInputs(L"").empty());

    const ULONG_PTR extra = FanyImeSendInputMarker::kFinalText;
    const std::vector<INPUT> bmp = BuildUnicodeInputs(L"\u6c34\u6749");
    CHECK(bmp.size() == 4);
    CHECK(bmp[0].type == INPUT_KEYBOARD);
    CHECK(bmp[0].ki.wVk == 0);
    CHECK(bmp[0].ki.wScan == L'\u6c34');
    CHECK(bmp[0].ki.dwFlags == KEYEVENTF_UNICODE);
    CHECK(bmp[0].ki.dwExtraInfo == extra);
    CHECK(bmp[1].ki.wScan == L'\u6c34');
    CHECK(bmp[1].ki.dwFlags == (KEYEVENTF_UNICODE | KEYEVENTF_KEYUP));
    CHECK(bmp[2].ki.wScan == L'\u6749');
    CHECK(bmp[2].ki.dwFlags == KEYEVENTF_UNICODE);
    CHECK(bmp[3].ki.wScan == L'\u6749');
    CHECK(bmp[3].ki.dwFlags == (KEYEVENTF_UNICODE | KEYEVENTF_KEYUP));

    // CJK Extension B U+20000 encoded as UTF-16 surrogate pair.
    const std::wstring rare = {static_cast<wchar_t>(0xD840), static_cast<wchar_t>(0xDC00)};
    const std::vector<INPUT> surrogate = BuildUnicodeInputs(rare);
    CHECK(surrogate.size() == 4);
    CHECK(surrogate[0].ki.wScan == static_cast<WORD>(0xD840));
    CHECK(surrogate[0].ki.dwFlags == KEYEVENTF_UNICODE);
    CHECK(surrogate[1].ki.wScan == static_cast<WORD>(0xD840));
    CHECK(surrogate[1].ki.dwFlags == (KEYEVENTF_UNICODE | KEYEVENTF_KEYUP));
    CHECK(surrogate[2].ki.wScan == static_cast<WORD>(0xDC00));
    CHECK(surrogate[2].ki.dwFlags == KEYEVENTF_UNICODE);
    CHECK(surrogate[3].ki.wScan == static_cast<WORD>(0xDC00));
    CHECK(surrogate[3].ki.dwFlags == (KEYEVENTF_UNICODE | KEYEVENTF_KEYUP));
}

void TestDeliverCandidateRouting()
{
    // DirectCommit with external target and full injection -> Committed, clears canvas, never copies.
    {
        bool copied = false;
        size_t sentCount = 0;
        const DeliveryOutcome outcome = DeliverCandidate(
            SelectAction::DirectCommit, Target::Ready, L"\u9955",
            [&](std::vector<INPUT> &inputs) -> UINT {
                sentCount = inputs.size();
                return static_cast<UINT>(inputs.size());
            },
            [&](std::wstring_view) {
                copied = true;
                return true;
            });
        CHECK(outcome == DeliveryOutcome::Committed);
        CHECK(ShouldClearCanvas(outcome));
        CHECK(sentCount == 2);
        CHECK(!copied);
    }

    // CopyToClipboard mode -> Copied, keeps canvas, never sends input.
    {
        bool sent = false;
        std::wstring copiedText;
        const DeliveryOutcome outcome = DeliverCandidate(
            SelectAction::CopyToClipboard, Target::Ready, L"\u9955",
            [&](std::vector<INPUT> &) -> UINT {
                sent = true;
                return 0;
            },
            [&](std::wstring_view text) {
                copiedText.assign(text);
                return true;
            });
        CHECK(outcome == DeliveryOutcome::Copied);
        CHECK(!ShouldClearCanvas(outcome));
        CHECK(!sent);
        CHECK(copiedText == L"\u9955");
    }

    // DirectCommit without an external foreground window -> falls back to clipboard, keeps canvas.
    {
        bool sent = false;
        std::wstring copiedText;
        const DeliveryOutcome outcome = DeliverCandidate(
            SelectAction::DirectCommit, Target::None, L"\u9955",
            [&](std::vector<INPUT> &) -> UINT {
                sent = true;
                return 0;
            },
            [&](std::wstring_view text) {
                copiedText.assign(text);
                return true;
            });
        CHECK(outcome == DeliveryOutcome::FallbackCopiedNoTarget);
        CHECK(!ShouldClearCanvas(outcome));
        CHECK(!sent);
        CHECK(copiedText == L"\u9955");
    }

    // A higher-integrity target -> clipboard without trying, because SendInput would claim success.
    {
        bool sent = false;
        const DeliveryOutcome outcome = DeliverCandidate(
            SelectAction::DirectCommit, Target::Blocked, L"\u9955",
            [&](std::vector<INPUT> &inputs) -> UINT {
                sent = true;
                return static_cast<UINT>(inputs.size());
            },
            [](std::wstring_view) { return true; });
        CHECK(outcome == DeliveryOutcome::FallbackCopiedSendBlocked);
        CHECK(!ShouldClearCanvas(outcome));
        CHECK(!sent);
    }

    // DirectCommit injects nothing -> falls back to clipboard.
    {
        std::wstring copiedText;
        const DeliveryOutcome outcome = DeliverCandidate(
            SelectAction::DirectCommit, Target::Ready, L"\u9955", [](std::vector<INPUT> &) -> UINT { return 0; },
            [&](std::wstring_view text) {
                copiedText.assign(text);
                return true;
            });
        CHECK(outcome == DeliveryOutcome::FallbackCopiedSendBlocked);
        CHECK(!ShouldClearCanvas(outcome));
        CHECK(copiedText == L"\u9955");
    }

    // DirectCommit partial injection -> PartialCommit, does not duplicate via clipboard.
    {
        bool copied = false;
        const DeliveryOutcome outcome = DeliverCandidate(
            SelectAction::DirectCommit, Target::Ready, L"\u6c34\u6749", [](std::vector<INPUT> &) -> UINT { return 2; },
            [&](std::wstring_view) {
                copied = true;
                return true;
            });
        CHECK(outcome == DeliveryOutcome::PartialCommit);
        CHECK(!ShouldClearCanvas(outcome));
        CHECK(!copied);
    }

    // DirectCommit with external target, surrogate pair, and full injection -> Committed, clears canvas, propagates
    // extraInfo.
    {
        bool copied = false;
        size_t sentCount = 0;
        ULONG_PTR observedExtra = 0;
        const std::wstring rare = {static_cast<wchar_t>(0xD840), static_cast<wchar_t>(0xDC00)};
        const DeliveryOutcome outcome = DeliverCandidate(
            SelectAction::DirectCommit, Target::Ready, rare,
            [&](std::vector<INPUT> &inputs) -> UINT {
                sentCount = inputs.size();
                if (!inputs.empty())
                {
                    observedExtra = inputs.front().ki.dwExtraInfo;
                }
                return static_cast<UINT>(inputs.size());
            },
            [&](std::wstring_view) {
                copied = true;
                return true;
            });
        CHECK(outcome == DeliveryOutcome::Committed);
        CHECK(ShouldClearCanvas(outcome));
        CHECK(sentCount == 4);
        CHECK(observedExtra == FanyImeSendInputMarker::kFinalText);
        CHECK(!copied);
    }

    // Empty candidate or failed clipboard (direct copy and both fallbacks) -> ClipboardFailed.
    {
        const DeliveryOutcome emptyOutcome = DeliverCandidate(
            SelectAction::DirectCommit, Target::Ready, L"", [](std::vector<INPUT> &) -> UINT { return 0; },
            [](std::wstring_view) { return true; });
        CHECK(emptyOutcome == DeliveryOutcome::ClipboardFailed);

        const DeliveryOutcome copyFail = DeliverCandidate(
            SelectAction::CopyToClipboard, Target::Ready, L"\u9955", [](std::vector<INPUT> &) -> UINT { return 0; },
            [](std::wstring_view) { return false; });
        CHECK(copyFail == DeliveryOutcome::ClipboardFailed);

        const DeliveryOutcome noTargetCopyFail = DeliverCandidate(
            SelectAction::DirectCommit, Target::None, L"\u9955", [](std::vector<INPUT> &) -> UINT { return 0; },
            [](std::wstring_view) { return false; });
        CHECK(noTargetCopyFail == DeliveryOutcome::ClipboardFailed);
        CHECK(!ShouldClearCanvas(noTargetCopyFail));

        const DeliveryOutcome blockedCopyFail = DeliverCandidate(
            SelectAction::DirectCommit, Target::Ready, L"\u9955", [](std::vector<INPUT> &) -> UINT { return 0; },
            [](std::wstring_view) { return false; });
        CHECK(blockedCopyFail == DeliveryOutcome::ClipboardFailed);
        CHECK(!ShouldClearCanvas(blockedCopyFail));
    }
}
} // namespace

int main()
{
    try
    {
        TestParseSelectActionFromToml();
        TestShippedConfigsAreReadable();
        TestTargetWindowClasses();
        TestBuildUnicodeInputsBmpAndSurrogatePair();
        TestDeliverCandidateRouting();
        return 0;
    }
    catch (const std::exception &ex)
    {
        std::cerr << ex.what() << '\n';
        return 1;
    }
}
