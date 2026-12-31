#include "e2e_client.h"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <iostream>
#include <random>
#include <thread>

namespace
{
struct Scenario
{
    const char *group;
    const char *name;
    void (*run)();
};

const Scenario kScenarios[] = {
    {"quanpin", "a host still on the pipe names without the session suffix types and commits",
     [] {
         Client c(true, 0, true);
         c.Type("nihao");
         c.ExpectCommit(Space, L"你好", "space");
     }},
    {"quanpin", "space commits the first candidate of typed pinyin",
     [] {
         Client c(false);
         c.Type("nihao");
         c.ExpectCommit(Space, L"你好", "space");
     }},
    {"quanpin", "the Aux pipe reports the page a client is typing on and nothing after Escape",
     [] {
         Client c;
         c.Type("shi");
         c.Press(Down, "arrow down");
         const std::string typed = ReadCandidateState();
         const auto has = [&typed](const std::string &part) { return typed.find(part) != std::string::npos; };
         Expect(has("\"raw\":\"shi\"") && has("\"selected\":1") && has("\"text\":\"" + Utf8(c.words.at(1)) + "\"") &&
                    has("\"client_pid\":" + std::to_string(GetCurrentProcessId())),
                "unexpected state " + typed);
         c.Send(EscapeKey);
         c.Activate();
         const std::string after = ReadCandidateState();
         Expect(after.find("\"candidates\":[]") != std::string::npos && after.find("\"raw\":\"\"") != std::string::npos,
                "state after Escape: " + after);
     }},
    {"quanpin", "a digit commits the candidate at that position",
     [] {
         Client c;
         c.Type("shi");
         Expect(c.words.size() > 2, "fewer than three candidates for shi");
         c.ExpectCommit(Digit(3), c.words[2], "digit 3");
     }},
    {"quanpin", "a digit after paging commits from the page on screen",
     [] {
         Client c;
         c.Type("shi");
         const auto first = c.words;
         c.Press(NextPage, "next page");
         Expect(!c.words.empty() && c.words != first, "the next page shows the same candidates");
         c.ExpectCommit(Digit(1), c.words[0], "digit on page two");
     }},
    {"quanpin", "paging back returns to the first page",
     [] {
         Client c;
         c.Type("shi");
         const auto first = c.words;
         c.Press(NextPage, "next page");
         c.Press(PreviousPage, "previous page");
         Expect(c.words == first, "the first page did not come back");
     }},
    {"quanpin", "an arrow key moves the highlight that space commits",
     [] {
         Client c;
         c.Type("shi");
         c.Press(Down, "arrow down");
         Expect(c.selection == 1 && c.words.size() > 1, "the highlight did not move to the second candidate");
         c.ExpectCommit(Space, c.words[1], "space");
     }},
    {"quanpin", "backspacing everything away leaves nothing composed",
     [] {
         Client c;
         c.Type("zhong");
         for (int i = 0; i < 5; ++i)
             c.Press(Backspace, "backspace");
         Expect(c.preedit.empty() && c.words.empty(), "something is still composed");
         c.ExpectClean("typing after backspace");
     }},
    {"quanpin", "Escape discards the composition",
     [] {
         Client c;
         c.Type("zhong");
         c.Send(EscapeKey);
         c.ExpectClean("typing after Escape");
     }},
    {"quanpin", "Shift+Enter commits the pinyin as typed",
     [] {
         Client c;
         c.Type("nihao");
         c.ExpectCommit(PinyinEnter, L"nihao", "Shift+Enter", FanyImeReplyType::CommitExactText);
     }},
    {"quanpin", "Enter, committed by the client itself, ends the composition in the Server",
     [] {
         Client c(false);
         c.Type("nihao");
         c.Send(Enter);
         c.ExpectClean("typing after Enter");
     }},
    {"quanpin", "punctuation takes the highlighted candidate with it",
     [] {
         Client c;
         c.Type("nihao");
         c.ExpectCommit(Semicolon, L"你好", "semicolon");
         c.ExpectClean("typing after the punctuation");
     }},
    {"quanpin", "a word built from two picks is offered next time",
     [] {
         Client c;
         c.Type("wochuang");
         Expect(!c.Has(L"沃窗"), "the dictionary already holds the word this scenario creates");
         Expect(c.Pick(L"沃", "first pick").type == FanyImeReplyType::NeedToCreateWord, "the first pick committed");
         c.ShowRemainder("first pick");
         const auto done = c.Pick(L"窗", "second pick");
         Expect(done.type == FanyImeReplyType::Normal && done.text == L"沃窗", "committed \"" + Utf8(done.text) + "\"");
         c.words.clear();
         c.Type("wochuang");
         Expect(c.Has(L"沃窗"), "the new word is not on the first page");
     }},
    {"quanpin", "Backspace takes a picked segment back to pinyin",
     [] {
         std::size_t digit = 0;
         {
             Client probe;
             probe.Type("wochuang");
             while (digit < probe.words.size() && probe.words[digit] != L"我")
                 ++digit;
             Expect(digit < probe.words.size(), "no single first character to pick");
             probe.Send(EscapeKey);
         }
         Client c(false);
         c.Type("wochuang");
         Expect(c.Press(Digit(digit + 1), "pick").type == FanyImeReplyType::NeedToCreateWord, "the pick committed");
         const auto restored = c.Press(Backspace, "backspace");
         Expect(restored.type == FanyImeReplyType::CompositionRestored && restored.text.rfind(L"wochuang\t\t", 0) == 0,
                "restored \"" + Utf8(restored.text) + "\"");
     }},
    {"quanpin", "switching language commits the pinyin and drops the composition",
     [] {
         Client c;
         c.Type("nihao");
         c.ExpectCommit(LanguageSwitch, L"2\tnihao", "Shift", FanyImeReplyType::LanguageSwitchDestination);
         c.Status(true);
         c.ExpectClean("typing back in Chinese");
     }},
    {"quanpin", "an English status report drops the composition",
     [] {
         Client c;
         c.Type("nihao");
         c.Status(false);
         c.Status(true);
         c.ExpectClean("typing back in Chinese");
     }},
    {"quanpin", "after a focus switch replies and composition belong to the new client",
     [] {
         Client first;
         first.Type("ni");
         Client second;
         second.Type("hao");
         second.ExpectCommit(Space, L"好", "space in the second client");
         first.ExpectNoFrame("the client that lost focus");
         first.Activate();
         first.ExpectClean("typing after focus came back");
     }},
    {"quanpin", "a client without focus cannot hide the focused composition",
     [] {
         Client background;
         Client focused;
         focused.Type("hao");
         background.Notify(FanyImePipeEventType::HideCandidateWnd);
         focused.Press(Down, "arrow down");
         Expect(focused.words.size() > 1, "the focused composition is gone");
         focused.ExpectCommit(Space, focused.words.at(focused.selection), "space");
         background.ExpectNoFrame("the client without focus");
     }},
    {"quanpin", "reconnecting mid-composition starts clean",
     [] {
         {
             Client c(true, 1000);
             c.Type("zhong");
         }
         Client again(true, 1000);
         again.ExpectClean("typing after reconnecting");
     }},
    {"quanpin", "HideCandidateWnd from the focused client drops its composition",
     [] {
         Client c;
         c.Type("zhong");
         c.Notify(FanyImePipeEventType::HideCandidateWnd);
         c.ExpectClean("typing after the hide");
     }},
    {"quanpin", "a quick phrase is offered for its code",
     [] {
         Client c;
         c.Type("mmmm");
         Expect(c.Has(L"密密麻麻是我的自尊"), "the phrase is not on the first page");
         const auto reply = c.Pick(L"密密麻麻是我的自尊", "quick phrase");
         Expect(reply.type == FanyImeReplyType::Normal && reply.text == L"密密麻麻是我的自尊",
                "committed \"" + Utf8(reply.text) + "\"");
     }},
    {"quanpin", "Shift+T offers the current date",
     [] {
         Client c;
         c.Type("Trq");
         SYSTEMTIME before{};
         GetLocalTime(&before);
         const std::wstring date = c.Commit(Space, "space");
         SYSTEMTIME after{};
         GetLocalTime(&after);
         Expect(date.size() >= 8 && std::all_of(date.begin(), date.begin() + 4, iswdigit) &&
                    std::stoi(date) >= before.wYear && std::stoi(date) <= after.wYear,
                "not today's date: \"" + Utf8(date) + "\"");
     }},
    {"shuangpin", "shuangpin keys compose the pinyin they stand for",
     [] {
         Client c;
         c.Type("nihc");
         c.ExpectCommit(Space, L"你好", "space");
     }},
    {"wubi", "space commits the first candidate of a wubi code",
     [] {
         Client c;
         c.Type("wq");
         c.ExpectCommit(Space, L"你", "space");
     }},
    {"wubi", "a unique four-letter code commits by itself",
     [] {
         Client c(false);
         c.Type("ipws");
         Expect(c.AwaitWorker(FanyImeWorkerReplyType::CommitCandidateAndContinue, "auto commit") == L"4\t深",
                "wrong auto commit");
         c.Type("wq");
         c.ExpectCommit(Space, L"你", "space after the auto commit");
         c.ExpectNoSecondCommit();
     }},
    {"wubi", "the letter typed after an auto commit survives HideCandidateWnd",
     [] {
         Client c(false);
         c.Type("ipws");
         c.AwaitWorker(FanyImeWorkerReplyType::CommitCandidateAndContinue, "auto commit");
         c.Type("a");
         c.Notify(FanyImePipeEventType::HideCandidateWnd);
         c.ExpectCommit(Space, L"工", "space after the hide");
         c.ExpectNoSecondCommit();
     }},
    {"wubi", "only one HideCandidateWnd is excused per auto commit",
     [] {
         Client c(false);
         c.Type("ipws");
         c.AwaitWorker(FanyImeWorkerReplyType::CommitCandidateAndContinue, "auto commit");
         c.Type("a");
         c.Notify(FanyImePipeEventType::HideCandidateWnd);
         c.Notify(FanyImePipeEventType::HideCandidateWnd);
         c.Type("wq");
         c.ExpectCommit(Space, L"你", "space after the second hide");
     }},
    {"wubi", "a fifth letter commits the code and survives HideCandidateWnd",
     [] {
         Client c(false);
         c.Type("wqvba");
         Expect(c.AwaitWorker(FanyImeWorkerReplyType::CommitCandidateAndContinue, "top commit") == L"4\t你好",
                "wrong top commit");
         c.Notify(FanyImePipeEventType::HideCandidateWnd);
         c.ExpectCommit(Space, L"工", "space after the hide");
         c.ExpectNoSecondCommit();
     }},
    {"japanese", "romaji composes Japanese candidates",
     [] {
         Client c;
         c.Type("nihon");
         const auto reply = c.Pick(L"日本", "kanji");
         Expect(reply.type == FanyImeReplyType::Normal && reply.text == L"日本",
                "committed \"" + Utf8(reply.text) + "\"");
     }},
};
} // namespace

int main(int argc, char **argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--groups")
    {
        std::vector<std::string_view> groups;
        for (const auto &scenario : kScenarios)
            if (std::find(groups.begin(), groups.end(), scenario.group) == groups.end())
                groups.push_back(scenario.group);
        for (const auto group : groups)
            std::cout << group << '\n';
        return 0;
    }
    if (argc < 4)
    {
        std::cerr << "usage: msime-e2e --groups | msime-e2e <group> <server-pid> <time-limit-seconds> "
                     "[shuffle-seed]\n";
        return 2;
    }
    g_server_pid = std::stoul(argv[2]);
    const HANDLE server = OpenProcess(SYNCHRONIZE, FALSE, g_server_pid);
    std::vector<Scenario> selected;
    for (const auto &scenario : kScenarios)
        if (std::string_view(argv[1]) == scenario.group)
            selected.push_back(scenario);
    if (argc > 4)
        std::shuffle(selected.begin(), selected.end(), std::mt19937(std::stoul(argv[4])));

    static std::atomic<const char *> running{""};
    std::thread([limit = std::stoul(argv[3]) * 1000] {
        Sleep(limit);
        std::cout << "  FAIL time limit reached while running: " << running.load() << std::endl;
        ExitProcess(3);
    }).detach();

    int failures = selected.empty() ? 1 : 0;
    for (const auto &scenario : selected)
    {
        if (WaitForSingleObject(server, 0) != WAIT_TIMEOUT)
        {
            std::cout << "  FAIL the Server is gone; stopping before: " << scenario.name << '\n';
            return 1;
        }
        running = scenario.name;
        const auto started = GetTickCount64();
        try
        {
            scenario.run();
            std::cout << "  pass " << scenario.name << " (" << GetTickCount64() - started << " ms)\n";
        }
        catch (const std::exception &error)
        {
            ++failures;
            std::cout << "  FAIL [" << scenario.group << "] " << scenario.name << ": " << error.what() << '\n';
        }
        std::cout.flush();
    }
    return failures == 0 ? 0 : 1;
}
