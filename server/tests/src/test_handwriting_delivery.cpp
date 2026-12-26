// Standalone tests for handwriting candidate delivery policy, TOML config reading,
// and Win32 KEYEVENTF_UNICODE input construction (including surrogate pairs).
#include "handwriting-panel/handwriting_delivery.h"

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
using HandwritingDelivery::LoadSelectActionFromFile;
using HandwritingDelivery::ParseSelectActionFromToml;
using HandwritingDelivery::SelectAction;
using HandwritingDelivery::ShouldClearCanvas;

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

void TestLoadSelectActionFromFile()
{
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        std::filesystem::u8path("msime-handwriting-delivery-\xE6\xB0\xB4\xE6\x9D\x89-test");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::filesystem::path missing = dir / L"does-not-exist.toml";
    std::filesystem::remove(missing, ec);
    CHECK(LoadSelectActionFromFile(missing) == SelectAction::DirectCommit);

    const std::filesystem::path config = dir / L"config.toml";
    {
        std::ofstream out(config, std::ios::binary | std::ios::trunc);
        out << "[handwriting]\nselect_action = \"copy\"\n";
    }
    CHECK(LoadSelectActionFromFile(config) == SelectAction::CopyToClipboard);

    {
        std::ofstream out(config, std::ios::binary | std::ios::trunc);
        out << "[handwriting]\nselect_action = \"commit\"\n";
    }
    CHECK(LoadSelectActionFromFile(config) == SelectAction::DirectCommit);

    std::filesystem::remove_all(dir, ec);

#ifdef MSIME_DEFAULT_CONFIG_PATH
    const std::filesystem::path shipped = std::filesystem::u8path(MSIME_DEFAULT_CONFIG_PATH);
    const std::filesystem::path dev =
        shipped.parent_path().parent_path().parent_path() / "server" / "assets" / "config" / "config.toml";
    for (const std::filesystem::path &path : {shipped, dev})
    {
        CHECK(std::filesystem::exists(path));
        CHECK(LoadSelectActionFromFile(path) == SelectAction::DirectCommit);

        // Replace the real key inside the full 870-line template to prove the parser
        // actually locates [handwriting].select_action instead of falling back to default.
        std::ifstream file(path, std::ios::binary);
        CHECK(static_cast<bool>(file));
        std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        const size_t at = content.find("select_action = \"commit\"");
        CHECK(at != std::string::npos);
        content.replace(at, std::string("select_action = \"commit\"").size(), "select_action = \"copy\"");
        CHECK(ParseSelectActionFromToml(content) == SelectAction::CopyToClipboard);
    }
#endif
}

void TestBuildUnicodeInputsBmpAndSurrogatePair()
{
    CHECK(BuildUnicodeInputs(L"").empty());

    const ULONG_PTR extra = 0x1234;
    const std::vector<INPUT> bmp = BuildUnicodeInputs(L"\u6c34\u6749", extra);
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
    const std::vector<INPUT> surrogate = BuildUnicodeInputs(rare, extra);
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
            SelectAction::DirectCommit, true, L"\u9955",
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
            SelectAction::CopyToClipboard, true, L"\u9955",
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
            SelectAction::DirectCommit, false, L"\u9955",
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

    // DirectCommit blocked by UIPI (0 events injected) -> falls back to clipboard.
    {
        std::wstring copiedText;
        const DeliveryOutcome outcome = DeliverCandidate(
            SelectAction::DirectCommit, true, L"\u9955", [](std::vector<INPUT> &) -> UINT { return 0; },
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
            SelectAction::DirectCommit, true, L"\u6c34\u6749", [](std::vector<INPUT> &) -> UINT { return 2; },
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
            SelectAction::DirectCommit, true, rare,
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
            },
            static_cast<ULONG_PTR>(0x5A5A));
        CHECK(outcome == DeliveryOutcome::Committed);
        CHECK(ShouldClearCanvas(outcome));
        CHECK(sentCount == 4);
        CHECK(observedExtra == static_cast<ULONG_PTR>(0x5A5A));
        CHECK(!copied);
    }

    // Empty candidate or failed clipboard (direct copy and both fallbacks) -> ClipboardFailed.
    {
        const DeliveryOutcome emptyOutcome = DeliverCandidate(
            SelectAction::DirectCommit, true, L"", [](std::vector<INPUT> &) -> UINT { return 0; },
            [](std::wstring_view) { return true; });
        CHECK(emptyOutcome == DeliveryOutcome::ClipboardFailed);

        const DeliveryOutcome copyFail = DeliverCandidate(
            SelectAction::CopyToClipboard, true, L"\u9955", [](std::vector<INPUT> &) -> UINT { return 0; },
            [](std::wstring_view) { return false; });
        CHECK(copyFail == DeliveryOutcome::ClipboardFailed);

        const DeliveryOutcome noTargetCopyFail = DeliverCandidate(
            SelectAction::DirectCommit, false, L"\u9955", [](std::vector<INPUT> &) -> UINT { return 0; },
            [](std::wstring_view) { return false; });
        CHECK(noTargetCopyFail == DeliveryOutcome::ClipboardFailed);
        CHECK(!ShouldClearCanvas(noTargetCopyFail));

        const DeliveryOutcome blockedCopyFail = DeliverCandidate(
            SelectAction::DirectCommit, true, L"\u9955", [](std::vector<INPUT> &) -> UINT { return 0; },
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
        TestLoadSelectActionFromFile();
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
